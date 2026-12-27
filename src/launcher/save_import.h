// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include "common/path_util.h"

namespace GrrPort::Launcher {

/// The folder shadPS4 keeps in the account's application data, beside GRRport's global folder.
inline std::filesystem::path ShadPs4Folder() {
    const std::filesystem::path global = Common::FS::GetGlobalUserFolder();
    return global.empty() ? global : global.parent_path() / "shadPS4";
}

using Titles = std::vector<std::string>;

/// The folder of a kind, savedata or trophy, in a shadPS4 or GR2fork user folder, where it holds
/// one of the names: title IDs for saves, files of trophy progress for trophies. The user folder
/// is looked for in picked, then up to five folders below it, then up to five above it, and at
/// last in account. Empty when none is found.
std::filesystem::path FindUserData(const std::filesystem::path& picked,
                                   const std::filesystem::path& account, std::string_view kind,
                                   const std::vector<std::string>& names);

/// Puts a copy of the titles' folders of found in the place of saves, GRRport's savedata folder.
/// The saves it held stay beside it as savedata.old, numbered when that name is taken. Returns
/// the folder they stay in, empty when saves held none, or nothing when the copy fails and saves
/// is unchanged.
std::optional<std::filesystem::path> ImportSaveData(const std::filesystem::path& found,
                                                    const std::filesystem::path& saves,
                                                    const Titles& titles);

} // namespace GrrPort::Launcher
