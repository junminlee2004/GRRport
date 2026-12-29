// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include "common/types.h"

// GRRport starts only Gravity Rush Remastered, from the folder the player chose or, with nothing
// there, from the executable's own: the game with an update beside it or copied over it, each a
// folder or a .zar archive of any name. The param.sfo of each tells what it holds. The check runs
// at every start.
namespace GrrPort::GameCheck {

class WholeRead;

struct Game {
    /// The game's folder or .zar archive. The mounts take the update's from the check.
    std::filesystem::path root;
};

/// Finds the game and checks the dump. On a problem, tells the player in a message box and
/// returns nothing. The box for no game at all lets the player choose the folder that holds it.
/// A folder given takes the place of the one in the settings, which keep it once it passes.
std::optional<Game> Find(const std::filesystem::path& given = {});

/// Whether folder holds the game or its update, checked or not, or is the game itself.
bool HoldsGame(const std::filesystem::path& folder);

/// Holds the user folder for this process: copies of the game share its saves and its log. When
/// another copy holds it, tells the player and returns false.
bool HoldUserFolder();

/// The title ID of the game Find found, such as CUSA01130.
std::string TitleId();

/// Whether Find found the game's archives extracted over the dump.
bool LooseFiles();

/// Starts a whole read of the archives of the game Find found.
std::unique_ptr<WholeRead> StartWholeRead();

/// The copies of a file of the game Find found, the update's before the game's.
std::vector<std::vector<u8>> Files(std::string_view path);

/// The Gravity Rush Remastered patch XML built into the executable.
std::string_view PatchXml();

} // namespace GrrPort::GameCheck
