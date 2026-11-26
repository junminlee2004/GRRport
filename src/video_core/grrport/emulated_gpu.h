// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/types.h"

namespace AmdGpu {
struct Liverpool;
} // namespace AmdGpu

// GR2fork's GPU emulation runs for the whole run for Gravity Rush Remastered without GRRport's own
// renderer (GRRPORT_NATIVE), or when GRRPORT_FORK is in the environment at start; otherwise its
// renderer is not created. Without it the command processor parses the game's commands, signals
// its fences and flips, and draws nothing, and the game's per-item draw loop does not run.
// GRRport's own frames do not depend on it.
namespace GrrPort::EmulatedGpu {

/// When the executable loads, with its base address.
void Install(VAddr module_base);

/// Any thread: whether GR2fork's renderer is created, decided once from the game and the
/// environment. Without it the window has no swapchain and does not present.
bool Wanted();

/// From the rasterizer's constructor, after it is bound unless the settings ask for no GPU.
void Start(AmdGpu::Liverpool* liverpool);

/// Any thread: whether GR2fork's GPU emulation runs.
bool On();

} // namespace GrrPort::EmulatedGpu
