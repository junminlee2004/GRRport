// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_timer.h>

/// The firmware of the 2026 Steam Controller also types keys for its buttons, Escape for B among
/// them.
namespace Input::ValveKeys {

/// How often to call StopAll, in ms: the firmware takes its keys back some seconds after the last.
inline constexpr Uint32 StopEvery = 3000;

/// Tells an opened pad's firmware to type no keys. False for other pads.
bool Stop(SDL_Gamepad* pad);

/// An SDL timer's callback: Stop for every opened pad.
Uint32 SDLCALL StopAll(void* param, SDL_TimerID id, Uint32 interval);

} // namespace Input::ValveKeys
