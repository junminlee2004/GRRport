// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <filesystem>
#include <optional>
#include <string>

namespace Core::Recompiled::Build {
struct Job;
}

// The window the executable opens with once the game checks pass: the game's picture with Play,
// Options and Quit, in the style of Nixxes' launcher for Rise of the Tomb Raider. -nolauncher
// skips it.
namespace GrrPort::Launcher {

/// Sends standard output and error to the terminal that started the executable, which as a
/// Windows program has no console of its own. Redirected output stays as it is.
void AttachTerminal();

/// Shows text, that no game was found, with a link to choose the folder that holds it. Returns the
/// folder the player picks, or nothing.
std::optional<std::filesystem::path> AskGameFolder(const std::string& text);

/// Shows the launcher for the game at game until the player picks Play or Quit, and returns
/// whether it was Play. A change of the Paths tab starts the executable again and returns false.
bool Run(const std::filesystem::path& game);

/// Builds recompiled mode's libraries behind a progress window, once what the build needs is
/// there. Returns false when the player stops it or it fails, which the window tells.
bool Recompile(const Core::Recompiled::Build::Job& job);

} // namespace GrrPort::Launcher
