// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <utility>

// The mouse turns the game's camera on foot directly. Each mouse event adds its movement here, and
// each update of that camera takes what has come since the last. While it takes none, as in
// menus, scenes and the cameras that read the stick themselves, the mouse moves the right stick.
namespace Input::MouseLook {

/// A mouse event: adds its movement in mouse counts, unless no camera takes the mouse.
void Add(float dx, float dy);

/// Whether a camera takes the mouse, which then leaves the stick alone.
bool Taken();

/// Camera update: the movement in mouse counts since the last call.
std::pair<float, float> Take();

/// Update of a camera that reads the stick itself: the mouse moves the stick for now.
void LeaveToStick();

} // namespace Input::MouseLook
