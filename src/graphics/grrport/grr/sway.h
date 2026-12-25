// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>
#include "common/types.h"

namespace Xbyak {
class CodeGenerator;
}

// The sway of hair, scarves, cloth and cords at frame rates other than the game's 60. Their steps
// count steps, not time, so above 60 fps they swing faster. With the frame rate patch on, they
// step once in each 60 Hz tick of the patch's clock with a 60 fps frame's time, and each frame
// draws them a tick late, between their last two steps, in their owner's space.
namespace GrrPort::Grr::Sway {

/// When the executable loads. Its stubs go to c, within capacity bytes.
void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

} // namespace GrrPort::Grr::Sway
