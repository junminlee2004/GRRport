// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <atomic>
#include <cmath>

#ifdef __APPLE__
#include <climits>
#include <cstdlib>
#include <filesystem>
#include <mach-o/dyld.h>
#endif
#ifdef _WIN32
#include <Windows.h>
#endif
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_messagebox.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_video.h>

#include "common/logging/log.h"
#include "core/language/language.h"
#include "graphics/grrport/settings.h"
#include "graphics/grrport/vblank.h"
#include "graphics/grrport/window.h"
#include "input/controller.h"
#include "input/input_mouse.h"

namespace GrrPort::Window {

namespace {

SDL_Window* g_window = nullptr;
std::atomic<SDL_WindowID> g_window_id{0};
// The pixel size, width in the high 32 bits.
std::atomic<u64> g_size{0};

void StoreSize(int width, int height) {
    g_size.store(static_cast<u64>(width) << 32 | static_cast<u32>(height),
                 std::memory_order_relaxed);
}

// Tells the vblank the refresh rate of the monitor the window is on.
void StoreRefreshRate() {
    const SDL_DisplayMode* const mode =
        SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(g_window));
    double rate = 0.0;
    if (mode != nullptr) {
        rate =
            mode->refresh_rate_denominator > 0
                ? static_cast<double>(mode->refresh_rate_numerator) / mode->refresh_rate_denominator
                : mode->refresh_rate;
    }
    Vblank::SetRefreshRate(rate);
}

bool SDLCALL WatchEvents(void*, SDL_Event* event) {
    if (event->type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED &&
        event->window.windowID == g_window_id.load(std::memory_order_relaxed)) {
        StoreSize(event->window.data1, event->window.data2);
    }
    // The window is on another monitor, or a monitor runs another mode.
    if (event->type == SDL_EVENT_DISPLAY_CURRENT_MODE_CHANGED ||
        (event->type == SDL_EVENT_WINDOW_DISPLAY_CHANGED &&
         event->window.windowID == g_window_id.load(std::memory_order_relaxed))) {
        StoreRefreshRate();
    }
    return true;
}

SDL_DisplayID ChosenDisplay(const Settings::Display& display) {
    if (display.monitor) {
        const SDL_Point point{display.monitor->x, display.monitor->y};
        if (const SDL_DisplayID id = SDL_GetDisplayForPoint(&point); id != 0) {
            return id;
        }
    }
    return SDL_GetPrimaryDisplay();
}

// The size the settings ask for: the monitor's desktop mode on Automatic, else width x height.
Size WantedSize(const Settings::Display& display) {
    const Size desktop = display.automatic_size ? DesktopSize(display) : Size{};
    return desktop.width != 0 ? desktop : Size{display.width, display.height};
}

#ifdef _WIN32
// NVIDIA's driver takes the screen from Windows for a popup window that covers it: PrtScr and other
// captures then miss the game and its overlays. It leaves the screen alone for one without that
// style. VK_EXT_full_screen_exclusive can forbid it as well, but costs a quarter more GPU time.
void LeaveScreenToWindows() {
    const auto window = static_cast<HWND>(SDL_GetPointerProperty(
        SDL_GetWindowProperties(g_window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
    const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
    SetWindowLongPtrW(window, GWL_STYLE, style & ~LONG_PTR{WS_POPUP});
    SetWindowPos(window, nullptr, 0, 0, 0, 0,
                 SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}
#endif

// Exclusive fullscreen switches the monitor to the closest mode; otherwise the window covers the
// monitor at its desktop mode.
void EnterFullscreen(SDL_DisplayID screen, const Settings::Display& display) {
    SDL_DisplayMode mode{};
    const SDL_DisplayMode* wanted = nullptr;
    const Size size = WantedSize(display);
    if (display.exclusive &&
        SDL_GetClosestFullscreenDisplayMode(
            screen, static_cast<int>(size.width), static_cast<int>(size.height),
            static_cast<float>(display.refresh_rate), false, &mode)) {
        wanted = &mode;
    }
    if (!SDL_SetWindowFullscreenMode(g_window, wanted) ||
        !SDL_SetWindowFullscreen(g_window, true)) {
        LOG_ERROR(Render_Vulkan, "GRRport: no fullscreen: {}", SDL_GetError());
        return;
    }
#ifdef _WIN32
    if (wanted == nullptr) {
        LeaveScreenToWindows();
    }
#endif
}

// Main thread: the settings ask for fullscreen, and the window has not had focus since it was
// shown, so the fullscreen request waits for it.
bool g_fullscreen_on_focus = false;

void SDLCALL ShowOnMainThread(void*) {
    const Settings::Display display = Settings::Get().display;
    SDL_ShowWindow(g_window);
    if (display.fullscreen) {
#ifdef __APPLE__
        // macOS drops a fullscreen request from an app that is not active, without an error. The
        // raise asks to make it active; when macOS refuses, the request waits for focus.
        SDL_RaiseWindow(g_window);
        g_fullscreen_on_focus = (SDL_GetWindowFlags(g_window) & SDL_WINDOW_INPUT_FOCUS) == 0;
        if (!g_fullscreen_on_focus) {
            EnterFullscreen(ChosenDisplay(display), display);
        }
#else
        EnterFullscreen(ChosenDisplay(display), display);
#endif
    }
    // The mouse turns the camera: while the window has focus, the cursor is hidden and held. Touch
    // pad swipes need a free cursor instead.
    if (!Input::IsTouchpadSwipeEnabled() && !SDL_SetWindowRelativeMouseMode(g_window, true)) {
        LOG_ERROR(Render_Vulkan, "GRRport: the window cannot hold the mouse: {}", SDL_GetError());
    }
    SDL_SyncWindow(g_window);
    int width = 0;
    int height = 0;
    SDL_GetWindowSizeInPixels(g_window, &width, &height);
    StoreSize(width, height);
    StoreRefreshRate();
}

// How many want the cursor free: a prompt may show over the pause menu.
std::atomic<u32> g_free_cursor{0};

// While the cursor is free, the mouse does not turn the camera.
void SDLCALL FreeCursorOnMainThread(void*) {
    g_free_cursor++;
    Input::SetMouseMode(Input::MouseMode::Off);
    SDL_SetWindowRelativeMouseMode(g_window, false);
}

void SDLCALL HoldCursorOnMainThread(void*) {
    if (--g_free_cursor != 0) {
        return;
    }
    // The hotkeys may have turned touch pad swipes on or off meanwhile.
    const bool swipe = Input::IsTouchpadSwipeEnabled();
    Input::SetMouseMode(swipe ? Input::MouseMode::Off : Input::MouseMode::Joystick);
    SDL_SetWindowRelativeMouseMode(g_window, !swipe);
}

} // namespace

Size DesktopSize(const Settings::Display& display) {
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        return {};
    }
    Size size{};
    if (const SDL_DisplayMode* const mode = SDL_GetDesktopDisplayMode(ChosenDisplay(display))) {
        size = {static_cast<u32>(std::lround(static_cast<float>(mode->w) * mode->pixel_density)),
                static_cast<u32>(std::lround(static_cast<float>(mode->h) * mode->pixel_density))};
    }
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    return size;
}

SDL_Window* Open() {
#ifdef __APPLE__
    // The Vulkan driver that comes with GRRport, for the loader SDL opens with the window.
    char path[PATH_MAX];
    u32 length = PATH_MAX;
    _NSGetExecutablePath(path, &length);
    setenv("VK_DRIVER_FILES", std::filesystem::path(path).parent_path().c_str(), 1);
#endif
    const Settings::Display display = Settings::Get().display;
    const SDL_DisplayID screen = ChosenDisplay(display);
    const Size initial = WantedSize(display);
    const int initial_width = static_cast<int>(initial.width);
    const int initial_height = static_cast<int>(initial.height);
    const SDL_PropertiesID props = SDL_CreateProperties();
    // "Gravity Rush Remastered(TM)" in UTF-8.
    SDL_SetStringProperty(props, SDL_PROP_WINDOW_CREATE_TITLE_STRING,
                          "Gravity Rush Remastered\xE2\x84\xA2");
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_X_NUMBER,
                          SDL_WINDOWPOS_CENTERED_DISPLAY(screen));
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_Y_NUMBER,
                          SDL_WINDOWPOS_CENTERED_DISPLAY(screen));
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, initial_width);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, initial_height);
    SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_VULKAN_BOOLEAN, true);
    // The swapchain takes the screen's own pixels on a scaled desktop. The window's size stays in
    // the desktop's units.
    SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_HIGH_PIXEL_DENSITY_BOOLEAN, true);
    SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_RESIZABLE_BOOLEAN, true);
    // The renderer shows it with its first picture.
    SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_HIDDEN_BOOLEAN, true);
    g_window = SDL_CreateWindowWithProperties(props);
    SDL_DestroyProperties(props);
    if (g_window == nullptr) {
        LOG_ERROR(Render_Vulkan, "GRRport: no window: {}", SDL_GetError());
        return nullptr;
    }
    int width = initial_width;
    int height = initial_height;
    SDL_GetWindowSizeInPixels(g_window, &width, &height);
    StoreSize(width, height);
    g_window_id.store(SDL_GetWindowID(g_window), std::memory_order_relaxed);
    SDL_AddEventWatch(&WatchEvents, nullptr);
    return g_window;
}

SDL_Window* Show() {
    if (g_window == nullptr) {
        return nullptr;
    }
    if (!SDL_RunOnMainThread(&ShowOnMainThread, nullptr, true)) {
        LOG_ERROR(Render_Vulkan, "GRRport: the main thread did not show the window: {}",
                  SDL_GetError());
        return nullptr;
    }
    return g_window;
}

Size PixelSize() {
    const u64 size = g_size.load(std::memory_order_relaxed);
    return {static_cast<u32>(size >> 32), static_cast<u32>(size)};
}

u32 Id() {
    return g_window_id.load(std::memory_order_relaxed);
}

void OnFocusGained() {
    if (!g_fullscreen_on_focus) {
        return;
    }
    g_fullscreen_on_focus = false;
    const Settings::Display display = Settings::Get().display;
    if (display.fullscreen) {
        EnterFullscreen(SDL_GetDisplayForWindow(g_window), display);
    }
}

void ToggleFullscreen() {
    if (g_window == nullptr) {
        return;
    }
    if ((SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN) != 0) {
        if (!SDL_SetWindowFullscreen(g_window, false)) {
            LOG_ERROR(Render_Vulkan, "GRRport: no windowed mode: {}", SDL_GetError());
        }
    } else {
        EnterFullscreen(SDL_GetDisplayForWindow(g_window), Settings::Get().display);
    }
}

bool IsFullscreen() {
    return g_window != nullptr && (SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN) != 0;
}

void FreeCursor(bool free) {
    if (!SDL_RunOnMainThread(free ? &FreeCursorOnMainThread : &HoldCursorOnMainThread, nullptr,
                             false)) {
        LOG_ERROR(Render_Vulkan, "GRRport: the main thread did not take the cursor: {}",
                  SDL_GetError());
    }
}

bool IsCursorFree() {
    return g_free_cursor != 0;
}

void Fail(std::string_view english) {
    LOG_ERROR(Render_Vulkan, "GRRport: {}", english);
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Gravity Rush Remastered",
                             Language::Text(english).c_str(), nullptr);
    SDL_Event quit{.type = SDL_EVENT_QUIT};
    SDL_PushEvent(&quit);
}

} // namespace GrrPort::Window
