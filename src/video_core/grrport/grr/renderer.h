// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

// The render thread of Gravity Rush Remastered's renderer. It draws in its own window, beside
// GR2fork's, one frame for each 3D frame the game draws.
namespace GrrPort::Grr::Renderer {

/// Whether the renderer runs: in runs that set GRRPORT_NATIVE, read once. Any thread.
bool Wanted();

/// Starts the render thread, which creates the window and the device.
void Start();

/// Draw thread: the game begins a 3D frame. Returns at once.
void OnGameFrame();

} // namespace GrrPort::Grr::Renderer
