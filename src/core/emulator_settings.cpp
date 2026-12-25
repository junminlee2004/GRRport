// SPDX-FileCopyrightText: Copyright 2025-2026 shadPS4 Emulator Project
// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <fstream>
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
std::filesystem::path EmulatorSettingsImpl::GetFontsDir() {
    return m_general.font_dir.value;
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
// The sections of config.json that others read: GrrPort::Settings and the prompt packs.
constexpr const char* OtherSections[] = {"GRRport", "GR2Fork"};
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

        // What else the file held is read by nothing and left out.
        json existing = json::object();
        if (std::ifstream in{path}; in.good()) {
            existing = json::parse(in, nullptr, false);
        }
        for (const char* section : OtherSections) {
            if (existing.is_object() && existing.contains(section)) {
                j[section] = existing[section];
            }
        }
        return Common::FS::WriteWholeFile(path, j.dump(4));
    } catch (const std::exception& e) {
        LOG_ERROR(Config, "Error saving settings: {}", e.what());
        return false;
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
