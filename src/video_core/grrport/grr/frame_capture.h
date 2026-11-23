// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>
#include "common/types.h"

namespace Xbyak {
class CodeGenerator;
}

// The capture of Gravity Rush Remastered's frames. The game's draw thread draws each 3D frame from
// a frame packet: the camera, and a render queue sorted into 70 categories of items.
namespace GrrPort::Grr::FrameCapture {

/// When the executable loads: observes the function that draws the 3D frame. Its stubs go to c,
/// within capacity bytes.
bool Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

} // namespace GrrPort::Grr::FrameCapture
