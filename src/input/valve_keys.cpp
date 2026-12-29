// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>

#include <SDL3/SDL_joystick.h>

#include "common/types.h"
#include "input/valve_keys.h"

namespace Input::ValveKeys {

bool Stop(SDL_Gamepad* pad) {
    // The 2026 Steam Controller: wired, by Bluetooth and by its two receivers. SDL stops only the
    // mouse that its firmware plays.
    constexpr std::array<Uint16, 4> Products{0x1302, 0x1303, 0x1304, 0x1305};
    if (SDL_GetGamepadVendor(pad) != 0x28DE ||
        !std::ranges::contains(Products, SDL_GetGamepadProduct(pad))) {
        return false;
    }
    // Feature report 1: Valve's ID_CLEAR_DIGITAL_MAPPINGS, without values.
    constexpr std::array<u8, 64> Report{0x01, 0x81};
    return SDL_SendGamepadEffect(pad, Report.data(), static_cast<int>(Report.size()));
}

Uint32 SDLCALL StopAll(void*, SDL_TimerID, Uint32 interval) {
    SDL_LockJoysticks();
    int count = 0;
    SDL_JoystickID* const ids = SDL_GetGamepads(&count);
    for (int i = 0; i < count; i++) {
        if (SDL_Gamepad* const pad = SDL_GetGamepadFromID(ids[i])) {
            Stop(pad);
        }
    }
    SDL_free(ids);
    SDL_UnlockJoysticks();
    return interval;
}

} // namespace Input::ValveKeys
