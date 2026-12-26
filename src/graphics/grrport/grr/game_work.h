// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>
#include "common/types.h"

namespace Xbyak {
class CodeGenerator;
}

// The game's own work for its frames that nothing reads while GRRport draws them: the passes and
// draws it writes GPU commands for, and their submission.
namespace GrrPort::Grr::GameWork {

/// When the executable loads, before the hooks that observe the same functions: puts what the
/// port still reads of that work in its place. The stubs go to c, within capacity bytes.
void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

/// Render thread: how far away the world's models and the characters change their level of detail,
/// in percent of the game's own distances.
void SetDetail(u32 world, u32 characters);

} // namespace GrrPort::Grr::GameWork
