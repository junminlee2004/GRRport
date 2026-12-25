// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <utility>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_video.h>

#include "common/logging/log.h"
#include "video_core/grrport/grr/menu_mouse.h"
#include "video_core/grrport/hooks.h"
#include "video_core/grrport/window.h"

namespace GrrPort::Grr::MenuMouse {

namespace {

using Clock = std::chrono::steady_clock;

// void FUN_006031e0(menu, closing): an update of the pause menu and, within it, of its tabs.
constexpr Hooks::Entry UpdateMenu{0x6031e0, 6, Hooks::FramePrologue};
// The menu's state: active, or on its way there.
constexpr u64 MenuState = 0x50;
constexpr s32 StateActive = 1;
constexpr s32 StateOpening = 3;
constexpr s32 StateOpened = 4;

// The pad the menus read, as settings_page.cpp's: the buttons held and those pressed.
constexpr u64 ActivePlayer = 0x22a34e4;
constexpr u64 PlayerUsers = 0x22ef900;
constexpr u64 PlayerBytes = 0x260;
constexpr u64 PadState = 0x40f490;
struct Buttons {
    u32 held;
    u32 pressed;
};
// The number of the bit of the button that goes back.
constexpr u64 CancelButton = 0x19e83bc;

VAddr g_base = 0;

template <typename T>
T Load(u64 address) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
    return value;
}

u64 Data(u64 address) {
    return g_base + address - Hooks::CodeBase;
}

template <typename Result, typename... Arguments>
Result Call(u64 function, Arguments... arguments) {
    using Function = Result PS4_SYSV_ABI (*)(Arguments...);
    return reinterpret_cast<Function>(Data(function))(arguments...);
}

s64 Milliseconds() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch())
        .count();
}

// The menu's last update, or 0 once it closes. Without one for so long it is gone.
std::atomic<s64> g_updated{0};
constexpr s64 Gone = 1000;

// The main thread's: the mouse in the window's pixels and what it has done since the last update.
std::atomic<float> g_x{0.0f};
std::atomic<float> g_y{0.0f};
std::atomic<bool> g_shown{false};
std::atomic<bool> g_moved{false};
std::atomic<bool> g_held{false};
std::atomic<bool> g_pressed{false};
std::atomic<bool> g_back{false};
std::atomic<float> g_wheel{0.0f};
// The player used a pad last.
bool g_pad = false;

// The game's thread.
State g_now;

float Density(SDL_Window* window) {
    const float density = SDL_GetWindowPixelDensity(window);
    return density > 0.0f ? density : 1.0f;
}

void Forget() {
    g_moved = g_held = g_pressed = g_back = false;
    g_wheel = 0.0f;
}

void SDLCALL Free(void*) {
    Forget();
    Window::FreeCursor(true);
    SDL_HideCursor();
    SDL_Window* const window = SDL_GetWindowFromID(Window::Id());
    int width = 0;
    int height = 0;
    SDL_GetWindowSize(window, &width, &height);
    const float x = std::floor(static_cast<float>(width) / 2);
    const float y = std::floor(static_cast<float>(height) / 2);
    if (SDL_GetMouseFocus() == window || SDL_GetKeyboardFocus() == window) {
        SDL_WarpMouseInWindow(window, x, y);
    }
    g_x = x * Density(window);
    g_y = y * Density(window);
    g_shown = !g_pad;
}

void SDLCALL Hold(void*) {
    Forget();
    g_shown = false;
    SDL_ShowCursor();
    Window::FreeCursor(false);
}

// Holds the buttons of the pad down for what follows, until it is given back.
class Pad {
public:
    void Press(u32 buttons, u32 held = 0) {
        const u32 player = Load<u32>(Data(ActivePlayer));
        const u32 user = Load<u32>(Data(PlayerUsers) + player * PlayerBytes);
        pad = Call<Buttons*>(PadState, user);
        kept = *pad;
        pad->held |= buttons | held;
        pad->pressed |= buttons;
    }

    void GiveBack() {
        if (pad != nullptr) {
            *pad = kept;
            pad = nullptr;
        }
    }

private:
    Buttons* pad = nullptr;
    Buttons kept{};
};

Pad g_menu_pad;

u32 Bit(u64 number) {
    return 1u << (Load<u32>(Data(number)) & 31);
}

void PS4_SYSV_ABI BeforeMenu(u32, const Hooks::Registers* registers, u64) {
    const u64 menu = registers->rdi;
    g_now = {};
    if (!MenuOpen() || Load<s32>(menu + MenuState) != StateActive) {
        return;
    }
    const auto [x, y] = Screen::FromWindow(g_x, g_y);
    g_now = {
        .x = x,
        .y = y,
        .moved = g_moved.exchange(false),
        .pressed = g_pressed.exchange(false),
        .held = g_held,
        .wheel = g_wheel.exchange(0.0f),
    };
    const u32 buttons = g_back.exchange(false) ? Bit(CancelButton) : 0;
    g_menu_pad.Press(buttons);
}

void PS4_SYSV_ABI AfterMenu(u32, const Hooks::Arguments* arguments, u64) {
    g_menu_pad.GiveBack();
    g_now = {};
    const s32 state = Load<s32>(arguments->rdi + MenuState);
    const bool open = state == StateActive || state == StateOpening || state == StateOpened;
    g_updated.store(open ? Milliseconds() : 0, std::memory_order_relaxed);
}

using Corners = std::array<std::array<float, 2>, 7>;

// The arrow, from its tip down its left side and around, in the screen's rows: its ink and the
// white in it, drawn as unevenly as the menu's panels.
constexpr Corners Ink{{{0.0f, 0.0f},
                       {1.0f, 45.0f},
                       {11.5f, 37.0f},
                       {19.5f, 53.5f},
                       {32.5f, 47.5f},
                       {25.0f, 31.5f},
                       {38.5f, 29.5f}}};
constexpr Corners Paper{{{4.5f, 9.0f},
                         {5.5f, 35.5f},
                         {13.3f, 29.5f},
                         {21.5f, 47.0f},
                         {26.3f, 44.8f},
                         {18.3f, 27.3f},
                         {28.0f, 25.8f}}};

// A shape in one colour with its corners at an offset, and a rim that fades out over its edge.
void Add(std::vector<Screen::Point>& points, const Corners& corners, std::array<float, 2> at,
         float grey, float rim) {
    constexpr std::array<u32, 15> Triangles{0, 1, 2, 0, 2, 5, 0, 5, 6, 2, 3, 4, 2, 4, 5};
    const size_t count = corners.size();
    const auto point = [&](size_t i, float out) {
        const auto& corner = corners[i];
        const auto side = [&](const auto& a, const auto& b) {
            const float length = std::hypot(b[0] - a[0], b[1] - a[1]);
            return std::array{(a[1] - b[1]) / length, (b[0] - a[0]) / length};
        };
        const auto before = side(corners[(i + count - 1) % count], corner);
        const auto after = side(corner, corners[(i + 1) % count]);
        const float reach =
            std::max(1.0f + before[0] * after[0] + before[1] * after[1], 0.3f) / out;
        points.push_back({{at[0] + corner[0] + (before[0] + after[0]) / reach,
                           at[1] + corner[1] + (before[1] + after[1]) / reach},
                          {grey, grey, grey, 1.0f}});
    };
    const auto inner = [&](size_t i) { point(i, 1e-6f); };
    const auto outer = [&](size_t i) {
        point(i, rim);
        points.back().colour[3] = 0.0f;
    };
    for (const u32 i : Triangles) {
        inner(i);
    }
    for (size_t i = 0; i < count; i++) {
        const size_t next = (i + 1) % count;
        inner(i);
        inner(next);
        outer(i);
        outer(i);
        inner(next);
        outer(next);
    }
}

} // namespace

const State& Now() {
    return g_now;
}

bool MenuOpen() {
    return Milliseconds() - g_updated.load(std::memory_order_relaxed) < Gone;
}

void Watch(const SDL_Event& event) {
    constexpr int Tilted = 16000;
    switch (event.type) {
    case SDL_EVENT_KEY_DOWN:
        g_pad = false;
        g_shown = false;
        break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        if (std::abs(int{event.gaxis.value}) < Tilted) {
            break;
        }
        [[fallthrough]];
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        g_pad = true;
        g_shown = false;
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        g_pad = false;
        break;
    case SDL_EVENT_MOUSE_MOTION: {
        SDL_Window* const window = SDL_GetWindowFromID(event.motion.windowID);
        if (!MenuOpen() || window == nullptr || SDL_GetWindowRelativeMouseMode(window)) {
            break;
        }
        const float x = event.motion.x * Density(window);
        const float y = event.motion.y * Density(window);
        // The window's own move to its middle comes back as an event too.
        if (std::abs(x - g_x) + std::abs(y - g_y) < 1.0f) {
            break;
        }
        g_x = x;
        g_y = y;
        g_pad = false;
        g_moved = true;
        g_shown = true;
        break;
    }
    default:
        break;
    }
}

bool Take(const SDL_Event& event) {
    if (event.type == SDL_EVENT_MOUSE_BUTTON_UP) {
        // The bindings see it too: the button may have gone down before the menu opened.
        if (event.button.button == SDL_BUTTON_LEFT) {
            g_held = false;
        }
        return false;
    }
    if ((event.type != SDL_EVENT_MOUSE_BUTTON_DOWN && event.type != SDL_EVENT_MOUSE_WHEEL) ||
        !MenuOpen()) {
        return false;
    }
    g_shown = true;
    if (event.type == SDL_EVENT_MOUSE_WHEEL) {
        g_wheel += event.wheel.y;
    } else if (event.button.button == SDL_BUTTON_LEFT) {
        g_held = true;
        g_pressed = true;
    } else if (event.button.button == SDL_BUTTON_RIGHT) {
        g_back = true;
    }
    return true;
}

std::vector<Screen::Point> Cursor() {
    static bool freed = false;
    if (const bool open = MenuOpen(); open != freed) {
        freed = open;
        SDL_RunOnMainThread(open ? &Free : &Hold, nullptr, false);
    }
    std::vector<Screen::Point> points;
    if (freed && g_shown) {
        const std::array<float, 2> at = Screen::FromWindow(g_x, g_y);
        // A pixel's height.
        const float rim = Screen::FromWindow(0.0f, 1.0f)[1] - Screen::FromWindow(0.0f, 0.0f)[1];
        Add(points, Ink, at, 0.0f, rim);
        Add(points, Paper, at, 1.0f, rim);
    }
    return points;
}

void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    g_base = module_base;
    const auto ok = [](Hooks::Result result) {
        return result == Hooks::Result::Hooked || result == Hooks::Result::Chained;
    };
    if (!ok(Hooks::ObserveReturn(module_base, UpdateMenu, c, capacity, &AfterMenu, 0)) ||
        !ok(Hooks::ObserveEntry(module_base, UpdateMenu, c, capacity, &BeforeMenu, 0))) {
        LOG_ERROR(Input, "GRRport: the pause menu is not the expected code");
    }
}

} // namespace GrrPort::Grr::MenuMouse
