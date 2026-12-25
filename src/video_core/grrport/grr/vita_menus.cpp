// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <string_view>

#include "common/logging/log.h"
#include "common/singleton.h"
#include "input/controller.h"
#include "video_core/grrport/grr/menu_mouse.h"
#include "video_core/grrport/grr/scripts.h"
#include "video_core/grrport/grr/vita_menus.h"
#include "video_core/grrport/hooks.h"

namespace GrrPort::Grr::VitaMenus {

namespace {

// void FUN_0059ea70(): each frame, after the touches are read, gives the open comics the pad.
constexpr Hooks::Entry UpdateComics{0x59ea70, 6, Hooks::FramePrologue};
// bool FUN_005a0d00(name): whether the comic of that name is open.
constexpr u64 IsOpen = 0x5a0d00;
// 0 for the PS Vita's menus.
constexpr u64 MenuStyle = 0x19e82c8;
// How many questions wait for an answer.
constexpr u64 Questions = 0x2308f50;

// The bubbles of pause.lua take the pad's buttons alone. A touch does what their button does.
constexpr const char* PauseScript = "/menu/pause.lua";
constexpr std::string_view NoTouch = "if use_no_touch_implementation == 1 then";
constexpr std::string_view Touch =
    "if use_no_touch_implementation == 1 then "
    "ComicDemo:setUserInteract(gcd.name, false, false, false, false) "
    "if gcd.touch_name == \"\" then gcd.touch_name = owner end";

VAddr g_base = 0;

using Clock = std::chrono::steady_clock;
// The last frame with one of the menus. Without one for so long it is gone.
constexpr std::chrono::seconds Gone{1};
std::atomic<Clock::rep> g_last_frame{0};

template <typename T>
T Load(u64 address) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(g_base + address - Hooks::CodeBase),
                sizeof(value));
    return value;
}

bool ComicOpen(const char* name) {
    using Function = u8 PS4_SYSV_ABI (*)(const char*);
    return reinterpret_cast<Function>(g_base + IsOpen - Hooks::CodeBase)(name) != 0;
}

// Puts the finger where the mouse's button holds it.
void PlaceFinger(bool open) {
    static MenuMouse::Finger last;
    MenuMouse::Finger finger = MenuMouse::TakeFinger();
    finger.down = finger.down && open;
    if (finger.down || last.down) {
        auto* const pad = (*Common::Singleton<Input::GameControllers>::Instance())[0];
        // It is lifted where it was.
        const MenuMouse::Finger& at = finger.down ? finger : last;
        pad->SetTouchpadState(0, finger.down, std::clamp(at.x / 960.0f, 0.0f, 1.0f),
                              std::clamp(at.y / 540.0f, 0.0f, 1.0f));
    }
    last = finger;
}

void PS4_SYSV_ABI BeforeComics(u32, const Hooks::Registers*, u64) {
    if (Load<u8>(MenuStyle) != 0) {
        return;
    }
    const bool open = ComicOpen("pause") || ComicOpen("select");
    g_last_frame.store(open ? Clock::now().time_since_epoch().count() : 0,
                       std::memory_order_relaxed);
    PlaceFinger(open && Load<s32>(Questions) <= 0);
}

} // namespace

bool Open() {
    const Clock::rep last = g_last_frame.load(std::memory_order_relaxed);
    return last != 0 && Clock::now() - Clock::time_point{Clock::duration{last}} < Gone;
}

void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    g_base = module_base;
    if (Hooks::ObserveEntry(module_base, UpdateComics, c, capacity, &BeforeComics, 0) !=
        Hooks::Result::Hooked) {
        LOG_ERROR(Input, "GRRport: the PS Vita menus are not the expected code");
        return;
    }
    Scripts::Change(PauseScript, {{NoTouch, Touch}});
}

} // namespace GrrPort::Grr::VitaMenus
