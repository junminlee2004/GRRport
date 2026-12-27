// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>
#include "common/types.h"

namespace Xbyak {
class CodeGenerator;
}

// The comics and the map turn a little with the pad's tilt. When player 1's pad has no gyro, or
// there is no pad, the right stick turns them too, and so does the mouse, which moves that stick.
// Full deflection turns them as far as the pad can. With the setting on, leaning the pad steers a
// gravity slide too.
namespace GrrPort::Grr::Tilt {

/// When the executable loads. Its stubs go to c, within capacity bytes.
void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

} // namespace GrrPort::Grr::Tilt
