// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>

#include "common/types.h"

namespace Xbyak {
class CodeGenerator;
}

// The game shows only the languages of the region its args.txt names, though its files hold them
// all: an American copy has no Japanese, Korean or Chinese, a Japanese one nothing else. The port
// runs it as a region that has the console language, which also brings that region's title logo.
// The confirm button, the title ID and the saves stay those of the player's copy.
namespace GrrPort::Grr::Region {

/// When the executable loads. Its stubs go to c, within capacity bytes.
void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

} // namespace GrrPort::Grr::Region
