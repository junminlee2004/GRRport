// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>

#include "common/types.h"

namespace Xbyak {
class CodeGenerator;
}

// A dump with its five archives extracted over it: the game looks for its files in mounted archives
// alone, so its search goes on to the dump's folders.
namespace GrrPort::Grr::LooseFiles {

/// When the executable loads, for a dump without archives. Its stubs go to c, within capacity
/// bytes.
void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

} // namespace GrrPort::Grr::LooseFiles
