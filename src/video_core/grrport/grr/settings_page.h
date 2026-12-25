// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>

#include "common/types.h"

namespace Xbyak {
class CodeGenerator;
}

// The Settings tab of the game's pause menu, longer by the port's graphics settings: past the
// game's seven rows the page scrolls up and off the screen, and below it come the port's rows, with
// what the selected one does beside them. A scroll bar at the right shows where the page is. R2
// leaves for the desktop as triangle does for the title, and the caption names it.
namespace GrrPort::Grr::SettingsPage {

/// When the executable loads, once Texts::Install is done. Its stubs go to c, within capacity
/// bytes.
void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

} // namespace GrrPort::Grr::SettingsPage
