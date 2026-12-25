// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

namespace GrrPort::Grr::PauseMenu {

/// Any thread: whether the pause menu, one of its questions or its tutorial list is on screen.
bool Open();

} // namespace GrrPort::Grr::PauseMenu

// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>

#include "common/types.h"

namespace Xbyak {
class CodeGenerator;
}

// The game's pause menu, as other threads may know it, and what the keys it has of its own ask for.
namespace GrrPort::Grr::PauseMenu {

/// What the menu shows: nothing, its Settings tab or its map, each of them only while it takes the
/// pad, or something else, as its questions, its other tabs and the way between two tabs.
enum class Page { None, Settings, Map, Other };

/// What a key of the menu's own asks the Settings tab to do, which no button of a pad does: switch
/// the selected row, set it to its default, or ask whether to leave for the desktop, from any tab.
enum class Request : u32 { Switch = 1, Default = 2, Desktop = 4 };

/// Any thread: what the menu shows.
Page Shown();

/// Any thread: whether the pause menu, one of its questions or its tutorial list is on screen.
bool Open();

/// Any thread: whether Cross confirms and Circle cancels, rather than the other way around.
bool CrossConfirms();

void Ask(Request request);

/// The game's thread: whether that was asked for since the last time.
bool Take(Request request);

/// When the executable loads. Its stub goes to c, within capacity bytes.
void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

} // namespace GrrPort::Grr::PauseMenu
