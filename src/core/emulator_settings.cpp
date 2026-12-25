// SPDX-FileCopyrightText: Copyright 2025-2026 shadPS4 Emulator Project
// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <fstream>
#include <iomanip>
#include <map>
#include <common/path_util.h>
#include <common/scm_rev.h>
#include "common/assert.h"
#include "common/logging/formatter.h"
#include "common/logging/log.h"
#include "emulator_settings.h"
#include "emulator_state.h"

#include <SDL3/SDL_messagebox.h>

using json = nlohmann::json;

// ── Singleton storage ─────────────────────────────────────────────────
std::shared_ptr<EmulatorSettingsImpl> EmulatorSettingsImpl::s_instance = nullptr;
std::mutex EmulatorSettingsImpl::s_mutex;

// ── nlohmann helpers for std::filesystem::path ───────────────────────
namespace nlohmann {
template <>
struct adl_serializer<std::filesystem::path> {
    static void to_json(json& j, const std::filesystem::path& p) {
        const auto u8 = p.u8string();
        j = std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
    }
    static void from_json(const json& j, std::filesystem::path& p) {
        const std::string s = j.get<std::string>();
        p = std::filesystem::path(
            std::u8string_view(reinterpret_cast<const char8_t*>(s.data()), s.size()));
    }
};
} // namespace nlohmann

// ── Helpers ───────────────────────────────────────────────────────────

// ── Singleton ────────────────────────────────────────────────────────
EmulatorSettingsImpl::EmulatorSettingsImpl() = default;

EmulatorSettingsImpl::~EmulatorSettingsImpl() {}

std::shared_ptr<EmulatorSettingsImpl> EmulatorSettingsImpl::GetInstance() {
    std::lock_guard lock(s_mutex);
    if (!s_instance)
        s_instance = std::make_shared<EmulatorSettingsImpl>();
    return s_instance;
}

void EmulatorSettingsImpl::SetInstance(std::shared_ptr<EmulatorSettingsImpl> instance) {
    std::lock_guard lock(s_mutex);
    s_instance = std::move(instance);
}

// --------------------
// General helpers
// --------------------
bool EmulatorSettingsImpl::AddGameInstallDir(const std::filesystem::path& dir, bool enabled) {
    for (const auto& d : m_general.install_dirs.value)
        if (d.path == dir)
            return false;
    m_general.install_dirs.value.push_back({dir, enabled});
    return true;
}

std::filesystem::path EmulatorSettingsImpl::GetFontsDir() {
    return m_general.font_dir.value;
}

void EmulatorSettingsImpl::SetAddonInstallDir(const std::filesystem::path& dir) {
    m_general.addon_install_dir.value = dir;
}

json EmulatorSettingsImpl::GetGroupValues(std::string_view section) const {
    return VisitGroup(*this, section, [](const auto& group) {
        json values = group;
        for (const auto& item : group.GetOverrideableFields()) {
            values[item.key] = item.get_for_save(&group);
        }
        return values;
    });
}

// ── Game-specific override management ────────────────────────────────
void EmulatorSettingsImpl::ClearGameSpecificOverrides() {
    ClearGroupOverrides(m_general);
    ClearGroupOverrides(m_network);
    ClearGroupOverrides(m_log);
    ClearGroupOverrides(m_debug);
    ClearGroupOverrides(m_input);
    ClearGroupOverrides(m_audio);
    ClearGroupOverrides(m_gpu);
}

namespace {
// Merges the freshly serialized sections over the file's current contents so keys and sections
// unknown to this build survive a save. A key that is null in fresh is removed.
json MergeOverExisting(const std::filesystem::path& path, const json& fresh) {
    json existing = json::object();
    if (std::ifstream existingIn{path}; existingIn.good()) {
        try {
            existingIn >> existing;
        } catch (...) {
            existing = json::object();
        }
    }
    if (!existing.is_object()) {
        existing = json::object();
    }
    existing.merge_patch(fresh); // overwrites known keys, keeps unknown ones
    return existing;
}
} // namespace

bool EmulatorSettingsImpl::Save(const std::string& serial) {
    try {
        // ── Global config.json ─────────────────────────────────────
        const auto path = Common::FS::GetUserPath(Common::FS::PathType::UserDir) / "config.json";

        SetConfigVersion(Common::g_scm_rev);

        json j;
        j["General"] = m_general;
        j["Network"] = m_network;
        j["Log"] = m_log;
        j["Debug"] = m_debug;
        j["Input"] = m_input;
        j["Audio"] = m_audio;
        j["GPU"] = m_gpu;

        // Preserve keys unknown to this build.
        json existing = MergeOverExisting(path, j);
        // Builds without the Network section read the network settings from General.
        existing["General"].update(j["Network"]);

        std::ofstream out(path);
        if (!out) {
            LOG_ERROR(Config, "Failed to open config for writing: {}", path.string());
            return false;
        }
        out << std::setw(2) << existing;
        return !out.fail();
    } catch (const std::exception& e) {
        LOG_ERROR(Config, "Error saving settings: {}", e.what());
        return false;
    }
}

void EmulatorSettingsImpl::MigrateNetworkKeys(const json& general, const json& network) {
    json current = m_network;
    bool found = false;
    for (const auto& item : m_network.GetOverrideableFields()) {
        if (general.contains(item.key) && !network.contains(item.key)) {
            current[item.key] = general.at(item.key);
            found = true;
        }
    }
    if (found) {
        m_network = current.get<NetworkSettings>();
    }
}

// ── Load ──────────────────────────────────────────────────────────────

bool EmulatorSettingsImpl::Load(const std::string& serial) {
    // A newly loaded profile replaces, rather than extends, the previous profile.
    ClearGameSpecificOverrides();

    try {
        // Games have no settings files of their own: config.json alone holds them.
        if (!serial.empty()) {
            return false;
        }
        // ── Global config ──────────────────────────────────────────
        const auto userDir = Common::FS::GetUserPath(Common::FS::PathType::UserDir);
        const auto configPath = userDir / "config.json";

        if (std::ifstream in{configPath}; in.good()) {
            json gj;
            in >> gj;

            auto mergeGroup = [&gj](auto& group, const char* section) {
                if (!gj.contains(section))
                    return;
                json current = group;
                current.update(gj.at(section));
                group = current.get<std::remove_reference_t<decltype(group)>>();
            };

            mergeGroup(m_general, "General");
            mergeGroup(m_network, "Network");
            if (gj.contains("General") && gj["General"].is_object()) {
                MigrateNetworkKeys(gj["General"], gj.value("Network", json::object()));
            }
            mergeGroup(m_log, "Log");
            mergeGroup(m_debug, "Debug");
            mergeGroup(m_input, "Input");
            mergeGroup(m_audio, "Audio");
            mergeGroup(m_gpu, "GPU");
        } else {
            SetDefaultValues();
            Save();
        }
        if (GetConfigVersion() != Common::g_scm_rev) {
            Save();
        }
        return true;
    } catch (const std::exception& e) {
        LOG_ERROR(Config, "config.json is damaged, the defaults apply: {}", e.what());
        const auto path = Common::FS::GetUserPath(Common::FS::PathType::UserDir) / "config.json";
        std::error_code ec;
        std::filesystem::rename(path, path.parent_path() / "config.damaged.json", ec);
        SetDefaultValues();
        Save();
        return false;
    }
}

void EmulatorSettingsImpl::SetDefaultValues() {
    m_general = GeneralSettings{};
    m_network = NetworkSettings{};
    m_log = LogSettings{};
    m_debug = DebugSettings{};
    m_input = InputSettings{};
    m_audio = AudioSettings{};
    m_gpu = GPUSettings{};
}
