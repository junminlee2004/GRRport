// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/types.h"

// The picture behind the port's rows of the Settings tab: an illustration of the game's gallery,
// read from the player's own copy and tinted as the pictures behind the game's rows are.
namespace GrrPort::Grr::SettingsPicture {

/// Once, when the executable loads: reads the picture on a thread of its own.
void Load();

/// The picture's descriptor (Textures), 0 while there is none, and its width over its height.
struct Picture {
    u32 descriptor = 0;
    float aspect = 1.0f;
};
Picture Find();

} // namespace GrrPort::Grr::SettingsPicture
