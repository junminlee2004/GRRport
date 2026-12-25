// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>

#include "common/types.h"

namespace Xbyak {
class CodeGenerator;
}

// The extras that unlock the outfits in the wardrobe at Kat's home before the story or the side
// missions do. Nothing about them is saved but the outfit she wears.
// The extras that show another character in the place of Kat's own clothes.
namespace GrrPort::Grr::Costumes {

/// When the executable loads, before Scripts::Install.
void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

} // namespace GrrPort::Grr::Costumes
