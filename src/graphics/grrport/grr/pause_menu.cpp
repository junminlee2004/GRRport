// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "common/logging/log.h"
#include "core/prompt_packs/prompt_packs.h"
#include "core/recompiled/recompiled.h"
#include "graphics/grrport/grr/pause_menu.h"
#include "graphics/grrport/grr/texts.h"
#include "graphics/grrport/grr/vita_menus.h"
#include "graphics/grrport/hooks.h"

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

// The button font's number in a text's look.
constexpr u8 ButtonFont = 3;
// Texts of the menu alone, by how their keys start; the Settings tab's caption is SettingsPage's.
constexpr std::string_view MenuTexts[]{"map_screen_", "tutorial_screen_controls_",
                                       "custom_view_tutorial", "info_icon_custom"};
constexpr std::string_view SettingsCaption = "map_screen_options_controls_";
// Texts the game shows elsewhere too: a question's buttons, "... to turn help off", and "Press ...
// to continue", whose key is known by its hash alone.
constexpr std::string_view HelpText = "select_00";
constexpr std::string_view SharedTexts[]{"prompt_cross", "prompt_circle", HelpText};
constexpr u32 ContinueHash = 0xfd9212fe;
// Before the name of a button's prompt, for texts of the port's scripts: the game looks some of
// them up long before the menu shows.
constexpr std::string_view OfMenu = "menu_";
// The buttons in the bubbles of the PS Vita menus.
constexpr std::string_view VitaTexts[]{"prompt_square", "prompt_triangle"};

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
    return Core::Recompiled::Call(reinterpret_cast<Function>(Data(GetFlag)), name) != 0;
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

// The game's hash of a text's key, FNV-1a.
constexpr u32 HashOf(std::string_view key) {
    u32 hash = 0x811c9dc5;
    for (const char c : key) {
        hash = (hash ^ static_cast<u8>(c)) * 0x1000193;
    }
    return hash;
}

// Puts the wheel in the place of L2 and R2, which scroll in these captions: "A/B Scroll". False for
// a caption without them.
bool ScrollByWheel(std::vector<Texts::Prompt>& prompts) {
    const bool scrolls =
        std::erase_if(prompts, [](const Texts::Prompt& prompt) { return prompt.icon == "A"; }) != 0;
    for (Texts::Prompt& prompt : prompts) {
        prompt.icon = scrolls && prompt.icon == "B" ? "O" : prompt.icon;
    }
    return scrolls;
}

const u8* FindText(std::string_view key, u32 language) {
    const bool own_name =
        key.starts_with(OfMenu) && key.substr(OfMenu.size()).starts_with("prompt_");
    if (own_name) {
        key.remove_prefix(OfMenu.size());
        if (!PromptPacks::HasMenuKeys()) {
            return Texts::Own(std::string(key).c_str(), language);
        }
    }
    // The bubble that closes the Vita menus' help. The American text is white on white after its
    // first word.
    const bool help = key == HelpText && VitaMenus::Open();
    if ((!PromptPacks::HasMenuKeys() && !help) || key.starts_with(SettingsCaption)) {
        return nullptr;
    }
    const bool of_menu = std::ranges::any_of(
        MenuTexts, [&](std::string_view start) { return key.starts_with(start); });
    const auto shared = [&] {
        return std::ranges::find(SharedTexts, key) != std::end(SharedTexts) ||
               HashOf(key) == ContinueHash;
    };
    const auto vita = [&] {
        return VitaMenus::Open() && std::ranges::find(VitaTexts, key) != std::end(VitaTexts);
    };
    if (!own_name && !of_menu && !(Open() && shared()) && !vita()) {
        return nullptr;
    }
    const u8* const own = Texts::Own(std::string(key).c_str(), language);
    if (own == nullptr) {
        return nullptr;
    }
    Texts::Record record = Texts::Decode(own);
    if (std::vector<Texts::Prompt> prompts = Texts::PromptsOf(record); ScrollByWheel(prompts)) {
        record = Texts::Caption(prompts, record);
    }
    for (Texts::Run& run : record.runs) {
        run.look[0] = help ? 1 : run.look[0];
        if (run.look[1] != ButtonFont) {
            continue;
        }
        const std::string_view icons =
            Texts::Part(record.text, run.first - 1u, run.last - run.first + 1u);
        const size_t at = icons.data() - record.text.data();
        for (size_t i = at; i < at + icons.size(); i++) {
            record.text[i] = KeyOf(record.text[i]);
        }
    }
    return Texts::Keep(record);
}

void PS4_SYSV_ABI OnMenuFrame(u32, const Hooks::Arguments* arguments, u64) {
    g_last_frame.store(Clock::now().time_since_epoch().count(), std::memory_order_relaxed);
    g_page.store(PageOf(arguments->rdi), std::memory_order_release);
}

} // namespace

Page Shown() {
    if (VitaMenus::Open()) {
        return Page::Other;
    }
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

char KeyOf(char button) {
    if (!PromptPacks::HasMenuKeys()) {
        return button;
    }
    const bool cross = CrossConfirms();
    switch (button) {
    case 'e': // Circle
        return cross ? '0' : '5';
    case 'h': // Cross
        return cross ? '5' : '0';
    case 'f': // Triangle
        return '3';
    case 'g': // Square
        return '1';
    case 'i': // L1
        return 'N';
    case 'j': // R1
        return '9';
    case 'k': // The left stick
        return '6';
    case 'A': // L2
        return '7';
    case 'B': // R2
        return '8';
    default:
        return button;
    }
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
        return;
    }
    Texts::Add(&FindText);
}

} // namespace GrrPort::Grr::PauseMenu
