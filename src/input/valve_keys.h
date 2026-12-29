// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_timer.h>

/// Valve's controllers also type keys for their buttons, Escape for B among them: the 2026 Steam
/// Controller's own firmware, and Steam by its Desktop Layout, which it keeps for a game that it
/// did not start or whose window it does not see (Wayland).
namespace Input::ValveKeys {

/// How often to call StopAll, in ms: the firmware takes its keys back some seconds after the last.
inline constexpr Uint32 StopEvery = 3000;

/// Tells an opened pad's firmware to type no keys. False for other pads.
bool Stop(SDL_Gamepad* pad);

/// An SDL timer's callback: Stop for every opened pad.
Uint32 SDLCALL StopAll(void* param, SDL_TimerID id, Uint32 interval);

/// Main thread, for each event before anything else reads it: true for a key or a click that comes
/// with the button of player 1's pad that Steam gives it.
bool Take(const SDL_Event& event);

} // namespace Input::ValveKeys
