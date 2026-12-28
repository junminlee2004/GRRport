// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <vector>

#include "common/types.h"
#include "graphics/grrport/grr/screen.h"
#include "graphics/grrport/grr/touch.h"

namespace Xbyak {
class CodeGenerator;
}

union SDL_Event;

// The mouse in the game's pause menu, on its title screen and in the Gallery there. While one of
// them is open the mouse is free and moves a cursor of the port's own, drawn over it. What it does
// goes to the menu as the pad's buttons, or to the page that asks for it.
namespace GrrPort::Grr::MenuMouse {

/// The mouse in one update of the menu, on the game's screen of 960 x 540.
struct State {
    float x = 0.0f;
    float y = 0.0f;
    bool moved = false;
    /// The left button went down, or is down.
    bool pressed = false;
    bool held = false;
    /// Notches of the wheel, up is more.
    float wheel = 0.0f;
    Touch::Pinch pinch;
};

/// Game's thread, within an update of the menu: the mouse, still while something else plays.
const State& Now();

/// Any thread: whether the game has updated the menu lately and it is not closing, or the title
/// screen has the mouse.
bool MenuOpen();

/// Game's thread, once a frame of the title screen while it has the mouse: what the mouse has done
/// since the last, or nothing while a question takes it.
std::optional<State> StepTitle();

/// Any thread: whether the title screen or its Gallery has the mouse.
bool TitleOpen();

/// Game's thread, once a frame of the PS Vita menus: takes what Now returns until the next, or
/// nothing where they do not have the mouse.
void Look(bool has_mouse);

/// Game's thread: whether the right button was pressed since the last time, which goes back.
bool TakeBack();

/// Any thread: where the cursor is on the game's screen while the mouse does not show it.
void Point(std::optional<std::array<float, 2>> at);

/// Any thread: where the cursor shows, or nothing.
std::optional<std::array<float, 2>> Pointed();

/// Any thread: the pad's buttons, as the game's bits, that a character of its font of icons stands
/// for, or 0.
u32 ButtonOf(char icon);

/// Main thread, for every event: where the mouse is, and whether the player uses it.
void Watch(const SDL_Event& event);

/// Main thread: takes the mouse's buttons and its wheel while the menu is open. False for an event
/// the menu leaves to the bindings.
bool Take(const SDL_Event& event);

/// Game's render thread, as the 2D pass ends: frees the mouse when the menu has opened and holds it
/// again once it closes. The cursor's triangles, or none.
std::vector<Screen::Point> Cursor();

/// When the executable loads, after whatever else hooks the menu's update. Its stubs go to c,
/// within capacity bytes.
void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

} // namespace GrrPort::Grr::MenuMouse
