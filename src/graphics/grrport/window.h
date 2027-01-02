// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <string_view>

#include "common/types.h"

struct SDL_Window;

namespace GrrPort::Settings {
struct Display;
}

// The game's window, the only one: the port takes its input from it and the renderer draws in
// it. SDL creates and changes windows on the main thread only.
namespace GrrPort::Window {

struct Size {
    u32 width;
    u32 height;
};

/// Main thread, at the port's start: creates the window, hidden. Returns null on failure.
SDL_Window* Open();

/// Any thread but the main one: shows the window as the settings choose it, waits until the main
/// thread has done so, and returns it. Returns null without a window.
SDL_Window* Show();

/// The window's size in pixels as of its last resize. Any thread.
Size PixelSize();

/// The size in pixels of the desktop mode of the monitor the display settings choose, starting
/// SDL's video if it has not started; 0 x 0 when there is none. Main thread.
Size DesktopSize(const Settings::Display& display);

/// The window's SDL id, or 0 before Open. Any thread.
u32 Id();

/// Main thread: switches the window between windowed and fullscreen as the settings choose it, on
/// the monitor it is on.
void ToggleFullscreen();

/// Main thread, when the window gains focus: enters fullscreen if the settings ask for it and the
/// window could not when it was shown, on macOS while the app was not yet active.
void OnFocusGained();

/// Any thread: whether the window fills the screen.
bool IsFullscreen();

/// Any thread: if free is true, shows the cursor and lets it move over the window, where a
/// prompt's buttons take the mouse; otherwise hides and holds it again for the camera, once each
/// that freed it has done so.
void FreeCursor(bool free);
bool IsCursorFree();

#ifdef __APPLE__
/// Any thread, after each HDR10 swapchain: lets the picture go brighter than white. The driver
/// asks macOS for that with float formats alone, which HDR10's is not.
void AllowExtendedRange();
#endif

/// Any thread: shows an error, in the player's language, and then ends the game.
void Fail(std::string_view english);

} // namespace GrrPort::Window
