// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

// "Exit to Desktop" on the title screen, below Credits. The game itself draws and runs it: its
// button is a copy of the Credits button in the title's comic, its text comes from the game's text
// lookup in the language the game shows, and the title's script leads to it, asks in the game's
// own yes/no dialog and then ends the program as closing the window does. The script also takes the
// mouse: the button under it is the active one, and a click presses it.
namespace GrrPort::Grr::TitleExit {

/// Keys of texts the game's text lookup knows besides its own, for the scripts.
inline constexpr const char* LabelKey = "grrport_exit_to_desktop";
inline constexpr const char* QuestionKey = "grrport_exit_question";

/// When the executable loads, after Comics::Install and before Scripts::Install.
void Install();

} // namespace GrrPort::Grr::TitleExit
