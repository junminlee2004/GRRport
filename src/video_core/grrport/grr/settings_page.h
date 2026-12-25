// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>

#include "common/types.h"

namespace Xbyak {
class CodeGenerator;
}

// The Settings tab of the game's pause menu as a list of several pages: its own seven options,
// then the port's graphics settings in the same rows. The selection moves on to the next page past
// the last row and to the one before past the first, and a scroll bar shows where the page is. The
// tab's caption also offers to leave the game for the desktop, which the game's own question
// confirms.
namespace GrrPort::Grr::SettingsPage {

/// When the executable loads, once Texts::Install is done. Its stubs go to c, within capacity
/// bytes.
void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

} // namespace GrrPort::Grr::SettingsPage
