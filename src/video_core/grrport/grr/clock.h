// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>

#include "common/types.h"

namespace Xbyak {
class CodeGenerator;
}

// The game's clock leaves out the stalls of the whole PC, which stop the sound for all of their
// length. The game counts up to 50 ms of a frame, so each stall moved a cutscene further ahead of
// its sound, and at a high frame rate the game made up for those 50 ms with a jerk.
namespace GrrPort::Grr::Clock {

/// The frame rate patch's clock: the 60 Hz ticks that ended in the frame, the share of a tick that
/// has passed since the last one, and the frame's time in 60 Hz ticks, 1 at 60 fps.
inline constexpr u64 Ticks = 0x27b7f04;
inline constexpr u64 TickShare = 0x27b7f08;
inline constexpr u64 FrameTicks = 0x27b7f24;

/// When the executable loads. Its stub goes to c, within capacity bytes.
void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

} // namespace GrrPort::Grr::Clock
