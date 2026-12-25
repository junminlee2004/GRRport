// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <list>
#include <utility>

#include "common/types.h"
#include "input/input_handler.h"

// The keyboard in the game's pause menu, where the keys are the same whatever the player bound: Q
// and E for the tabs, WASD and the arrows, Escape to close or go back, Space and Enter to confirm,
// 1 for square, 2 to set an option to its default, Backspace for triangle, Delete to leave for the
// desktop, Page Up and Page Down to scroll. The other keys and the mouse's buttons press nothing
// there, but the hotkeys stay. All of it is the main thread's but Poll.
namespace Input::MenuKeys {

using PressedKeys = std::list<std::pair<InputEvent, bool>>;

/// Before the pressed keys change: when what the menu shows has changed, the keys held until now
/// count for nothing until they are released.
void Follow(const PressedKeys& pressed);

/// Whether a binding is off while the menu is open.
bool Blocks(const BindingConnection& connection);

/// Before the bindings of a player's pad: takes the menu's keys and presses the first player's pad
/// with them.
void Press(PressedKeys& pressed, ControllerAllOutputs& pad, u32 player);

/// The timer's thread: whether what the menu shows has changed since the last time.
bool Poll();

} // namespace Input::MenuKeys
