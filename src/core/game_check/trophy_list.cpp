// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <map>
#include <string_view>
#include <system_error>
#include <fmt/format.h>
#include <pugixml.hpp>

#include "common/path_util.h"
#include "core/game_check/trophy_list.h"

namespace GrrPort::Trophies {

namespace {

// A time later than this is not in seconds.
constexpr u64 LastSecond = 9'999'999'999;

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

} // namespace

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
