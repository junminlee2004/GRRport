// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>

#include "common/types.h"

namespace Xbyak {
class CodeGenerator;
}

// The mouse turns the camera on foot by its own movement, in every frame it moves in, instead of
// by the right stick.
namespace GrrPort::Grr::MouseCamera {

/// When the executable loads. Its stubs go to c, within capacity bytes.
void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

} // namespace GrrPort::Grr::MouseCamera
