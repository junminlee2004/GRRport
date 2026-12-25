// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <chrono>

#include "common/types.h"

// The period of the vblank that paces the game's frames. While presents wait for the monitor and
// its refresh rate is within a hundredth of the frame rate, or of a whole multiple or fraction of
// it, the vblank follows the monitor: frames and refreshes stay in step.
namespace GrrPort::Vblank {

/// Main thread: the refresh rate of the monitor the window is on, in Hz, or 0 when unknown.
void SetRefreshRate(double rate);

/// Render thread: whether the swapchain's presents wait for the monitor's refresh.
void SetSynced(bool synced);

/// Any thread: whether the window can show more frames than the game makes at frame_rate: without
/// VSync, or on a monitor of a higher refresh rate.
bool ShowsMoreThan(u32 frame_rate);

/// Any thread: the vblank's period for the game's frame rate.
std::chrono::nanoseconds Period(u32 frame_rate);

} // namespace GrrPort::Vblank
