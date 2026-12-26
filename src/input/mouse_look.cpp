// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <chrono>
#include <mutex>

#include "input/mouse_look.h"

namespace Input::MouseLook {

namespace {

using Clock = std::chrono::steady_clock;

// A camera that did not update for this long is no longer the one in use. A hitch is shorter: the
// mouse must not push the stick in it.
constexpr auto Stale = std::chrono::milliseconds(250);
// For this long after the update of a camera that reads the stick, the mouse stays on it.
constexpr auto Left = std::chrono::milliseconds(100);

std::mutex g_mutex;
float g_dx = 0.0f;
float g_dy = 0.0f;
Clock::time_point g_taken{};
Clock::time_point g_left{};

// With g_mutex held.
bool InUse() {
    const auto now = Clock::now();
    return now - g_taken <= Stale && now - g_left > Left;
}

} // namespace

void Add(float dx, float dy) {
    std::scoped_lock lock{g_mutex};
    if (InUse()) {
        g_dx += dx;
        g_dy += dy;
    }
}

bool Taken() {
    std::scoped_lock lock{g_mutex};
    return InUse();
}

std::pair<float, float> Take() {
    std::scoped_lock lock{g_mutex};
    const std::pair movement = InUse() ? std::pair{g_dx, g_dy} : std::pair{0.0f, 0.0f};
    g_taken = Clock::now();
    g_dx = 0.0f;
    g_dy = 0.0f;
    return movement;
}

void LeaveToStick() {
    std::scoped_lock lock{g_mutex};
    g_left = Clock::now();
}

} // namespace Input::MouseLook
