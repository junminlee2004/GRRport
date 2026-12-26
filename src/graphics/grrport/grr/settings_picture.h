// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/types.h"

// The picture behind the port's rows of the Settings tab, an illustration of the game's gallery
// tinted as the pictures behind the game's rows are, and what the PS Vita's options page draws its
// controls of. They are read from the player's own copy.
namespace GrrPort::Grr::SettingsPicture {

/// Once, when the executable loads: reads the pictures on a thread of its own.
void Load();

/// The picture's descriptor (Textures), 0 while there is none, and its width over its height.
struct Picture {
    u32 descriptor = 0;
    float aspect = 1.0f;
};
Picture Find();

/// The descriptors of the right half of a light plate and of a sunken one, each of 24 x 24 texels
/// with 6 empty rows above and below; 0 while there are none.
struct Plates {
    u32 raised = 0;
    u32 sunken = 0;
};
Plates FindPlates();

} // namespace GrrPort::Grr::SettingsPicture
