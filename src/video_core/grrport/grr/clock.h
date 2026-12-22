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

/// When the executable loads. Its stub goes to c, within capacity bytes.
void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

} // namespace GrrPort::Grr::Clock
