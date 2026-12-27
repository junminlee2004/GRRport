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

/// The game's thread: whether the PS Vita's options page shows the port's settings, which then take
/// the pad, the keys and the mouse there; and the way on to them from below the page's own.
bool ShowsOwnRows();
void EnterOwnRows();

/// The game's thread: whether the button that confirms took hold of the slider selected on the PS
/// Vita's options page, one of the page's own or of the port's. Only then left and right move it.
bool Holds();
void Hold(bool holds);

/// The game's thread: whether the next question about the title asks for the desktop instead.
void AskForDesktop(bool asks);

/// On the game's thread, before a frame of the menu whose pressed buttons leave the tab: true when
/// the notice that changed settings need a restart opens instead. The buttons come back from
/// Resumed once it is read.
bool Notices(u32 buttons);
u32 Resumed();

} // namespace GrrPort::Grr::SettingsPage
