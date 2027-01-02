// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <span>
#include <string>
#include <thread>

#include "common/types.h"
#include "core/libraries/pad/pad.h"
#include "input/controller.h"

struct SDL_Window;
struct SDL_Gamepad;
union SDL_Event;

namespace Input {
class GameController;
}

namespace Frontend {

class WindowSDL {
public:
    explicit WindowSDL(Input::GameControllers* controllers);
    ~WindowSDL();

    s32 GetWidth() const {
        return width;
    }

    s32 GetHeight() const {
        return height;
    }

    bool IsOpen() const {
        return is_open;
    }

    [[nodiscard]] SDL_Window* GetSDLWindow() const {
        return window;
    }

    void SetIcon(std::span<const u8> png_data);

    void WaitEvent();
    void InitTimers();

private:
    void OnResize();
    void OnKeyboardMouseInput(const SDL_Event* event);
    void OnGamepadEvent(const SDL_Event* event);

private:
    s32 width{};
    s32 height{};
    Input::GameControllers controllers{};
    SDL_Window* window{};
    bool is_shown{};
    bool is_open{true};
    std::jthread poll_thread;
};

void SetWindowIcon(SDL_Window* window, const std::vector<u8>& png);
void SetDefaultWindowIcon(SDL_Window* window);
#ifdef __APPLE__
/// A quit of the application closes the game's window.
void SendQuitEvents();
/// Main thread: lets the window's picture go brighter than white.
void AllowExtendedRange(SDL_Window* window);
#endif

} // namespace Frontend
