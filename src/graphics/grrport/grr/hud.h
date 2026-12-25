// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <cstddef>
#include <string_view>
#include "common/types.h"

namespace Xbyak {
class CodeGenerator;
}

// The parts of the game's HUD the Cheats & Extras tab can hide: the gravity meter, the health bar,
// and the crosshair with its target marks. Only their drawing stops; their updates still run.
namespace GrrPort::Grr::Hud {

enum class Part : u32 {
    GravityMeter,
    HealthBar,
    Crosshair,
};

/// The parts' switches in the settings' extras.
inline constexpr std::array<std::string_view, 3> PartNames{"HUD Gravity Meter", "HUD Health Bar",
                                                           "HUD Crosshair"};
constexpr std::string_view Name(Part part) {
    return PartNames[static_cast<size_t>(part)];
}

/// Any thread: whether a part shows, and shows or hides it from the next frame on.
bool Shown(Part part);
void Show(Part part, bool shown);

/// When the executable loads. Its stubs go to c, within capacity bytes.
void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

} // namespace GrrPort::Grr::Hud
