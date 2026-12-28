// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <cstddef>
#include <optional>

#include "common/types.h"

namespace Xbyak {
class CodeGenerator;
}

union SDL_Event;

// The fingers on a touch screen, beyond the one that SDL lets move the mouse. As on the PS Vita,
// two of them hold a gravity slide, a tap on the mark of a boss starts the finishing attack, and a
// swipe dodges that way. In a comic, and where people talk in bubbles, a swipe to the left goes to
// the next panel and to the right to the one before, as the page goes with the finger. A finger on
// a button that the game shows anywhere on the screen (buttons.h) holds it. The touch pad of a
// controller dodges by the game's own code.
namespace GrrPort::Grr::Touch {

/// Two fingers in a menu.
struct Pinch {
    /// The one that does not move the mouse, on the game's screen of 960 x 540, while both are
    /// down.
    std::optional<std::array<float, 2>> second;
    /// How much farther apart they are than at the last look: the natural logarithm of the ratio.
    float growth = 0.0f;
};

/// Game's thread: what two fingers have done since the last call.
Pinch TakePinch();

/// Main thread, for every event. True for one that SDL made of a finger and that play does not
/// take.
bool Take(const SDL_Event& event);

/// When the executable loads. Its stubs go to c, within capacity bytes.
void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

} // namespace GrrPort::Grr::Touch
