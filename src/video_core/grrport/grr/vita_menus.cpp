// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <string_view>
#include <utility>

#include "common/logging/log.h"
#include "common/singleton.h"
#include "input/controller.h"
#include "video_core/grrport/grr/menu_mouse.h"
#include "video_core/grrport/grr/scripts.h"
#include "video_core/grrport/grr/settings_page.h"
#include "video_core/grrport/grr/vita_menus.h"
#include "video_core/grrport/hooks.h"

namespace GrrPort::Grr::VitaMenus {

namespace {

// void FUN_0059ea70(): each frame, after the touches are read, gives the open comics the pad.
constexpr Hooks::Entry UpdateComics{0x59ea70, 6, Hooks::FramePrologue};
// void FUN_005c4340(page): a frame of the page of options that the pause menu opens. Its bubbles
// Back and Reset have set their bits once they are touched, while no other one is chosen.
constexpr Hooks::Entry UpdateOptions{0x5c4340, 6, Hooks::FramePrologue};
constexpr u64 OptionsShow = 0x5b;
constexpr u64 OptionsChosen = 0xf8;
constexpr u64 OptionsTouched = 0x128;
constexpr u64 OptionsState = 0x1a8;
constexpr s32 OptionsLoaded = 2;
constexpr u32 TouchedBack = 1;
constexpr u32 TouchedReset = 2;
// bool FUN_005a0d00(name): whether the comic of that name is open.
constexpr u64 IsOpen = 0x5a0d00;
// 0 for the PS Vita's menus.
constexpr u64 MenuStyle = 0x19e82c8;
// How many questions wait for an answer.
constexpr u64 Questions = 0x2308f50;

// The pad the menus read: the buttons pressed since the last frame.
constexpr u64 ActivePlayer = 0x22a34e4;
constexpr u64 PlayerUsers = 0x22ef900;
constexpr u64 PlayerBytes = 0x260;
constexpr u64 PadState = 0x40f490;
constexpr u64 PadPressed = 0x4;
constexpr u32 ButtonTriangle = 0x1000;
constexpr u32 ButtonTouchPad = 0x100000;
// The number of the bit of the button that goes back.
constexpr u64 CancelButton = 0x19e83bc;

// The bubbles of pause.lua take the pad's buttons alone. A touch does what their button does.
constexpr const char* PauseScript = "/menu/pause.lua";
constexpr std::string_view NoTouch = "if use_no_touch_implementation == 1 then";
constexpr std::string_view Touch =
    "if use_no_touch_implementation == 1 then "
    "ComicDemo:setUserInteract(gcd.name, false, false, false, false) "
    "if gcd.touch_name == \"\" then gcd.touch_name = owner end";
// The comic looks its buttons' prompts up once, as it loads.
constexpr std::string_view Circle = R"("Button", "prompt_circle")";
constexpr std::string_view MenuCircle = R"("Button", "menu_prompt_circle")";
constexpr std::string_view Triangle = R"("Button", "prompt_triangle")";
constexpr std::string_view MenuTriangle = R"("Button", "menu_prompt_triangle")";
constexpr std::string_view Cross = R"("Button", "prompt_cross")";
constexpr std::string_view MenuCross = R"("Button", "menu_prompt_cross")";
constexpr std::string_view Square = R"("Button", "prompt_square")";
constexpr std::string_view MenuSquare = R"("Button", "menu_prompt_square")";
// The bubbles of the options page want a button's prompt as those of pause.lua have, and show the
// name of its place without one.
constexpr std::string_view OpenPause = "ComicDemo:open(gcd.name)";
constexpr std::string_view PromptsOpenPause =
    R"(GameDatabase:set("ComicDemo", "cancel", "Button", "menu_prompt_circle") )"
    R"(GameDatabase:set("ComicDemo", "reset", "Button", "menu_prompt_triangle") )"
    R"(ComicDemo:open(gcd.name))";

// select.lua has no buttons for its tabs. L1 and R1 go around them as a touch on one does, not
// while a tutorial wants a certain one.
constexpr const char* SelectScript = "/menu/select.lua";
constexpr std::string_view Forward = "OnForward = function()";
constexpr std::string_view TabsForward =
    R"(GrrportTab = function(step) )"
    R"(local get = function(key) return GameDatabase:get("Menu", "SelectMenu", key) end )"
    R"(if gcd.touch_name ~= "" or not get("Transition") or get("TutorialMap") )"
    R"(or get("TutorialCustom") or get("TutorialHelp") then return 0 end )"
    R"(local tabs = {"map", "log", "custom"} )"
    R"(local count = get("DisableCustom") and 2 or 3 )"
    R"(for i = 1, count do if tabs[i] == gcd.current_submenu then )"
    R"(ComicDemo:setUserInteract(gcd.name, false, false, false, false) )"
    R"(gcd.touch_name = "btn"..tabs[(i - 1 + step) % count + 1] return 0 end end )"
    R"(return 0 end, )"
    R"(OnButtonL1 = function() return gcd.GrrportTab(-1) end, )"
    R"(OnButtonR1 = function() return gcd.GrrportTab(1) end, )"
    R"(OnForward = function())";

VAddr g_base = 0;

using Clock = std::chrono::steady_clock;
// The last frame with one of the menus. Without one for so long it is gone.
constexpr std::chrono::seconds Gone{1};
std::atomic<Clock::rep> g_last_frame{0};

template <typename T>
T Read(u64 at) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(at), sizeof(value));
    return value;
}

template <typename T>
T Load(u64 address) {
    return Read<T>(g_base + address - Hooks::CodeBase);
}

void Set(u64 at, u32 bits) {
    bits |= Read<u32>(at);
    std::memcpy(reinterpret_cast<void*>(at), &bits, sizeof(bits));
}

// Where the buttons are that were pressed since the last frame.
u64 Pressed() {
    using Function = u64 PS4_SYSV_ABI (*)(u32);
    const u32 user = Load<u32>(PlayerUsers + Load<u32>(ActivePlayer) * PlayerBytes);
    return reinterpret_cast<Function>(g_base + PadState - Hooks::CodeBase)(user) + PadPressed;
}

u32 CancelBit() {
    return 1u << (Load<u32>(CancelButton) & 31);
}

bool ComicOpen(const char* name) {
    using Function = u8 PS4_SYSV_ABI (*)(const char*);
    return reinterpret_cast<Function>(g_base + IsOpen - Hooks::CodeBase)(name) != 0;
}

// Puts the finger where the mouse's button holds it, for a frame at least after each click.
void PlaceFinger(bool allowed) {
    static MenuMouse::State last;
    static bool down = false;
    const MenuMouse::State& mouse = MenuMouse::Now();
    const bool was_down = std::exchange(down, allowed && (mouse.pressed || mouse.held));
    if (down) {
        last = mouse;
    }
    if (down || was_down) {
        // It is lifted where it was.
        (*Common::Singleton<Input::GameControllers>::Instance())[0]->SetTouchpadState(
            0, down, std::clamp(last.x / 960.0f, 0.0f, 1.0f),
            std::clamp(last.y / 540.0f, 0.0f, 1.0f));
    }
}

void PS4_SYSV_ABI BeforeComics(u32, const Hooks::Registers*, u64) {
    if (Load<u8>(MenuStyle) != 0) {
        return;
    }
    const bool select = ComicOpen("select");
    const bool open = select || ComicOpen("pause");
    g_last_frame.store(open ? Clock::now().time_since_epoch().count() : 0,
                       std::memory_order_relaxed);
    const bool free = open && Load<s32>(Questions) <= 0;
    // The options page may show the port's rows, which take the mouse themselves.
    MenuMouse::Look(free);
    PlaceFinger(free && !SettingsPage::ShowsOwnRows());
    if (!free) {
        return;
    }
    const u64 pressed = Pressed();
    if (MenuMouse::TakeBack()) {
        Set(pressed, CancelBit());
    }
    // The select menu closes on the touch pad alone.
    if (select && (Read<u32>(pressed) & CancelBit()) != 0) {
        Set(pressed, ButtonTouchPad);
    }
}

void PS4_SYSV_ABI BeforeOptions(u32, const Hooks::Registers* registers, u64) {
    const u64 page = registers->rdi;
    if (Read<u8>(page + OptionsShow) == 0 || Read<s32>(page + OptionsState) != OptionsLoaded ||
        Read<s32>(page + OptionsChosen) != -1 || Load<s32>(Questions) > 0) {
        return;
    }
    const u32 pressed = Read<u32>(Pressed());
    if ((pressed & CancelBit()) != 0) {
        Set(page + OptionsTouched, TouchedBack);
    } else if ((pressed & ButtonTriangle) != 0 && !SettingsPage::ShowsOwnRows()) {
        Set(page + OptionsTouched, TouchedReset);
    }
}

} // namespace

bool Open() {
    const Clock::rep last = g_last_frame.load(std::memory_order_relaxed);
    return last != 0 && Clock::now() - Clock::time_point{Clock::duration{last}} < Gone;
}

void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    g_base = module_base;
    const auto ok = [](Hooks::Result result) {
        return result == Hooks::Result::Hooked || result == Hooks::Result::Chained;
    };
    if (!ok(Hooks::ObserveEntry(module_base, UpdateComics, c, capacity, &BeforeComics, 0)) ||
        !ok(Hooks::ObserveEntry(module_base, UpdateOptions, c, capacity, &BeforeOptions, 0))) {
        LOG_ERROR(Input, "GRRport: the PS Vita menus are not the expected code");
        return;
    }
    Scripts::Change(PauseScript, {{NoTouch, Touch},
                                  {Circle, MenuCircle},
                                  {Triangle, MenuTriangle},
                                  {Cross, MenuCross},
                                  {Square, MenuSquare},
                                  {OpenPause, PromptsOpenPause}});
    Scripts::Change(SelectScript, {{Forward, TabsForward}});
}

} // namespace GrrPort::Grr::VitaMenus
