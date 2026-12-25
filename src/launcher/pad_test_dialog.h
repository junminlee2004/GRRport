// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <string>
#include <windows.h>

namespace GrrPort::Launcher {

/// Shows the Test Controller Input dialog over owner on the pad with guid, else the first one.
void TestPad(HWND owner, const std::string& guid);

} // namespace GrrPort::Launcher
