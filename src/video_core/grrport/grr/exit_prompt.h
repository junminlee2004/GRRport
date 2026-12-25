// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>
#include "common/types.h"

namespace Xbyak {
class CodeGenerator;
}

// Exit to Desktop in the pause menu and the title menu. Their rows are pictures of the game's comic
// format, so GRRport shows its own prompt over them while they take input. The touch pad's button,
// which neither menu reads, opens the window that asks whether to quit.
namespace GrrPort::Grr::ExitPrompt {

/// When the executable loads. Its stubs go to c, within capacity bytes.
void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

/// In an ImGui frame: draws the prompt while one of the menus takes input.
void Draw();

} // namespace GrrPort::Grr::ExitPrompt
