// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>

#include "common/types.h"

namespace Xbyak {
class CodeGenerator;
}

// The pause menu and the select menu of the PS Vita, which the game still has and shows in place of
// its own menu when it is told to. They want a finger on the screen, which the mouse is here.
namespace GrrPort::Grr::VitaMenus {

/// Any thread: whether one of them is on screen, with the questions they ask.
bool Open();

/// When the executable loads, before the scripts. Its stubs go to c, within capacity bytes.
void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

} // namespace GrrPort::Grr::VitaMenus
