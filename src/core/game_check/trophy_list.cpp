// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <map>
#include <span>
#include <string_view>
#include <system_error>
#include <fmt/format.h>
#include <pugixml.hpp>

#include "common/io_file.h"
#include "common/logging/log.h"
#include "common/path_util.h"
#include "core/file_format/npbind.h"
#include "core/file_format/trp.h"
#include "core/game_check/game_check.h"
#include "core/game_check/trophy_list.h"

namespace GrrPort::Trophies {

namespace {

// A time later than this is not in seconds.
constexpr u64 LastSecond = 9'999'999'999;

// The copies of the game's trophy file of an index, under either spelling of its name.
std::vector<std::vector<u8>> TrophyFiles(size_t index) {
    auto copies = GameCheck::Files(fmt::format("sce_sys/trophy/trophy{:02d}.trp", index));
    if (copies.empty()) {
        copies = GameCheck::Files(fmt::format("sce_sys/trophy/TROPHY{:02d}.TRP", index));
    }
    return copies;
}

// Extracts the first copy of a trophy file that extracts. TRP reads a file on disk, so each copy
// goes through a temporary one.
bool ExtractList(size_t index, const std::string& id, const std::filesystem::path& folder) {
    std::error_code ec;
    const std::filesystem::path temporary =
        std::filesystem::temp_directory_path(ec) / fmt::format("{}_trophy{:02d}.trp", id, index);
    bool extracted = false;
    for (const std::vector<u8>& bytes : TrophyFiles(index)) {
        {
            Common::FS::IOFile out(temporary, Common::FS::FileAccessMode::Create);
            if (!out.IsOpen() || out.WriteRaw<u8>(bytes.data(), bytes.size()) != bytes.size()) {
                continue;
            }
        }
        TRP trp;
        if (trp.Extract(temporary, id, folder)) {
            extracted = true;
            break;
        }
    }
    std::filesystem::remove(temporary, ec);
    return extracted;
}

// The trophies the player earned in a list, with the time of each, from the progress file.
std::map<s32, u64> Earned(const std::filesystem::path& progress_file) {
    std::map<s32, u64> earned;
    pugi::xml_document progress;
    if (!progress.load_file(progress_file.native().c_str())) {
        return earned;
    }
    for (const pugi::xml_node& node : progress.child("trophyconf").children("trophy")) {
        if (node.attribute("unlockstate").as_bool()) {
            const u64 time = node.attribute("timestamp").as_ullong();
            earned[node.attribute("id").as_int(-1)] = time <= LastSecond ? time : 0;
        }
    }
    return earned;
}

// The IDs of the game's trophy lists.
std::vector<std::string> ListIds() {
    const std::vector<std::vector<u8>> bindings = GameCheck::Files("sce_sys/npbind.dat");
    NPBindFile npbind;
    if (bindings.empty() || !npbind.Load(std::span<const u8>{bindings.front()})) {
        LOG_WARNING(Loader, "Trophies: the game's npbind.dat cannot be read");
        return {};
    }
    return npbind.GetNpCommIds();
}

} // namespace

void Extract() {
    const std::filesystem::path trophies = Common::FS::GetUserPath(Common::FS::PathType::TrophyDir);
    const std::vector<std::string> ids = ListIds();
    for (size_t index = 0; index < ids.size(); ++index) {
        std::error_code ec;
        // A failed extraction removes the folder, so one that is there stays untouched.
        const std::filesystem::path folder = trophies / ids[index];
        if (!std::filesystem::exists(folder, ec) && !ExtractList(index, ids[index], folder)) {
            LOG_ERROR(Loader, "Trophies: trophy file {} cannot be extracted", index);
        }
    }
}

std::vector<std::string> ProgressFiles() {
    std::vector<std::string> files = ListIds();
    for (std::string& file : files) {
        file += ".xml";
    }
    return files;
}

std::optional<size_t> Import(const std::filesystem::path& from) {
    const std::filesystem::path trophies = Common::FS::GetUserPath(Common::FS::PathType::TrophyDir);
    size_t added = 0;
    for (const std::string& name : ProgressFiles()) {
        std::error_code ec;
        if (!std::filesystem::exists(from / name, ec)) {
            continue;
        }
        pugi::xml_document theirs;
        if (!theirs.load_file((from / name).native().c_str()) ||
            !theirs.child("trophyconf").child("trophy")) {
            return std::nullopt;
        }
        // The game's first start makes the player's file, a copy of the trophy list. Before it,
        // theirs with nothing earned is that copy.
        const std::filesystem::path file = trophies / name;
        pugi::xml_document ours;
        const bool started =
            ours.load_file(file.native().c_str()) && ours.child("trophyconf").child("trophy");
        if (!started) {
            ours.reset(theirs);
            for (pugi::xml_node node : ours.child("trophyconf").children("trophy")) {
                node.remove_attribute("unlockstate");
                node.remove_attribute("timestamp");
            }
        }
        size_t fresh = 0;
        for (const pugi::xml_node& node : theirs.child("trophyconf").children("trophy")) {
            pugi::xml_node own =
                ours.child("trophyconf")
                    .find_child_by_attribute("trophy", "id", node.attribute("id").value());
            if (!own || !node.attribute("unlockstate").as_bool() ||
                own.attribute("unlockstate").as_bool()) {
                continue;
            }
            for (const char* const key : {"unlockstate", "timestamp"}) {
                own.remove_attribute(key);
                own.append_attribute(key) = node.attribute(key).value();
            }
            ++fresh;
        }
        if (fresh == 0) {
            continue;
        }
        // Whole or not at all: a file cut short would lose every trophy.
        std::filesystem::path written = file;
        written += ".tmp";
        if (!ours.save_file(written.native().c_str())) {
            return std::nullopt;
        }
        std::filesystem::rename(written, file, ec);
        if (ec) {
            return std::nullopt;
        }
        added += fresh;
    }
    return added;
}

std::vector<List> Read(s32 console_language) {
    const std::filesystem::path trophies = Common::FS::GetUserPath(Common::FS::PathType::TrophyDir);
    std::vector<std::filesystem::path> folders;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(trophies, ec)) {
        if (std::filesystem::is_directory(entry.path() / "Xml", ec)) {
            folders.push_back(entry.path());
        }
    }
    std::ranges::sort(folders);

    std::vector<List> lists;
    for (const std::filesystem::path& folder : folders) {
        // The language's own file where the game has one, else the list's main file.
        std::filesystem::path names =
            folder / "Xml" / fmt::format("TROP_{:02d}.XML", console_language);
        if (!std::filesystem::exists(names, ec)) {
            names = folder / "Xml" / "TROP.XML";
        }
        pugi::xml_document document;
        if (!document.load_file(names.native().c_str())) {
            continue;
        }
        std::filesystem::path progress = folder;
        progress += ".xml";
        const std::map<s32, u64> earned = Earned(progress);

        List list;
        const pugi::xml_node conf = document.child("trophyconf");
        list.title = conf.child("title-name").text().as_string();
        for (const pugi::xml_node& node : conf.children("trophy")) {
            Trophy trophy;
            trophy.id = node.attribute("id").as_int(-1);
            if (trophy.id < 0) {
                continue;
            }
            if (const std::string_view grade = node.attribute("ttype").value(); !grade.empty()) {
                trophy.grade = grade.front();
            }
            trophy.hidden = std::string_view{node.attribute("hidden").value()} == "yes";
            trophy.name = node.child("name").text().as_string();
            trophy.detail = node.child("detail").text().as_string();
            trophy.icon = folder / "Icons" / fmt::format("TROP{:03d}.PNG", trophy.id);
            if (const auto time = earned.find(trophy.id); time != earned.end()) {
                trophy.earned = true;
                trophy.earned_at = time->second;
            }
            list.trophies.push_back(std::move(trophy));
        }
        if (!list.trophies.empty()) {
            lists.push_back(std::move(list));
        }
    }
    return lists;
}

} // namespace GrrPort::Trophies
