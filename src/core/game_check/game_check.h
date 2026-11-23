// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

// GRRport starts only Gravity Rush Remastered, from the executable's own folder: the game as
// CUSAxxxxx, a folder or a .zar archive, with an update beside it as CUSAxxxxx-patch or copied
// over it. The check runs at every start.
namespace GrrPort::GameCheck {

struct Game {
    /// The game's folder or .zar archive; the loader finds the update beside it.
    std::filesystem::path root;
};

/// Finds the game and checks the dump. On a problem, tells the player in a message box and
/// returns nothing.
std::optional<Game> Find();

/// Always false: Gravity Rush Remastered has no loose files patch.
bool LooseFiles();

/// The title ID of the game Find found, such as CUSA01130.
std::string TitleId();

/// The patch XML built into the executable, empty while Gravity Rush Remastered has none.
std::string_view PatchXml();

} // namespace GrrPort::GameCheck
