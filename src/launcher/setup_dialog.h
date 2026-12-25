// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <windows.h>

namespace GrrPort::Launcher {

class Art;

/// Shows the Setup dialog over owner until Ok or Cancel. Ok saves the settings. Returns whether
/// it saved a change of the Paths tab, which the executable takes when it starts again.
bool ShowSetup(HWND owner, const Art& art);

} // namespace GrrPort::Launcher
