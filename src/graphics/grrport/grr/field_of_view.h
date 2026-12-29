// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>
#include "common/types.h"

namespace Xbyak {
class CodeGenerator;
}

// How much the player's cameras show, by Settings::Graphics::field_of_view.
namespace GrrPort::Grr::FieldOfView {

/// When the executable loads. Its stubs go to c, within capacity bytes.
void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

/// How much of the last update's view is a camera of the player's: 1, 0 for an event's or an
/// attack's, and between them while the one eases to the other.
float PlayersShare();

/// Keeps PlayersShare for the game's frame of that number, for the draw thread to read as
/// KeptShare: the game may update its next frame's camera by then.
void KeepShare(u32 frame);
float KeptShare(u32 frame);

} // namespace GrrPort::Grr::FieldOfView
