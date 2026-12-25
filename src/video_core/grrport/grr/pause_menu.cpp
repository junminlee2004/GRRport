// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include "video_core/grrport/grr/menu_mouse.h"
#include "video_core/grrport/grr/pause_menu.h"

namespace GrrPort::Grr::PauseMenu {

bool Open() {
    return MenuMouse::MenuOpen();
}

} // namespace GrrPort::Grr::PauseMenu
