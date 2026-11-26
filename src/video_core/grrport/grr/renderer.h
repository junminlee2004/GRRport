// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

// The render thread of Gravity Rush Remastered's renderer. It draws in its own window each scene
// the capture publishes; GR2fork's renderer runs beside it only with GRRPORT_FORK.
namespace GrrPort::Grr::Renderer {

/// Whether the renderer runs: in runs that set GRRPORT_NATIVE, read once. Any thread.
bool Wanted();

/// Starts the render thread, which creates the window, the device and the scene ring.
void Start();

} // namespace GrrPort::Grr::Renderer
