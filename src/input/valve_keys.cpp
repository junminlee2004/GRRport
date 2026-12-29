// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cstdlib>
#include <vector>

#include <SDL3/SDL_joystick.h>
#include <SDL3/SDL_keycode.h>

#include "common/logging/log.h"
#include "common/types.h"
#include "input/controller.h"
#include "input/input_handler.h"
#include "input/valve_keys.h"

namespace Input::ValveKeys {

namespace {

constexpr Uint16 Valve = 0x28DE;
// How long after its button moves a key still counts as the button's, in ns.
constexpr Uint64 Together = 100'000'000;
// How long to wait for the button of a key that comes first, in ms: the pad reports every 4 ms.
constexpr int Wait = 5;
// A stick or trigger past this is in use.
constexpr int Used = 4000;

struct Pair {
    SDL_Keycode key;
    SDL_GamepadButton button;
};

// Steam's Desktop Layout (its desktop_neptune.vdf), which the firmware's keys are a part of. Menu
// types Escape as it comes up.
constexpr std::array Pairs{
    Pair{SDLK_RETURN, SDL_GAMEPAD_BUTTON_SOUTH},
    Pair{SDLK_ESCAPE, SDL_GAMEPAD_BUTTON_EAST},
    Pair{SDLK_ESCAPE, SDL_GAMEPAD_BUTTON_START},
    Pair{SDLK_SPACE, SDL_GAMEPAD_BUTTON_NORTH},
    Pair{SDLK_TAB, SDL_GAMEPAD_BUTTON_BACK},
    Pair{SDLK_LCTRL, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER},
    Pair{SDLK_LALT, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER},
    Pair{SDLK_UP, SDL_GAMEPAD_BUTTON_DPAD_UP},
    Pair{SDLK_DOWN, SDL_GAMEPAD_BUTTON_DPAD_DOWN},
    Pair{SDLK_LEFT, SDL_GAMEPAD_BUTTON_DPAD_LEFT},
    Pair{SDLK_RIGHT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT},
};

// When each button of player 1's pad last went down or up.
std::array<Uint64, SDL_GAMEPAD_BUTTON_COUNT> g_moved{};
// The keys and mouse buttons taken, until they come up.
std::vector<SDL_Keycode> g_keys;
std::vector<Uint8> g_clicks;

// Player 1's pad when it is one of Valve's that Steam does not make up.
SDL_Gamepad* Pad() {
    SDL_Gamepad* const pad = ControllerOutput::controllers[0]->m_sdl_gamepad;
    return pad != nullptr && SDL_GetGamepadVendor(pad) == Valve &&
                   SDL_GetGamepadSteamHandle(pad) == 0
               ? pad
               : nullptr;
}

void Note(const SDL_GamepadButtonEvent& event) {
    if (event.button < g_moved.size() &&
        ControllerOutput::controllers.GetGamepadIndexFromJoystickId(event.which) == 0) {
        g_moved[event.button] = event.timestamp;
    }
}

// Notes the buttons that wait behind the event at hand: SDL queues the window's keys first.
void NoteWaiting() {
    std::array<SDL_Event, 16> events;
    const int count = SDL_PeepEvents(events.data(), static_cast<int>(events.size()), SDL_PEEKEVENT,
                                     SDL_EVENT_GAMEPAD_BUTTON_DOWN, SDL_EVENT_GAMEPAD_BUTTON_UP);
    for (int i = 0; i < count; i++) {
        Note(events[i].gbutton);
    }
}

bool Moves(SDL_Gamepad* pad, SDL_GamepadAxis axis) {
    return std::abs(SDL_GetGamepadAxis(pad, axis)) > Used;
}

bool Presses(SDL_Gamepad* pad, SDL_GamepadButton button, Uint64 time) {
    const Uint64 moved = g_moved[button];
    return SDL_GetGamepadButton(pad, button) || (moved != 0 && time < moved + Together);
}

bool Types(SDL_Gamepad* pad, SDL_Keycode key, Uint64 time) {
    const bool across = key == SDLK_LEFT || key == SDLK_RIGHT;
    const bool along = key == SDLK_UP || key == SDLK_DOWN;
    return (across && Moves(pad, SDL_GAMEPAD_AXIS_LEFTX)) ||
           (along && Moves(pad, SDL_GAMEPAD_AXIS_LEFTY)) ||
           std::ranges::any_of(Pairs, [&](const Pair& pair) {
               return pair.key == key && Presses(pad, pair.button, time);
           });
}

bool Clicks(SDL_Gamepad* pad, Uint8 button, Uint64 time) {
    return (button == SDL_BUTTON_LEFT && (Moves(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) ||
                                          Presses(pad, SDL_GAMEPAD_BUTTON_RIGHT_STICK, time))) ||
           (button == SDL_BUTTON_RIGHT && Moves(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER));
}

bool TakeKey(const SDL_KeyboardEvent& event) {
    SDL_Gamepad* const pad = Pad();
    if (pad == nullptr ||
        std::ranges::none_of(Pairs, [&](const Pair& pair) { return pair.key == event.key; })) {
        return false;
    }
    NoteWaiting();
    bool types = Types(pad, event.key, event.timestamp);
    for (int i = 0; i < Wait && !types; i++) {
        SDL_Delay(1);
        SDL_UpdateGamepads();
        NoteWaiting();
        types = Types(pad, event.key, event.timestamp);
    }
    if (types) {
        static bool said{};
        if (!said) {
            LOG_INFO(Input, "The pad's buttons also type keys, which are left out: {}",
                     SDL_GetKeyName(event.key));
        }
        said = true;
        g_keys.push_back(event.key);
    }
    return types;
}

} // namespace

bool Stop(SDL_Gamepad* pad) {
    // The 2026 Steam Controller: wired, by Bluetooth and by its two receivers. SDL stops only the
    // mouse that its firmware plays.
    constexpr std::array<Uint16, 4> Products{0x1302, 0x1303, 0x1304, 0x1305};
    if (SDL_GetGamepadVendor(pad) != Valve ||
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

bool Take(const SDL_Event& event) {
    switch (event.type) {
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        Note(event.gbutton);
        return false;
    case SDL_EVENT_KEY_DOWN:
        return event.key.repeat ? std::ranges::contains(g_keys, event.key.key) : TakeKey(event.key);
    case SDL_EVENT_KEY_UP:
        return std::erase(g_keys, event.key.key) != 0;
    case SDL_EVENT_MOUSE_BUTTON_DOWN: {
        SDL_Gamepad* const pad = Pad();
        const bool clicks = pad != nullptr && event.button.which != SDL_TOUCH_MOUSEID &&
                            Clicks(pad, event.button.button, event.button.timestamp);
        if (clicks) {
            g_clicks.push_back(event.button.button);
        }
        return clicks;
    }
    case SDL_EVENT_MOUSE_BUTTON_UP:
        return std::erase(g_clicks, event.button.button) != 0;
    default:
        return false;
    }
}

} // namespace Input::ValveKeys
