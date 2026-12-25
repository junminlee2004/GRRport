// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>
#include "common/types.h"

namespace Xbyak {
class CodeGenerator;
}

// The parts of the game's HUD the Cheats & Extras tab can hide: the gravity meter, the health bar,
// and the crosshair with its target marks. Only their drawing stops; their updates still run.
namespace GrrPort::Grr::Hud {

/// When the executable loads. Its stubs go to c, within capacity bytes.
void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

} // namespace GrrPort::Grr::Hud
