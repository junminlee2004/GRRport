// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>
#include "common/types.h"

namespace Xbyak {
class CodeGenerator;
}

// What GRRport shows over the game's menus, whose rows are pictures of its comic format:
// - Exit to Desktop, while the pause menu or the title menu takes input. The touch pad's button,
//   which neither menu reads, opens the window that asks whether to quit.
// - A tip about the resolution, while a game loads from the title menu.
namespace GrrPort::Grr::MenuNotes {

/// When the executable loads. Its stubs go to c, within capacity bytes.
void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

/// In an ImGui frame: draws what is due.
void Draw();

} // namespace GrrPort::Grr::MenuNotes
