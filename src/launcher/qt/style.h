// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

class QStyle;

namespace GrrPort::Launcher {

/// The property of a tab bar that holds the pixels each of its tabs gives up from the style's
/// space around its name.
inline constexpr char TabSpaceTaken[] = "tabSpaceTaken";

/// The dialogs' style: Qt's Fusion, with the check boxes, group boxes and tab widths of the
/// Windows launcher's controls, which the dialogs' fixed places are measured for. The caller
/// owns it.
QStyle* MakeStyle();

} // namespace GrrPort::Launcher
