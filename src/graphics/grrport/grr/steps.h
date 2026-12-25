// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>
#include "common/types.h"

namespace Xbyak {
class CodeGenerator;
}

// The game's steps that count frames, not time, at frame rates other than its 60: speeds that
// decay, values that follow a target or move at a fixed rate, and waits. With the frame rate patch
// on, their constants follow each frame's time, and the frame counters run on 60 Hz ticks.
namespace GrrPort::Grr::Steps {

/// When the executable loads. Its constants and stub go to c, within capacity bytes.
void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

} // namespace GrrPort::Grr::Steps
