// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <vector>

#include "common/types.h"

namespace GrrPort::Screenshot {

/// Any thread: asks for a screenshot of the next picture, on the clipboard too if copy is set.
void Request(bool copy = false);

/// Render thread: whether one is asked for.
bool Wanted();

/// Render thread: whether one is asked for, and takes the request.
bool Take();

/// Any thread: saves the picture, 8 bits a channel, as a PNG, copies it to the clipboard if that is
/// asked for, and shows it in a notice.
void Save(std::vector<u8> rgba, u32 width, u32 height);

} // namespace GrrPort::Screenshot
