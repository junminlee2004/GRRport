// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <windows.h>

namespace GrrPort::Launcher {

/// The folder the player picks in Windows' folder picker over owner, or nothing.
std::optional<std::filesystem::path> PickFolder(HWND owner, const std::wstring& title);

} // namespace GrrPort::Launcher
