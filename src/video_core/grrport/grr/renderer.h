// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

// The render thread of Gravity Rush Remastered's renderer. It draws in its own window each scene
// the capture publishes.
namespace GrrPort::Grr::Renderer {

/// Starts the render thread, which creates the window, the device and the scene ring.
void Start();

/// Waits until the renderer has built its pipelines, or failed to, so that no part of the game
/// runs behind the start picture. Returns at once when the render thread was not started.
void WaitUntilReady();

} // namespace GrrPort::Grr::Renderer
