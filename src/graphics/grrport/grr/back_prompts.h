// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/types.h"

// The game's own Back prompt where it shows none, though its button goes back there: in the
// wardrobe and in the title screen's credits.
namespace GrrPort::Grr::BackPrompts {

/// For title.lua, in every step of the credits.
s32 PS4_SYSV_ABI DrawInCredits(void* lua);

/// When the executable loads, once the texts are in place.
void Install();

} // namespace GrrPort::Grr::BackPrompts
