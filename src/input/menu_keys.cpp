// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <optional>
#include <utility>
#include <vector>

#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_keycode.h>

#include "input/menu_keys.h"
#include "video_core/grrport/grr/pause_menu.h"
#include "video_core/grrport/grr/vita_menus.h"

namespace Input::MenuKeys {

namespace {

namespace PauseMenu = GrrPort::Grr::PauseMenu;
using PauseMenu::Page;
using PauseMenu::Request;

Page g_page = Page::None;
// Keys held since before the menu showed what it shows.
std::vector<InputID> g_held;
// Keys whose request is made.
std::vector<InputID> g_asked;

struct Action {
    u32 button = SDL_GAMEPAD_BUTTON_INVALID;
    u32 axis = SDL_GAMEPAD_AXIS_INVALID;
    s8 value = 0;
    std::optional<Request> request = std::nullopt;
};

// The map's D-pad jumps to its places, and its stick moves it.
Action Move(u32 button, u32 axis, s8 value) {
    return g_page == Page::Map ? Action{.axis = axis, .value = value} : Action{.button = button};
}

std::optional<Action> ActionOf(u32 key) {
    const bool cross = PauseMenu::CrossConfirms();
    switch (key) {
    case SDLK_Q:
        return Action{SDL_GAMEPAD_BUTTON_LEFT_SHOULDER};
    case SDLK_E:
        return Action{SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER};
    case SDLK_W:
        return Move(SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_AXIS_LEFTY, -127);
    case SDLK_A:
        return Move(SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_AXIS_LEFTX, -127);
    case SDLK_S:
        return Move(SDL_GAMEPAD_BUTTON_DPAD_DOWN, SDL_GAMEPAD_AXIS_LEFTY, 127);
    case SDLK_D:
        return Move(SDL_GAMEPAD_BUTTON_DPAD_RIGHT, SDL_GAMEPAD_AXIS_LEFTX, 127);
    case SDLK_UP:
        return Action{SDL_GAMEPAD_BUTTON_DPAD_UP};
    case SDLK_LEFT:
        return Action{SDL_GAMEPAD_BUTTON_DPAD_LEFT};
    case SDLK_DOWN:
        return Action{SDL_GAMEPAD_BUTTON_DPAD_DOWN};
    case SDLK_RIGHT:
        return Action{SDL_GAMEPAD_BUTTON_DPAD_RIGHT};
    case SDLK_ESCAPE:
        return Action{static_cast<u32>(cross ? SDL_GAMEPAD_BUTTON_EAST : SDL_GAMEPAD_BUTTON_SOUTH)};
    case SDLK_SPACE:
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
        // The Settings tab sets a row to its default on the pad's confirming button.
        if (g_page == Page::Settings) {
            return Action{.request = Request::Switch};
        }
        return Action{static_cast<u32>(cross ? SDL_GAMEPAD_BUTTON_SOUTH : SDL_GAMEPAD_BUTTON_EAST)};
    case SDLK_1:
        return Action{SDL_GAMEPAD_BUTTON_WEST};
    case SDLK_2:
        return Action{.request = Request::Default};
    case SDLK_BACKSPACE:
        return Action{SDL_GAMEPAD_BUTTON_NORTH};
    case SDLK_M:
        if (!GrrPort::Grr::VitaMenus::Open()) {
            return std::nullopt;
        }
        return Action{.request = Request::Map};
    case SDLK_DELETE:
        return Action{.request = Request::Desktop};
    case SDLK_PAGEUP:
        return Action{.axis = SDL_GAMEPAD_AXIS_LEFT_TRIGGER, .value = 127};
    case SDLK_PAGEDOWN:
        // R2 leaves for the desktop there.
        if (g_page == Page::Settings) {
            return std::nullopt;
        }
        return Action{.axis = SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, .value = 127};
    default:
        return std::nullopt;
    }
}

bool Contains(const std::vector<InputID>& keys, const InputID& key) {
    return std::ranges::find(keys, key) != keys.end();
}

void ForgetReleased(std::vector<InputID>& keys, const PressedKeys& pressed) {
    std::erase_if(keys, [&](const InputID& key) {
        return std::ranges::none_of(pressed,
                                    [&](const auto& entry) { return entry.first.input == key; });
    });
}

} // namespace

void Follow(const PressedKeys& pressed) {
    const Page page = PauseMenu::Shown();
    if (page == g_page) {
        return;
    }
    g_page = page;
    g_held.clear();
    for (const auto& [event, used] : pressed) {
        if (event.input.type == InputType::KeyboardMouse) {
            g_held.push_back(event.input);
        }
    }
}

bool Blocks(const BindingConnection& connection) {
    const u32 button = connection.output->button;
    return g_page != Page::None && !(button >= HOTKEY_FULLSCREEN && button <= HOTKEY_TROPHY_LIST) &&
           std::ranges::any_of(connection.binding.keys, [](const InputID& key) {
               return key.type == InputType::KeyboardMouse;
           });
}

void Press(PressedKeys& pressed, ControllerAllOutputs& pad, u32 player) {
    ForgetReleased(g_held, pressed);
    ForgetReleased(g_asked, pressed);
    for (auto& [event, used] : pressed) {
        if (event.input.type != InputType::KeyboardMouse || used) {
            continue;
        }
        if (Contains(g_held, event.input)) {
            used = true;
            continue;
        }
        if (g_page == Page::None) {
            continue;
        }
        const std::optional<Action> action = ActionOf(event.input.sdl_id);
        if (!action) {
            continue;
        }
        used = true;
        if (player != 0) {
            continue;
        }
        if (!action->request) {
            std::ranges::find(pad.data, ControllerOutput(action->button, action->axis))
                ->AddUpdate(InputEvent(event.input, true, action->value));
        } else if (!Contains(g_asked, event.input)) {
            g_asked.push_back(event.input);
            PauseMenu::Ask(*action->request);
        }
    }
}

bool Poll() {
    static Page polled = Page::None;
    const Page page = PauseMenu::Shown();
    return std::exchange(polled, page) != page;
}

} // namespace Input::MenuKeys
