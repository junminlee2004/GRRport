// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <span>
#include <string_view>
#include <utility>

#include "common/logging/log.h"
#include "common/singleton.h"
#include "core/prompt_packs/prompt_packs.h"
#include "input/controller.h"
#include "video_core/grrport/grr/comics.h"
#include "video_core/grrport/grr/menu_mouse.h"
#include "video_core/grrport/grr/pause_menu.h"
#include "video_core/grrport/grr/scripts.h"
#include "video_core/grrport/grr/settings_page.h"
#include "video_core/grrport/grr/texts.h"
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
// void FUN_005dfbd0(map, bool hides): a frame of the map, for which it adds the speed to the zoom.
constexpr Hooks::Entry UpdateMap{0x5dfbd0, 6, Hooks::FramePrologue};
constexpr u64 MapState = 0x144;
constexpr s32 MapReady = 1;
// Where pins are close together a touch spreads them in a ring: 0 or 3 without one.
constexpr u64 MapRing = 0x148;
constexpr u64 MapAsks = 0x150;
constexpr u64 MapZoomSpeed = 0x178;
constexpr u64 MapZoom = 0x17c;
// 0 for the city, 1 for a part of it, more on the way between them.
constexpr u64 MapLevel = 0x1c8;
// void FUN_005d2880(missions, bool hides): a frame of the missions, three columns of cards. A
// column's scroll counts cards.
constexpr Hooks::Entry UpdateMissions{0x5d2880, 6, Hooks::FramePrologue};
constexpr u64 MissionsState = 0x54;
constexpr s32 MissionsReady = 1;
constexpr u64 MissionsPlaces = 0xc0;
constexpr u64 MissionsPlaceBytes = 0x30;
constexpr u64 MissionsSpeeds = 0x1ac;
constexpr u64 MissionsOpened = 0x400;
constexpr u32 MissionsColumns = 3;
// void FUN_005cb0c0(customize): a frame of the list of powers. Its scroll counts half screens.
constexpr Hooks::Entry UpdateCustomize{0x5cb0c0, 6, Hooks::FramePrologue};
constexpr u64 CustomizeShows = 0x60;
constexpr u64 CustomizeAsks = 0x78;
constexpr u64 CustomizeRowHeight = 0x1e8;
constexpr u64 CustomizeSpeed = 0x4b4;
constexpr u64 CustomizeState = 0x4d8;
constexpr s32 CustomizeReady = 2;
// Half of the menus' units across the screen, as wide as 960.
constexpr float HalfWidth = 4.8f;
// bool FUN_005a0d00(name): whether the comic of that name is open.
constexpr u64 IsOpen = 0x5a0d00;
// 0 for the PS Vita's menus.
constexpr u64 MenuStyle = 0x19e82c8;
// How many questions wait for an answer.
constexpr u64 Questions = 0x2308f50;

// Not 0 while the game does not let the touch pad open the select menu.
constexpr u64 NoSelect = 0x22d6615;

// The pad the menus read: the buttons held, and those pressed since the last frame.
constexpr u64 ActivePlayer = 0x22a34e4;
constexpr u64 PlayerUsers = 0x22ef900;
constexpr u64 PlayerBytes = 0x260;
constexpr u64 PadState = 0x40f490;
constexpr u64 PadPressed = 0x4;
constexpr u32 ButtonTriangle = 0x1000;
constexpr u32 ButtonL2 = 0x100;
constexpr u32 ButtonR2 = 0x200;
constexpr u32 ButtonR1 = 0x800;
constexpr u32 ButtonTouchPad = 0x100000;
// The number of the bit of the button that goes back.
constexpr u64 CancelButton = 0x19e83bc;

// The bubbles of pause.lua take the pad's buttons alone. A touch does what their button does.
constexpr const char* PauseScript = "/menu/pause.lua";
constexpr std::string_view NoTouch = "if use_no_touch_implementation == 1 then";
constexpr std::string_view Touch =
    "if use_no_touch_implementation == 1 then "
    "ComicDemo:setUserInteract(gcd.name, false, false, false, false) "
    "if gcd.touch_name == \"\" then "
    "if owner == \"pause2map\" then grrportOpenMap() owner = \"pause2game\" end "
    "gcd.touch_name = owner end";
// One more bubble leaves the menu as the one back to the game does, and then the select menu opens.
// The button font's characters.
constexpr char SquareIcon = 'g';
constexpr char R1Icon = 'j';
constexpr char MapKeyIcon = 'M';
constexpr const char* PauseComic = "pause";
constexpr const char* MapBubble = "pause2map";
constexpr std::string_view MapLabel = "grrport_map_menu";
constexpr std::string_view MapPrompt = "grrport_map_prompt";
constexpr std::string_view SetOption = R"(ComicDemo:playAnim(gcd.name, "pause2option", setting))";
constexpr std::string_view SetMap = R"(ComicDemo:playAnim(gcd.name, "pause2option", setting) )"
                                    R"(ComicDemo:playAnim(gcd.name, "pause2map", setting))";
constexpr std::string_view Square2Option = "OnButtonSquare = function()";
constexpr std::string_view R1ToMap =
    R"(OnButtonR1 = function() if gcd.touch_name == "" then grrportOpenMap() end )"
    R"(return gcd.OnBackward() end, OnButtonSquare = function())";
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
    R"(GameDatabase:set("ComicDemo", "pause2map", "Label", "grrport_map_menu") )"
    R"(GameDatabase:set("ComicDemo", "pause2map", "face", "btn02.gxt") )"
    R"(GameDatabase:set("ComicDemo", "pause2map", "startanim", "btn02") )"
    R"(GameDatabase:set("ComicDemo", "pause2map", "Button", "grrport_map_prompt") )"
    R"(GameDatabase:set("ComicDemo", gcd.name, "c02", "pause2map", "in") )"
    R"(GameDatabase:set("ComicDemo", gcd.name, "c03", "pause2map", "out") )"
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
// The game's thread: for how many frames more the touch pad is pressed to open the select menu.
// The first one after the pause menu is gone does it, unless something else is in its way.
constexpr u32 OpenTries = 120;
u32 g_open_select = 0;
// Whether the menus take input, and no question over them.
bool g_free = false;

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

template <typename T>
void Write(u64 at, T value) {
    std::memcpy(reinterpret_cast<void*>(at), &value, sizeof(value));
}

void Set(u64 at, u32 bits) {
    Write(at, Read<u32>(at) | bits);
}

u64 Pad() {
    using Function = u64 PS4_SYSV_ABI (*)(u32);
    const u32 user = Load<u32>(PlayerUsers + Load<u32>(ActivePlayer) * PlayerBytes);
    return reinterpret_cast<Function>(g_base + PadState - Hooks::CodeBase)(user);
}

// Where the buttons are that were pressed since the last frame.
u64 Pressed() {
    return Pad() + PadPressed;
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

// The pause menu's bubble leads to the select menu the way the touch pad does from the game.
void FollowMap(bool select, bool pause) {
    const bool asked = PauseMenu::Take(PauseMenu::Request::Map);
    if (select || pause) {
        const u64 pressed = Pressed();
        if (asked) {
            Set(pressed, ButtonTouchPad);
        }
        if (select) {
            g_open_select = 0;
        } else if ((Read<u32>(pressed) & ButtonTouchPad) != 0) {
            Set(pressed, ButtonR1);
        }
    } else if (g_open_select != 0) {
        g_open_select = Load<u8>(NoSelect) != 0 ? 0 : g_open_select - 1;
        Set(Pressed(), ButtonTouchPad);
    }
}

s32 PS4_SYSV_ABI OpenMap(void*) {
    g_open_select = OpenTries;
    return 0;
}

const u8* FindText(std::string_view key, u32 language) {
    if (key != MapLabel && key != MapPrompt) {
        return nullptr;
    }
    const u8* const like = Texts::Own(key == MapLabel ? "pause2option" : "prompt_square", language);
    if (like == nullptr) {
        return nullptr;
    }
    Texts::Record record = Texts::Decode(like);
    if (key == MapLabel) {
        return Texts::Keep(Texts::Plain(Texts::Say("Map & Menu", language), record));
    }
    std::ranges::replace(record.text, SquareIcon, PromptPacks::HasMenuKeys() ? MapKeyIcon : R1Icon);
    return Texts::Keep(record);
}

void PS4_SYSV_ABI BeforeComics(u32, const Hooks::Registers*, u64) {
    g_free = false;
    if (Load<u8>(MenuStyle) != 0) {
        return;
    }
    const bool select = ComicOpen("select");
    const bool pause = ComicOpen(PauseComic);
    const bool open = select || pause;
    g_last_frame.store(open ? Clock::now().time_since_epoch().count() : 0,
                       std::memory_order_relaxed);
    const bool free = g_free = open && Load<s32>(Questions) <= 0;
    // The options page may show the port's rows, which take the mouse themselves.
    MenuMouse::Look(free);
    PlaceFinger(free && !SettingsPage::ShowsOwnRows());
    FollowMap(select, pause);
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

// The wheel makes the map larger or smaller by some 14% a notch, R2 and L2 fourfold in a second.
void PS4_SYSV_ABI BeforeMap(u32, const Hooks::Registers* registers, u64) {
    static Clock::time_point last;
    const Clock::time_point now = Clock::now();
    const float seconds = std::min(std::chrono::duration<float>(now - last).count(), 0.05f);
    last = now;
    const u64 map = registers->rdi;
    if (!g_free || static_cast<u8>(registers->rsi) != 0 || Read<s32>(map + MapState) != MapReady ||
        Read<u8>(map + MapAsks) != 0 || Read<u32>(map + MapLevel) > 1) {
        return;
    }
    const s32 ring = Read<s32>(map + MapRing);
    if (ring == 0 || ring == 3) {
        const u32 held = Read<u32>(Pad());
        const float push = 0.05f * MenuMouse::Now().wheel +
                           0.5f * seconds * ((held & ButtonR2) != 0 ? 1.0f : 0.0f) -
                           0.5f * seconds * ((held & ButtonL2) != 0 ? 1.0f : 0.0f);
        Write(map + MapZoomSpeed,
              Read<float>(map + MapZoomSpeed) + push * Read<float>(map + MapZoom));
    }
}

// The speed that moves a list by so far: it falls by a tenth a frame, and the list stands once it
// is below the least one.
float ListSpeed(float distance, float least) {
    return distance == 0.0f ? 0.0f : distance / 9.0f + std::copysign(least, distance);
}

// The wheel moves the column under the mouse by a card a notch.
void PS4_SYSV_ABI BeforeMissions(u32, const Hooks::Registers* registers, u64) {
    const u64 page = registers->rdi;
    if (!g_free || static_cast<u8>(registers->rsi) != 0 ||
        Read<s32>(page + MissionsState) != MissionsReady || Read<u64>(page + MissionsOpened) != 0) {
        return;
    }
    const MenuMouse::State& mouse = MenuMouse::Now();
    const auto away = [&](u32 column) {
        const float x = Read<float>(page + MissionsPlaces + column * MissionsPlaceBytes);
        return std::abs(x / HalfWidth - (mouse.x / 480.0f - 1.0f));
    };
    u32 nearest = 0;
    for (u32 column = 1; column < MissionsColumns; ++column) {
        nearest = away(column) < away(nearest) ? column : nearest;
    }
    const u64 speed = page + MissionsSpeeds + nearest * sizeof(float);
    Write(speed, Read<float>(speed) + ListSpeed(-mouse.wheel, 0.02f));
}

void PS4_SYSV_ABI BeforeCustomize(u32, const Hooks::Registers* registers, u64) {
    const u64 page = registers->rdi;
    if (!g_free || Read<s32>(page + CustomizeState) != CustomizeReady ||
        Read<s32>(page + CustomizeShows) != 1 || Read<u8>(page + CustomizeAsks) != 0) {
        return;
    }
    const float distance = -MenuMouse::Now().wheel * Read<float>(page + CustomizeRowHeight);
    Write(page + CustomizeSpeed, Read<float>(page + CustomizeSpeed) + ListSpeed(distance, 0.01f));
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
        !ok(Hooks::ObserveEntry(module_base, UpdateOptions, c, capacity, &BeforeOptions, 0)) ||
        !ok(Hooks::ObserveEntry(module_base, UpdateMap, c, capacity, &BeforeMap, 0)) ||
        !ok(Hooks::ObserveEntry(module_base, UpdateMissions, c, capacity, &BeforeMissions, 0)) ||
        !ok(Hooks::ObserveEntry(module_base, UpdateCustomize, c, capacity, &BeforeCustomize, 0))) {
        LOG_ERROR(Input, "GRRport: the PS Vita menus are not the expected code");
        return;
    }
    Texts::Add(&FindText);
    Comics::Change(PauseComic, PauseScript, TitleComic::MapChunks,
                   [](std::span<const TitleComic::Chunk> table, const TitleComic::ReadFile& read) {
                       return TitleComic::AddMap(table, read, MapBubble);
                   });
    Scripts::Change(PauseScript,
                    {{NoTouch, Touch},
                     {Circle, MenuCircle},
                     {Triangle, MenuTriangle},
                     {Cross, MenuCross},
                     {Square, MenuSquare},
                     {SetOption, SetMap},
                     {Square2Option, R1ToMap},
                     {OpenPause, PromptsOpenPause}},
                    {{"grrportOpenMap", &OpenMap}});
    Scripts::Change(SelectScript, {{Forward, TabsForward}});
}

} // namespace GrrPort::Grr::VitaMenus
