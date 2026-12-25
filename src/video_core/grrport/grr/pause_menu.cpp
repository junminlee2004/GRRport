// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include "video_core/grrport/grr/menu_mouse.h"
#include "video_core/grrport/grr/pause_menu.h"

namespace GrrPort::Grr::PauseMenu {

bool Open() {
    return MenuMouse::MenuOpen();
}

} // namespace GrrPort::Grr::PauseMenu

// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <atomic>
#include <chrono>
#include <cstring>

#include "common/logging/log.h"
#include "video_core/grrport/grr/pause_menu.h"
#include "video_core/grrport/hooks.h"

namespace GrrPort::Grr::PauseMenu {

namespace {

using Clock = std::chrono::steady_clock;

// void FUN_006031e0(menu, int): a frame of the menu, 1 while it closes.
constexpr Hooks::Entry MenuFrame{0x6031e0, 6, Hooks::FramePrologue};
// The menu's state, 0 once it is closed, its tab, and the one it goes to or -1.
constexpr u64 MenuState = 0x50;
constexpr u64 MenuTab = 0x90;
constexpr u64 MenuNextTab = 0x94;
constexpr s32 StateClosed = 0;
constexpr s32 StateActive = 1;
constexpr s32 TabMap = 0;
constexpr s32 TabSettings = 3;
// The map as it opens without the other tabs.
constexpr s32 TabMapAlone = 6;
// bool FUN_0040ae20(name): a flag of the menu's. While one of these is set it asks a question.
constexpr u64 GetFlag = 0x40ae20;
constexpr char ReturnToTitle[] = "CodeTriggeredReturnToTitle";
constexpr char CancelMission[] = "CodeTriggeredCancelMission";
// The number of the bit of the button that confirms: 0xe for Cross, 0xd for Circle.
constexpr u64 ConfirmButton = 0x19e83b8;
constexpr u32 CircleBit = 0xd;

VAddr g_base = 0;
std::atomic<Page> g_page{Page::None};
// Without a frame for so long the menu is gone, as when the scene under it unloads.
constexpr std::chrono::seconds Gone{1};
std::atomic<Clock::rep> g_last_frame{0};
std::atomic<u32> g_requests{0};

template <typename T>
T Load(u64 address) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
    return value;
}

u64 Data(u64 address) {
    return g_base + address - Hooks::CodeBase;
}

bool Flag(const char* name) {
    using Function = u8 PS4_SYSV_ABI (*)(const char*);
    return reinterpret_cast<Function>(Data(GetFlag))(name) != 0;
}

Page PageOf(u64 menu) {
    const s32 state = Load<s32>(menu + MenuState);
    if (state == StateClosed) {
        return Page::None;
    }
    if (state != StateActive || Load<s32>(menu + MenuNextTab) != -1 || Flag(ReturnToTitle) ||
        Flag(CancelMission)) {
        return Page::Other;
    }
    const s32 tab = Load<s32>(menu + MenuTab);
    return tab == TabSettings                    ? Page::Settings
           : tab == TabMap || tab == TabMapAlone ? Page::Map
                                                 : Page::Other;
}

void PS4_SYSV_ABI OnMenuFrame(u32, const Hooks::Arguments* arguments, u64) {
    g_last_frame.store(Clock::now().time_since_epoch().count(), std::memory_order_relaxed);
    g_page.store(PageOf(arguments->rdi), std::memory_order_release);
}

} // namespace

Page Shown() {
    const Page page = g_page.load(std::memory_order_acquire);
    const Clock::time_point last{Clock::duration{g_last_frame.load(std::memory_order_relaxed)}};
    return page != Page::None && Clock::now() - last < Gone ? page : Page::None;
}

bool Open() {
    return Shown() != Page::None;
}

bool CrossConfirms() {
    return g_base == 0 || Load<u32>(Data(ConfirmButton)) != CircleBit;
}

void Ask(Request request) {
    g_requests.fetch_or(static_cast<u32>(request), std::memory_order_relaxed);
}

bool Take(Request request) {
    const u32 bit = static_cast<u32>(request);
    return (g_requests.fetch_and(~bit, std::memory_order_relaxed) & bit) != 0;
}

void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    g_base = module_base;
    const Hooks::Result result =
        Hooks::ObserveReturn(module_base, MenuFrame, c, capacity, &OnMenuFrame, 0);
    if (result != Hooks::Result::Hooked && result != Hooks::Result::Chained) {
        LOG_ERROR(Loader, "GRRport: the pause menu is not the expected code: its keys are the "
                          "player's own");
    }
}

} // namespace GrrPort::Grr::PauseMenu
