// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_video.h>

#include "common/logging/log.h"
#include "core/prompt_packs/prompt_packs.h"
#include "core/recompiled/recompiled.h"
#include "graphics/grrport/grr/menu_mouse.h"
#include "graphics/grrport/grr/pause_menu.h"
#include "graphics/grrport/grr/settings_page.h"
#include "graphics/grrport/grr/texts.h"
#include "graphics/grrport/grr/vita_menus.h"
#include "graphics/grrport/hooks.h"
#include "graphics/grrport/window.h"
#include "imgui/renderer/imgui_core.h"

namespace GrrPort::Grr::MenuMouse {

namespace {

using Clock = std::chrono::steady_clock;

// void FUN_006031e0(menu, closing): an update of the pause menu and, within it, of its tabs.
constexpr Hooks::Entry UpdateMenu{0x6031e0, 6, Hooks::FramePrologue};
// void FUN_012c7bb0(view): an update of a question, which reads the pad. The view shows while +0x19
// is set, and +0x1fc is not 0 once it is answered.
constexpr Hooks::Entry UpdateQuestion{0x12c7bb0, 6, Hooks::FramePrologue};
// void FUN_012b16b0(view): the same for a question of the scripts, as on the title screen, and of
// the PS Vita menus.
constexpr Hooks::Entry UpdateScriptQuestion{0x12b16b0, 6, Hooks::FramePrologue};
constexpr u64 QuestionShows = 0x19;
constexpr u64 QuestionAnswer = 0x1fc;
// void FUN_0060fda0(gallery, closing): an update of the title screen's Gallery, which goes on after
// it has closed.
constexpr Hooks::Entry UpdateGallery{0x60fda0, 6, Hooks::FramePrologue};
// void FUN_0046b8e0(float x, float y, float* width, float* height, style, key): draws the text of a
// key, or measures it later where the pointers are not null.
constexpr Hooks::Entry DrawLabel{0x46b8e0, 6, Hooks::FramePrologue};
constexpr u64 StyleBytes = 0x58;
// const u8* FUN_004748c0(texts, key): the record of a key.
constexpr u64 FindRecord = 0x4748c0;
constexpr u64 TextTable = 0x22d3e88;
// The menu's tab and the one it goes to, or -1. Those with an icon at the top, from the map on, and
// the first of them that shows there.
constexpr u64 MenuTab = 0x90;
constexpr u64 MenuNextTab = 0x94;
constexpr s32 SettingsTab = 3;
constexpr s32 IconTabs = 4;
constexpr s32 FirstIcon = 3;
constexpr s32 TabMap = 0;
constexpr s32 TabMissions = 1;
constexpr s32 TabSkills = 2;
constexpr s32 TabTutorials = 5;
constexpr s32 TabMapAlone = 6;
// bool FUN_00605a10(menu, tab): whether the tab takes the pad. FUN_005974d0(name) plays a sound.
constexpr u64 TakesPad = 0x605a10;
constexpr u64 PlaySound = 0x5974d0;
// The menu's pages.
constexpr u64 MissionsPage = 0xa0;
constexpr u64 SkillsPage = 0xa8;
constexpr u64 MapPage = 0xb0;
// The lists of the missions and of the skills, one of 0x28 bytes for each category: the selected
// row, the first that shows, and from +0x10 the rows' begin and end. Clearing the flags has the
// page show another selection, and other rows.
constexpr u64 MissionsCategory = 0xb8;
constexpr u64 Missions = 0x22e2720;
constexpr u64 MissionBytes = 0x68;
constexpr u64 MissionsSelection = 0x22e3619;
constexpr u64 MissionsRows = 0x22e3618;
constexpr u64 SkillsCategory = 0xa8;
constexpr u64 Skills = 0x22defa0;
constexpr u64 SkillBytes = 0x100;
constexpr u64 SkillsSelection = 0x22e01b1;
constexpr u64 ListBytes = 0x28;
constexpr u64 ListFirst = 0x4;
constexpr u64 ListBegin = 0x10;
constexpr u64 ListEnd = 0x18;
// The same of the tutorials, of which there is one list, and what is not 0 in both bytes while one
// of them shows.
constexpr u64 TutorialsFirst = 0x22ed5e8;
constexpr u64 TutorialsCount = 0x22ed5ec;
constexpr u64 TutorialsSelected = 0x22ed5f0;
constexpr u64 TutorialsSelection = 0x22ed694;
constexpr u64 TutorialsRows = 0x22ed695;
constexpr u64 TutorialShows = 0x22ed5f4;
// The map's zoom, 1 to 3, which Triangle takes on to 3 and then back.
constexpr u64 MapZoom = 0xfc;
constexpr s32 MapDistrict = 2;
constexpr s32 MapNearest = 3;
// void FUN_006365e0(page): draws the map. void FUN_005b8390(scene, node, params): draws a scene, by
// the matrix from its space to the clip space at params +0x40.
constexpr Hooks::Entry DrawMap{0x6365e0, 6, Hooks::FramePrologue};
constexpr Hooks::Entry DrawScene{0x5b8390, 6, Hooks::FramePrologue};
constexpr u64 SceneMatrix = 0x40;
// The map's page: whether it is the map to warp from, its parts, of which 0 is the city, the one
// that shows, the target's callout, the frames since a selection, the details and the state.
constexpr u64 MapMode = 0x54;
constexpr s32 MapToWarp = 1;
constexpr u64 MapParts = 0xc0;
constexpr u64 MapCallout = 0xe0;
constexpr u64 MapSince = 0xf0;
constexpr u64 MapPart = 0xf8;
constexpr s32 MapUnderground = 5;
constexpr u64 MapDetails = 0x128;
constexpr u64 MapState = 0x140;
// The details with a text (FUN_0063b100), which the missions' and the powers' page have too: their
// state, and how far the text is scrolled and can be, in pixels.
constexpr u64 PageDetails = 0x60;
constexpr s32 DetailsClosed = 0;
constexpr s32 DetailsOpen = 5;
constexpr u64 DetailsScroll = 0x4c;
constexpr u64 DetailsEnd = 0x50;
constexpr u64 PartScene = 0x8;
constexpr u64 PartState = 0x24;
constexpr s32 PartShown = 2;
constexpr u64 PartIcons = 0xd0;
constexpr u64 PartIconsEnd = 0xd8;
constexpr u64 PartSelected = 0xe8;
constexpr u64 PartDistricts = 0xf0;
constexpr u64 DistrictSelected = 0x4;
constexpr u64 IconStatus = 0x8;
constexpr u64 IconScene = 0x10;
constexpr u64 IconMission = 0x40;
constexpr s32 IconPlayer = -3;
constexpr u64 KatHouse = 0x22e41b0;
constexpr u64 Manhole = 0x22e41b4;
// What the page calls: Part** (parts, id), District** (districts, id), (page, type),
// (details, type, status, mission), const char* (page, part, details open) and int ().
constexpr u64 FindPart = 0x12c1e70;
constexpr u64 FindDistrict = 0x12c2100;
constexpr u64 ShowCallout = 0x628190;
constexpr u64 ShowDetails = 0x63afc0;
constexpr u64 MapCaptionOf = 0x635e60;
constexpr u64 MapCaption = 0x22e3d58;
constexpr u64 MapRestriction = 0x40af50;
constexpr s32 NoZooming = 2;
constexpr s32 NoSelecting = 4;
constexpr u64 PlayAnimation = 0x98;
constexpr u64 IsPlaying = 0x158;
// The Gallery: its state, the frames since the last step, what shows, where the picture is, in
// halves of the screen, its zoom, and the scenes of the categories and of the rows below them.
constexpr u64 GalleryState = 0x50;
constexpr s32 GalleryClosed = 0;
constexpr u64 GallerySince = 0x58;
constexpr s32 GalleryRests = 10;
constexpr u64 GalleryShows = 0x5c;
constexpr s32 ShowsItems = 0;
constexpr s32 ShowsPicture = 1;
constexpr s32 ShowsMovie = 2;
constexpr u64 PicturePlace = 0x60;
constexpr u64 PictureZoom = 0x68;
constexpr u64 GalleryCategories = 0x78;
constexpr u64 GalleryRows = 0xa8;
// The lists that are open, one within the other, and of a list its selected item and its items. Of
// an item, its picture, and float FUN_0040dbd0(picture): the zoom that fits it to the screen.
constexpr u64 GalleryPath = 0x22e0420;
constexpr u64 GalleryPathEnd = 0x22e0428;
constexpr u64 ItemSelected = 0x30;
constexpr u64 ItemPicture = 0x48;
constexpr u64 ItemChildren = 0x68;
constexpr u64 FitZoom = 0x40dbd0;
// Where the Gallery's captions end, how large the picture's is drawn, whether the player has it
// shown, and what is not 0 in both bytes until the game has set its fonts and shows it.
constexpr float GalleryCaptionEnd = 912.0f;
constexpr float PictureCaptionScale = 0.93f;
constexpr u64 PictureCaption = 0x19e84b0;
constexpr u64 PictureOpens = 0x22e1588;
constexpr u64 DefaultStyle = 0x22d3d30;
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
constexpr u64 PadStick = 0x6c;
using Stick = std::array<float, 2>;
constexpr u32 ButtonUp = 0x10;
constexpr u32 ButtonRight = 0x20;
constexpr u32 ButtonDown = 0x40;
constexpr u32 ButtonLeft = 0x80;
constexpr u32 ButtonTriangle = 0x1000;
constexpr u32 ButtonOptions = 0x8;
constexpr u32 ButtonL1 = 0x400;
constexpr u32 ButtonR1 = 0x800;
// The numbers of the bits of the buttons that confirm and go back.
constexpr u64 ConfirmButton = 0x19e83b8;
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
    return Core::Recompiled::Call(reinterpret_cast<Function>(Data(function)), arguments...);
}

s64 Milliseconds() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch())
        .count();
}

// The menu's last update, or 0 once it closes. Without one for so long it is gone.
std::atomic<s64> g_updated{0};
constexpr s64 Gone = 1000;
// The last frame with the mouse of the title screen or of its Gallery. The save list, which opens
// over it, has a cursor of its own.
std::atomic<s64> g_title{0};
constexpr s64 TitleGone = 250;

// The main thread's: the mouse in the window's pixels and what it has done since the last update.
std::atomic<float> g_x{0.0f};
std::atomic<float> g_y{0.0f};
std::atomic<bool> g_shown{false};
// Where the PS Vita menus have the cursor without the mouse.
std::atomic<std::optional<std::array<float, 2>>> g_point{};
std::atomic<bool> g_moved{false};
std::atomic<bool> g_held{false};
std::atomic<bool> g_pressed{false};
std::atomic<bool> g_back{false};
std::atomic<float> g_wheel{0.0f};
// The player used a pad last.
bool g_pad = false;
// When the window got the focus, in SDL's nanoseconds.
u64 g_focused = 0;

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
    // The title opens by itself, maybe while the player is in another program.
    if (SDL_GetKeyboardFocus() == window) {
        SDL_WarpMouseInWindow(window, x, y);
    }
    g_x = x * Density(window);
    g_y = y * Density(window);
    // Nor may a player with a pad have used it yet.
    g_shown = !g_pad && (!TitleOpen() || PromptPacks::HasMenuKeys());
}

void SDLCALL Hold(void*) {
    Forget();
    g_shown = false;
    // On no button, for a click before Free.
    g_x = g_y = 0.0f;
    SDL_ShowCursor();
    Window::FreeCursor(false);
}

// Holds the buttons of the pad down for what follows, until it is given back.
class Pad {
public:
    void Press(u32 buttons, u32 held = 0) {
        if (pad == nullptr) {
            const u32 player = Load<u32>(Data(ActivePlayer));
            const u32 user = Load<u32>(Data(PlayerUsers) + player * PlayerBytes);
            pad = Call<Buttons*>(PadState, user);
            kept = *pad;
            std::memcpy(&stick, StickOf(), sizeof(stick));
        }
        pad->held |= buttons | held;
        pad->pressed |= buttons;
    }

    void Drop(u32 buttons) {
        Press(0);
        pad->pressed &= ~buttons;
    }

    u32 Pressed() {
        Press(0);
        return pad->pressed;
    }

    void Tilt(const Stick& to) {
        Press(0);
        std::memcpy(StickOf(), &to, sizeof(to));
    }

    void GiveBack() {
        if (pad != nullptr) {
            *pad = kept;
            std::memcpy(StickOf(), &stick, sizeof(stick));
            pad = nullptr;
        }
    }

private:
    u8* StickOf() const {
        return reinterpret_cast<u8*>(pad) + PadStick;
    }

    Buttons* pad = nullptr;
    Buttons kept{};
    Stick stick{};
};

Pad g_menu_pad;

u32 Bit(u64 number) {
    return 1u << (Load<u32>(Data(number)) & 31);
}

// The top of the menu: the middle one of its icons stands apart, L1 and R1 lie at their ends.
constexpr float TabsTop = 18.0f;
constexpr float TabsBottom = 66.0f;
constexpr float TabsLeft = 350.0f;
constexpr float TabWidth = 60.0f;
constexpr float TabGap = 20.0f;
constexpr float ArrowWidth = 48.0f;

// The tab a click goes to, which the menu reaches one after the other.
std::optional<s32> g_tab;
s64 g_tab_until = 0;
// How long the menu may take to go there, as it refuses some tabs in some places.
constexpr s64 TabPatience = 3000;

// The buttons that lead to the tab under the mouse, or to the one it was on when it was pressed.
u32 TabButtons(u64 menu) {
    const s32 tab = Load<s32>(menu + MenuTab);
    if (tab < 0 || tab >= IconTabs) {
        g_tab.reset();
        return 0;
    }
    const s32 shown = (tab + IconTabs - FirstIcon) % IconTabs;
    if (g_now.pressed && g_now.y >= TabsTop && g_now.y < TabsBottom) {
        const float right = TabsLeft + IconTabs * TabWidth + TabGap;
        if (g_now.x >= TabsLeft - ArrowWidth && g_now.x < TabsLeft) {
            g_tab = (tab + IconTabs - 1) % IconTabs;
        } else if (g_now.x >= right && g_now.x < right + ArrowWidth) {
            g_tab = (tab + 1) % IconTabs;
        }
        for (s32 i = 0; i < IconTabs; i++) {
            const float left =
                TabsLeft + static_cast<float>(i) * TabWidth + (i > shown ? TabGap : 0);
            if (g_now.x >= left && g_now.x < left + TabWidth) {
                g_tab = (i + FirstIcon) % IconTabs;
            }
        }
        g_tab_until = Milliseconds() + TabPatience;
    }
    if (!g_tab || *g_tab == tab || Milliseconds() > g_tab_until) {
        g_tab.reset();
        return 0;
    }
    if (Load<s32>(menu + MenuNextTab) != -1) {
        return 0;
    }
    return (*g_tab - tab + IconTabs) % IconTabs == IconTabs - 1 ? ButtonL1 : ButtonR1;
}

// A caption at the bottom of a page as the game draws it, and its prompts: what each presses and
// where it ends, measured from the caption's left end.
struct Prompt {
    u32 button;
    const u8* until;
    // The game writes them some frames after it is asked, so they stay where they are.
    std::array<float, 2> size{-1.0f, -1.0f};
};
struct Caption {
    std::vector<Prompt> prompts;
    u8 alignment = 0;
    float x = 0.0f;
    float scale = 1.0f;
    s64 drawn = 0;
};
// By their records, which stay. Behind the mutex: the menu draws outside its update.
std::map<const u8*, Caption> g_captions;
std::mutex g_captions_mutex;

constexpr float CaptionTop = 486.0f;
constexpr float CaptionBottom = 526.0f;
constexpr std::string_view MeasureKey = "grrmouse:";
// Space in the Settings tab's caption, which presses no button of the pad.
constexpr u32 SwitchRow = 1u << 31;

// A caption's icons and labels take turns, each a run of its own.
Caption ReadCaption(const u8* record) {
    const Texts::Record text = Texts::Decode(record);
    Caption caption{.alignment = text.layout[0]};
    // Where 2 sets a row to its default, as the pad's confirming button does, Space switches it,
    // which no button of the pad does.
    const bool switches = std::ranges::any_of(text.runs, [&](const Texts::Run& run) {
        return Texts::Part(text.text, run.first - 1u, run.last - run.first + 1u) == "2";
    });
    for (size_t i = 0; i + 1 < text.runs.size(); i += 2) {
        const auto [first, last, look] = text.runs[i];
        std::string_view icon = Texts::Part(text.text, first - 1u, last - first + 1u);
        icon.remove_prefix(std::min(icon.find_first_not_of(' '), icon.size()));
        Texts::Record until = text;
        until.runs.resize(i + 2);
        until.text = std::string(Texts::Part(text.text, 0, until.runs.back().last));
        until.text.resize(until.text.find_last_not_of(' ') + 1);
        until.runs.back().last = static_cast<u16>(Texts::Characters(until.text));
        const u32 button = icon.empty()                      ? 0
                           : switches && icon.front() == '5' ? SwitchRow
                                                             : ButtonOf(icon.front());
        caption.prompts.push_back({button, Texts::Keep(until)});
    }
    return caption;
}

// Keeps where a caption is, and has the game measure its prompts.
void SeeCaption(const char* key, const std::array<u8, StyleBytes>& style, float x,
                float scale = 1.0f) {
    const auto* const record = Call<const u8*>(FindRecord, Load<u64>(Data(TextTable)), key);
    if (record == nullptr) {
        return;
    }
    std::scoped_lock lock{g_captions_mutex};
    auto it = g_captions.find(record);
    if (it == g_captions.end()) {
        it = g_captions.emplace(record, ReadCaption(record)).first;
    }
    Caption& caption = it->second;
    caption.x = x;
    caption.scale = scale;
    caption.drawn = Milliseconds();
    for (Prompt& prompt : caption.prompts) {
        if (prompt.size[0] < 0.0f || prompt.size[1] < 0.0f) {
            // Where the game's own labels are measured, off the screen.
            constexpr float Outside = -2000.0f;
            const std::string measured =
                std::string(MeasureKey) + std::to_string(reinterpret_cast<u64>(prompt.until));
            Call<void>(DrawLabel.address, Outside, Outside, &prompt.size[0], &prompt.size[1],
                       static_cast<const void*>(style.data()), measured.c_str());
        }
    }
}

void PS4_SYSV_ABI OnLabel(u32, const Hooks::Registers* registers, u64) {
    if (registers->rdi != 0 || !MenuOpen()) {
        return;
    }
    const auto* const key = reinterpret_cast<const char*>(registers->rcx);
    const std::string_view name = key;
    if ((!name.starts_with("map_screen_") && !name.starts_with("tutorial_screen_")) ||
        !name.contains("controls_")) {
        return;
    }
    SeeCaption(key, Load<std::array<u8, StyleBytes>>(registers->rdx),
               std::bit_cast<float>(static_cast<u32>(registers->xmm0)));
}

const u8* FindMeasured(std::string_view key, u32) {
    if (!key.starts_with(MeasureKey)) {
        return nullptr;
    }
    return reinterpret_cast<const u8*>(
        std::strtoull(std::string(key.substr(MeasureKey.size())).c_str(), nullptr, 10));
}

// The button of the caption's prompt under the mouse, or 0.
u32 CaptionButton() {
    if (g_now.y < CaptionTop || g_now.y >= CaptionBottom) {
        return 0;
    }
    std::scoped_lock lock{g_captions_mutex};
    for (const auto& [record, caption] : g_captions) {
        constexpr s64 Fresh = 250;
        if (Milliseconds() - caption.drawn > Fresh || caption.prompts.empty() ||
            std::ranges::any_of(caption.prompts,
                                [](const Prompt& prompt) { return prompt.size[0] < 0.0f; })) {
            continue;
        }
        const float at = (g_now.x - caption.x) / caption.scale +
                         caption.prompts.back().size[0] * static_cast<float>(caption.alignment) / 2;
        if (at < 0.0f) {
            continue;
        }
        for (const Prompt& prompt : caption.prompts) {
            if (at < prompt.size[0]) {
                return prompt.button;
            }
        }
    }
    return 0;
}

// The button of the prompt the mouse holds.
u32 g_prompt = 0;

template <typename T>
void Store(u64 address, T value) {
    std::memcpy(reinterpret_cast<void*>(address), &value, sizeof(value));
}

// A list of the menu's, whose rows lie one below the other from the top on.
// Where the button holds the text of the details, or nothing.
std::optional<float> g_text_held;

// Over the text of a mission, a power or a place on the map the wheel and dragging move that alone.
// The game keeps it within its ends.
void ScrollDetails(u64 details) {
    constexpr float Notch = 40.0f;
    const bool over = Load<s32>(details) == DetailsOpen && g_now.x >= 40.0f && g_now.x < 478.0f &&
                      g_now.y >= 180.0f && g_now.y < 391.0f;
    float way = over ? -Notch * std::exchange(g_now.wheel, 0.0f) : 0.0f;
    if (!g_now.held) {
        g_text_held.reset();
    } else if (g_now.pressed && over) {
        g_text_held = g_now.y;
    }
    if (g_text_held) {
        way += *std::exchange(g_text_held, g_now.y) - g_now.y;
    }
    if (way != 0.0f && Load<float>(details + DetailsEnd) > 0.0f) {
        Store(details + DetailsScroll, Load<float>(details + DetailsScroll) + way);
    }
}

struct List {
    u64 selected;
    u64 first;
    s32 count;
    s32 shown;
    float top;
    float height;
    // Clearing them shows what has changed: the selection and the rows.
    u64 selection;
    u64 rows;
};

// The notches the wheel has gone and no list or map has taken.
float g_notches = 0.0f;

s32 TakeNotches() {
    g_notches += g_now.wheel;
    const s32 whole = static_cast<s32>(g_notches);
    g_notches -= static_cast<float>(whole);
    return whole;
}

// The wheel moves the list, and the row under the mouse is the selected one. A click confirms it.
u32 ListButtons(const List& list) {
    // Between the marks of what is new and the scroll bar.
    constexpr float Left = 495.0f;
    constexpr float Right = 895.0f;
    if (list.count <= 0) {
        return 0;
    }
    const s32 notches = TakeNotches();
    const s32 before = Load<s32>(list.first);
    const s32 first = std::clamp(before - notches, 0, std::max(list.count - list.shown, 0));
    const s32 selected = Load<s32>(list.selected);
    s32 row = selected;
    bool on_row = false;
    if (!g_text_held && g_now.x >= Left && g_now.x < Right && g_now.y >= list.top) {
        const s32 under = first + static_cast<s32>((g_now.y - list.top) / list.height);
        on_row = under < std::min(first + list.shown, list.count);
        if (on_row && (g_now.moved || g_now.pressed || first != before)) {
            row = under;
        }
    }
    if (first != before) {
        row = std::clamp(row, first, first + list.shown - 1);
        Store(list.first, first);
        Store(list.rows, u8{0});
        Store(list.selection, u8{0});
    }
    if (row != selected) {
        Store(list.selected, row);
        Store(list.selection, u8{0});
        Call<void>(PlaySound, static_cast<const char*>("sys_select"));
    }
    return on_row && g_now.pressed ? Bit(ConfirmButton) : 0;
}

// The pictures of the categories beside the current one's lead to them.
u32 CategoryButtons() {
    constexpr float Top = 70.0f;
    constexpr float Bottom = 150.0f;
    if (!g_now.pressed || g_now.y < Top || g_now.y >= Bottom) {
        return 0;
    }
    return g_now.x >= 410.0f && g_now.x < 570.0f   ? ButtonLeft
           : g_now.x >= 760.0f && g_now.x < 915.0f ? ButtonRight
                                                   : 0;
}

using Matrix = std::array<float, 16>;

// The scenes of the map's last draw. The menu draws outside its update.
std::mutex g_map_mutex;
std::map<u64, Matrix> g_map_drawn;
std::map<u64, Matrix> g_map_drawing;
std::atomic<bool> g_map_draws{false};

void PS4_SYSV_ABI BeforeMapDraw(u32, const Hooks::Registers*, u64) {
    std::scoped_lock lock{g_map_mutex};
    g_map_drawing.clear();
    g_map_draws = true;
}

void PS4_SYSV_ABI OnScene(u32, const Hooks::Registers* registers, u64) {
    if (!g_map_draws) {
        return;
    }
    std::scoped_lock lock{g_map_mutex};
    g_map_drawing[registers->rdi] = Load<Matrix>(registers->rdx + SceneMatrix);
}

void PS4_SYSV_ABI AfterMapDraw(u32, const Hooks::Arguments*, u64) {
    std::scoped_lock lock{g_map_mutex};
    g_map_draws = false;
    g_map_drawn.swap(g_map_drawing);
}

std::optional<Matrix> DrawnBy(u64 scene) {
    std::scoped_lock lock{g_map_mutex};
    const auto it = g_map_drawn.find(scene);
    return it == g_map_drawn.end() ? std::nullopt : std::optional{it->second};
}

std::array<float, 2> OnScreen(const Matrix& m, float x, float y, float z) {
    const auto at = [&](size_t i) { return x * m[i] + y * m[4 + i] + z * m[8 + i] + m[12 + i]; };
    return {480.0f * (1.0f + at(0) / at(3)), 270.0f * (1.0f - at(1) / at(3))};
}

// The city's district at a point of the screen, or 0.
s32 DistrictAt(const Matrix& map, std::array<float, 2> point) {
    struct District {
        s32 id;
        float left, right, top, bottom;
    };
    // The bounds of the game's models of them, in the order that settles where two overlap.
    constexpr std::array<District, 4> Districts{{{1, 0.98f, 6.04f, -2.55f, 1.38f},
                                                 {3, -4.66f, -1.0f, -2.63f, 0.34f},
                                                 {2, -1.96f, 3.83f, -4.19f, -1.17f},
                                                 {4, -3.1f, 4.36f, 0.19f, 5.46f}}};
    const auto o = OnScreen(map, 0.0f, 0.0f, 0.0f);
    const auto i = OnScreen(map, 1.0f, 0.0f, 0.0f);
    const auto k = OnScreen(map, 0.0f, 0.0f, 1.0f);
    const float ix = i[0] - o[0], iy = i[1] - o[1], kx = k[0] - o[0], ky = k[1] - o[1];
    const float px = point[0] - o[0], py = point[1] - o[1];
    const float area = ix * ky - iy * kx;
    if (area == 0.0f) {
        return 0;
    }
    const float x = (px * ky - py * kx) / area;
    const float z = (ix * py - iy * px) / area;
    for (const District& d : Districts) {
        if (x >= d.left && x <= d.right && z >= d.top && z <= d.bottom) {
            return d.id;
        }
    }
    return 0;
}

// What the page does once the stick has found an icon (FUN_00630d00).
void SelectIcon(u64 page, u64 part, u64 icon) {
    Call<void>(PlaySound, static_cast<const char*>("sys_select"));
    Call<void>(ShowCallout, page, Load<s32>(icon));
    Store(part + PartSelected, icon);
    Store(page + MapSince, s32{0});
    const u64 scene = Load<u64>(Load<u64>(page + MapCallout) + 8);
    Core::Recompiled::Call(reinterpret_cast<void PS4_SYSV_ABI (*)(u64, const char*)>(
                               Load<u64>(Load<u64>(scene) + PlayAnimation)),
                           scene, "callout");
    const u64 details = Load<u64>(page + MapDetails);
    if (Load<s32>(details) != DetailsClosed) {
        Call<void>(ShowDetails, details, Load<s32>(icon), Load<s32>(icon + IconStatus),
                   Load<u64>(icon + IconMission));
        Store(Data(MapCaption), Call<u64>(MapCaptionOf, page, Load<s32>(page + MapPart), s32{1}));
    }
}

// The part of the map that shows.
u64 ShownPart(u64 page) {
    return *Call<u64*>(FindPart, page + MapParts, page + MapPart);
}

bool MapTakesInput(u64 page) {
    return Load<s32>(page + MapState) == StateActive &&
           Load<s32>(ShownPart(page) + PartState) == PartShown;
}

// A click on the map: the buttons that go with it.
u32 ClickMap(u64 page, std::array<float, 2> point) {
    if (!MapTakesInput(page)) {
        return 0;
    }
    const u64 part = ShownPart(page);
    if (Load<s32>(page + MapPart) == 0) {
        const auto map = DrawnBy(Load<u64>(part + PartScene));
        const s32 chosen = map ? DistrictAt(*map, point) : 0;
        if (chosen == 0) {
            return 0;
        }
        for (s32 id = 1; id <= 4; ++id) {
            const u64 district = *Call<u64*>(FindDistrict, part + PartDistricts, &id);
            Store(district + DistrictSelected, s32{id == chosen});
        }
        return Bit(ConfirmButton);
    }
    const s32 details = Load<s32>(Load<u64>(page + MapDetails));
    if (details != DetailsClosed && details != DetailsOpen) {
        return 0;
    }
    // The panel of the details covers the map's left part. A click on it goes with them.
    if (details == DetailsOpen && point[0] < 490.0f && point[1] < 391.0f) {
        return Bit(ConfirmButton);
    }
    // An icon's picture is 0.32 wide, its middle 0.18 above the place: 100 pixels to 1.
    constexpr float Middle = 0.18f;
    float nearest = 20.0f;
    u64 icon = 0;
    for (u64 i = Load<u64>(part + PartIcons); i != Load<u64>(part + PartIconsEnd); i += 8) {
        const u64 other = Load<u64>(i);
        const s32 type = Load<s32>(other);
        if (type == IconPlayer ||
            (Load<s32>(page + MapMode) == MapToWarp && type != Load<s32>(Data(Manhole)) &&
             type != Load<s32>(Data(KatHouse)))) {
            continue;
        }
        if (const auto drawn = DrawnBy(Load<u64>(other + IconScene))) {
            const auto [x, y] = OnScreen(*drawn, 0.0f, Middle, 0.0f);
            const float distance = std::hypot(point[0] - x, point[1] - y);
            if (distance < nearest) {
                nearest = distance;
                icon = other;
            }
        }
    }
    if (icon == 0) {
        return details == DetailsOpen ? Bit(CancelButton) : 0;
    }
    if (icon == Load<u64>(part + PartSelected)) {
        return Bit(ConfirmButton);
    }
    if (Call<s32>(MapRestriction) == NoSelecting) {
        return 0;
    }
    SelectIcon(page, part, icon);
    return details == DetailsClosed ? Bit(ConfirmButton) : 0;
}

// Where the button went down on the map, until it comes up, and whether it has been dragged since.
std::optional<std::array<float, 2>> g_map_from;
bool g_map_dragged = false;

// The steps of the map's zoom that two fingers have gone.
s32 TakePinchSteps() {
    // As much farther apart, or closer together, for each step.
    constexpr float Step = 1.25f;
    static float pinched = 0.0f;
    pinched = g_now.pinch.second ? pinched + g_now.pinch.growth / std::log(Step) : 0.0f;
    const s32 steps = static_cast<s32>(pinched);
    pinched -= static_cast<float>(steps);
    return steps;
}

// The wheel and two fingers zoom, dragging is the stick, which goes from place to place, and a
// click selects the place under it and shows its details, where one more click confirms.
u32 MapButtons(u64 page) {
    ScrollDetails(Load<u64>(page + MapDetails));
    const s32 notches = TakeNotches() + TakePinchSteps();
    s32 zoom = Load<s32>(page + MapZoom);
    const s32 restriction = Call<s32>(MapRestriction);
    // The button goes from the city to a district, nearer, and back to the city. The wheel goes out
    // from the district too, as from near.
    if (notches < 0 && zoom == MapDistrict && Load<s32>(page + MapPart) != MapUnderground &&
        MapTakesInput(page) && Load<s32>(Load<u64>(page + MapDetails)) == DetailsClosed &&
        restriction != NoZooming && restriction != NoSelecting) {
        zoom = MapNearest;
        Store(page + MapZoom, zoom);
    }
    u32 buttons = (notches > 0 && zoom < MapNearest) || (notches < 0 && zoom == MapNearest)
                      ? ButtonTriangle
                      : 0;
    if (g_now.pinch.second) {
        g_map_from.reset();
    } else if (g_now.pressed && g_now.x >= 45.0f && g_now.x < 611.0f && g_now.y >= 83.0f &&
               g_now.y < 490.0f) {
        g_map_from = {g_now.x, g_now.y};
        g_map_dragged = false;
    } else if (g_now.pressed && g_now.x >= 695.0f && g_now.x < 895.0f && g_now.y >= 383.0f &&
               g_now.y < 462.0f) {
        // The destination, the player's place and the nearest manhole, on the pad's directions.
        constexpr std::array<u32, 3> Places{ButtonUp, ButtonLeft, ButtonDown};
        buttons |= Places[std::min(static_cast<size_t>((g_now.y - 383.0f) / 26.5f), size_t{2})];
    }
    if (g_map_from) {
        constexpr float Reach = 24.0f;
        const float x = g_now.x - (*g_map_from)[0];
        const float y = g_now.y - (*g_map_from)[1];
        const float length = std::hypot(x, y);
        if (!g_now.held) {
            buttons |= g_map_dragged ? 0 : ClickMap(page, *g_map_from);
            g_map_from.reset();
        } else if (length >= Reach) {
            g_map_dragged = true;
            if (!g_text_held) {
                g_menu_pad.Tilt({x / length, -y / length});
            }
        }
    }
    return buttons;
}

// What the mouse does on the page of the tab that takes the pad.
u32 PageButtons(u64 menu) {
    const s32 tab = Load<s32>(menu + MenuTab);
    if (Call<u8>(TakesPad, menu, tab) == 0) {
        g_map_from.reset();
        return 0;
    }
    if (tab == TabMap || tab == TabMapAlone) {
        return MapButtons(Load<u64>(menu + MapPage));
    }
    g_map_from.reset();
    const auto list_of = [](u64 lists, u32 category, u64 row_bytes) {
        const u64 list = Data(lists) + category * ListBytes;
        return List{.selected = list,
                    .first = list + ListFirst,
                    .count = static_cast<s32>(
                        (Load<u64>(list + ListEnd) - Load<u64>(list + ListBegin)) / row_bytes)};
    };
    // The rows' places are those of the marks of the selected ones (p_textHL1 and on) in the
    // pages' scenes.
    if (tab == TabMissions) {
        ScrollDetails(Load<u64>(Load<u64>(menu + MissionsPage) + PageDetails));
        List list = list_of(Missions, Load<u32>(Load<u64>(menu + MissionsPage) + MissionsCategory),
                            MissionBytes);
        list.shown = 7;
        list.top = 307.0f;
        list.height = 23.8f;
        list.selection = Data(MissionsSelection);
        list.rows = Data(MissionsRows);
        return ListButtons(list) | CategoryButtons();
    }
    if (tab == TabSkills) {
        ScrollDetails(Load<u64>(Load<u64>(menu + SkillsPage) + PageDetails));
        List list =
            list_of(Skills, Load<u32>(Load<u64>(menu + SkillsPage) + SkillsCategory), SkillBytes);
        // All of them show.
        static s32 first = 0;
        list.first = reinterpret_cast<u64>(&first);
        list.shown = 4;
        list.top = 300.0f;
        list.height = 39.7f;
        list.selection = Data(SkillsSelection);
        list.rows = list.selection;
        const u32 buttons = ListButtons(list);
        // The game wants the button held until the skill is bought.
        g_prompt |= buttons;
        return buttons | CategoryButtons();
    }
    if (tab == TabTutorials) {
        const u16 shows = Load<u16>(Data(TutorialShows));
        if ((shows & 0xff) != 0 && shows >= 0x100) {
            return 0;
        }
        return ListButtons({.selected = Data(TutorialsSelected),
                            .first = Data(TutorialsFirst),
                            .count = Load<s32>(Data(TutorialsCount)),
                            .shown = 16,
                            .top = 92.0f,
                            .height = 23.8f,
                            .selection = Data(TutorialsSelection),
                            .rows = Data(TutorialsRows)});
    }
    return 0;
}

// When a question last waited for its answer. What is under it gets nothing of the mouse.
s64 g_asked = 0;
Pad g_question_pad;

bool Asking() {
    constexpr s64 Fresh = 150;
    return Milliseconds() - g_asked < Fresh;
}

void PS4_SYSV_ABI BeforeQuestion(u32 script, const Hooks::Registers* registers, u64) {
    const u64 view = registers->rdi;
    const bool vita = script != 0 && VitaMenus::Open();
    if (!MenuOpen() || (script != 0 && !vita && !TitleOpen()) ||
        Load<u8>(view + QuestionShows) == 0 || Load<s32>(view + QuestionAnswer) != 0) {
        return;
    }
    if (!Asking()) {
        g_pressed = g_back = false;
    }
    g_asked = Milliseconds();
    // The menu under it may stand still.
    g_updated.store(g_asked, std::memory_order_relaxed);
    u32 buttons = g_back.exchange(false) ? Bit(CancelButton) : 0;
    if (g_pressed.exchange(false)) {
        const auto [x, y] = Screen::FromWindow(g_x, g_y);
        if (vita) {
            // shortcut: the lower corners stand for the bubbles there, whose places are not known.
            if (y >= 270.0f && std::abs(x - 480.0f) >= 40.0f) {
                buttons = Bit(x < 480.0f ? CancelButton : ConfirmButton);
            }
        } else if (y >= 457.0f && y < 515.0f) {
            if (x >= 27.0f && x < 320.0f) {
                buttons = Bit(CancelButton);
            } else if (x >= 637.0f && x < 935.0f) {
                buttons = Bit(ConfirmButton);
            }
        }
    }
    if (buttons != 0) {
        g_question_pad.Press(buttons);
    }
}

void PS4_SYSV_ABI AfterQuestion(u32, const Hooks::Arguments*, u64) {
    g_question_pad.GiveBack();
}

void ReadMouse() {
    const auto [x, y] = Screen::FromWindow(g_x, g_y);
    g_now = {
        .x = x,
        .y = y,
        .moved = g_moved.exchange(false),
        .pressed = g_pressed.exchange(false),
        .held = g_held,
        .wheel = g_wheel.exchange(0.0f),
        .pinch = Touch::TakePinch(),
    };
}

Pad g_gallery_pad;
bool g_gallery_open = false;
// The steps the Gallery's row still takes, to the right where positive.
s32 g_gallery_steps = 0;
// Where the mouse was in the Gallery's last update, and when it last did something there.
std::array<float, 2> g_gallery_mouse{};
s64 g_gallery_used = 0;
// When a click there last did something.
s64 g_gallery_clicked = 0;

// Whether an arrow at the ends of the row is under the mouse, the left one at -1.
s32 GalleryArrow() {
    const float x = g_now.x - 480.0f;
    const bool on_arrow =
        std::abs(std::abs(x) - 408.0f) < 20.0f && std::abs(g_now.y - 270.0f) < 30.0f;
    return !on_arrow ? 0 : x < 0.0f ? -1 : 1;
}

// How far the item under the mouse is from the selected one, which is always the middle one.
std::optional<s32> GalleryItem(bool categories) {
    const float x = g_now.x - 480.0f;
    const float y = g_now.y;
    const float beside = std::abs(x);
    const s32 side = x < 0.0f ? -1 : 1;
    if (!categories) {
        constexpr float Apart = 240.0f;
        return y >= 130.0f && y < 440.0f && beside < 440.0f
                   ? std::optional{static_cast<s32>(std::lround(x / Apart))}
                   : std::nullopt;
    }
    // One in front of two in front of two.
    if (beside < 163.0f && y >= 180.0f && y < 450.0f) {
        return 0;
    }
    if (beside >= 138.0f && beside < 402.0f && y >= 156.0f && y < 385.0f) {
        return side;
    }
    if (beside >= 12.0f && beside < 208.0f && y >= 140.0f && y < 190.0f) {
        return 2 * side;
    }
    return std::nullopt;
}

// The wheel and two fingers zoom the Gallery's picture at the mouse, and dragging moves it. The
// game keeps it on the screen.
void MovePicture(u64 gallery, u64 list) {
    const float zoom = Load<float>(gallery + PictureZoom);
    // Until it is loaded.
    if (zoom <= 0.0f) {
        return;
    }
    const u64 item = Load<u64>(Load<u64>(list + ItemChildren) +
                               static_cast<u64>(Load<s32>(list + ItemSelected)) * sizeof(u64));
    constexpr float Notch = 1.1f;
    constexpr float MostZoom = 2.0f;
    const float growth = std::pow(Notch, g_now.wheel) * std::exp(g_now.pinch.growth);
    const float wanted = std::min(
        std::max(zoom * growth, Call<float>(FitZoom, Load<u64>(item + ItemPicture))), MostZoom);
    const std::array at{(g_now.x - 480.0f) / 480.0f, (270.0f - g_now.y) / 270.0f};
    const std::array was{(g_gallery_mouse[0] - 480.0f) / 480.0f,
                         (270.0f - g_gallery_mouse[1]) / 270.0f};
    auto place = Load<std::array<float, 2>>(gallery + PicturePlace);
    for (size_t i = 0; i < place.size(); i++) {
        if (g_now.held && !g_now.pressed) {
            place[i] += at[i] - was[i];
        }
        if (growth != 1.0f) {
            place[i] = at[i] - (at[i] - place[i]) * wanted / zoom;
        }
    }
    Store(gallery + PicturePlace, place);
    if (growth != 1.0f) {
        Store(gallery + PictureZoom, wanted);
    }
}

void PS4_SYSV_ABI BeforeGallery(u32, const Hooks::Registers* registers, u64) {
    const u64 gallery = registers->rdi;
    const s32 state = Load<s32>(gallery + GalleryState);
    g_gallery_open = state != GalleryClosed;
    if (!g_gallery_open) {
        return;
    }
    g_title.store(Milliseconds(), std::memory_order_relaxed);
    if (state != StateActive) {
        Forget();
        g_gallery_steps = 0;
        return;
    }
    const u64 path = Load<u64>(Data(GalleryPath));
    const u64 end = Load<u64>(Data(GalleryPathEnd));
    const bool categories = end - path == sizeof(u64);
    const s32 shows = Load<s32>(gallery + GalleryShows);
    const bool hidden = shows == ShowsPicture && Load<u8>(Data(PictureCaption)) == 0;
    const bool captioned = shows == ShowsItems ||
                           (shows == ShowsPicture && !hidden && Load<u16>(Data(PictureOpens)) == 0);
    if (captioned) {
        // The game draws them by way of a picture, by the button that goes back.
        constexpr u32 Circle = 13;
        const bool circle = Load<u32>(Data(CancelButton)) == Circle;
        const auto style = Load<std::array<u8, StyleBytes>>(Data(DefaultStyle));
        if (shows == ShowsItems) {
            SeeCaption(circle ? "gallery_screen_controls_circle" : "gallery_screen_controls_cross",
                       style, GalleryCaptionEnd);
        } else {
            SeeCaption(circle ? "gallery_screen_details_controls_circle"
                              : "gallery_screen_details_controls_cross",
                       style, GalleryCaptionEnd, PictureCaptionScale);
        }
    }
    const s64 now = Milliseconds();
    ReadMouse();
    bool back = TakeBack();
    // The second click of a double click is not for what the first one opens.
    constexpr s64 DoubleClick = 400;
    const bool again = now - g_gallery_clicked < DoubleClick;
    bool clicked = g_now.pressed && !again;
    back = back && !again;
    u32 buttons = 0;
    u32 held = 0;
    if (shows == ShowsItems) {
        const u64 scene =
            Load<u64>(gallery + (categories ? GalleryCategories
                                            : GalleryRows + (end - path) - 2 * sizeof(u64)));
        const bool rests = Load<s32>(gallery + GallerySince) > GalleryRests &&
                           !Core::Recompiled::Call(reinterpret_cast<bool PS4_SYSV_ABI (*)(u64)>(
                                                       Load<u64>(Load<u64>(scene) + IsPlaying)),
                                                   scene);
        const s32 arrow = g_now.pressed ? GalleryArrow() : 0;
        constexpr s32 MostSteps = 3;
        g_gallery_steps =
            std::clamp(g_gallery_steps - TakeNotches() + arrow, -MostSteps, MostSteps);
        // While the row moves the game takes nothing, and the items are on their way.
        clicked = clicked && rests && arrow == 0;
        back = back && rests;
        if (clicked) {
            buttons = CaptionButton();
            const std::optional<s32> item = buttons == 0 ? GalleryItem(categories) : std::nullopt;
            if (item) {
                g_gallery_steps = *item;
                buttons = *item == 0 ? Bit(ConfirmButton) : 0;
                g_gallery_clicked = now;
            }
        }
        if (rests && buttons == 0 && !back && g_gallery_steps != 0) {
            // A direction that is pressed, not only held, would start the game's wait anew.
            held = g_gallery_steps > 0 ? ButtonRight : ButtonLeft;
            g_gallery_steps -= g_gallery_steps > 0 ? 1 : -1;
        }
    } else if (shows == ShowsMovie) {
        // A click pauses it and goes on.
        buttons = clicked ? Bit(ConfirmButton) : 0;
    } else {
        MovePicture(gallery, Load<u64>(end - sizeof(u64)));
        if (clicked && captioned) {
            buttons = CaptionButton();
        } else if (clicked && hidden && g_now.y >= CaptionTop) {
            // Shows the caption again, which its own prompt hides.
            buttons = ButtonTriangle;
        }
    }
    if (back) {
        buttons = Bit(CancelButton);
    }
    if (buttons != 0) {
        g_gallery_clicked = now;
    }
    if (buttons != 0 || shows != ShowsItems) {
        g_gallery_steps = 0;
    }
    if ((buttons | held) != 0) {
        g_gallery_pad.Press(buttons, held);
    }
    // The cursor leaves a movie alone after a while.
    constexpr s64 Idle = 2000;
    if (shows != ShowsMovie || g_now.moved || g_now.pressed) {
        g_gallery_used = now;
    } else if (now - g_gallery_used > Idle) {
        g_shown = false;
    }
    g_gallery_mouse = {g_now.x, g_now.y};
}

void PS4_SYSV_ABI AfterGallery(u32, const Hooks::Arguments*, u64) {
    g_gallery_pad.GiveBack();
    g_now = {};
    if (g_gallery_open) {
        // The update waits for the file of a movie that it opens.
        g_title.store(Milliseconds(), std::memory_order_relaxed);
    }
}

void PS4_SYSV_ABI BeforeMenu(u32, const Hooks::Registers* registers, u64) {
    const u64 menu = registers->rdi;
    g_now = {};
    if (!MenuOpen() || Load<s32>(menu + MenuState) != StateActive || Asking()) {
        if (g_tab && Asking()) {
            g_tab_until = Milliseconds() + TabPatience;
        }
        g_prompt = 0;
        return;
    }
    ReadMouse();
    u32 buttons = g_back.exchange(false) ? Bit(CancelButton) : 0;
    buttons |= TabButtons(menu);
    if (g_now.pressed) {
        g_prompt = CaptionButton();
        if (g_prompt == SwitchRow) {
            PauseMenu::Ask(PauseMenu::Request::Switch);
            g_prompt = 0;
        }
        buttons |= g_prompt;
    } else if (!g_now.held) {
        g_prompt = 0;
    }
    buttons |= PageButtons(menu);
    buttons |= SettingsPage::Resumed();
    if ((buttons | g_prompt) != 0) {
        g_menu_pad.Press(buttons, g_prompt);
    }
    if (Load<s32>(menu + MenuTab) == SettingsTab && Load<s32>(menu + MenuNextTab) == -1) {
        const u32 leaves = ButtonOptions | ButtonL1 | ButtonR1 | Bit(CancelButton);
        const u32 leaving = g_menu_pad.Pressed() & leaves;
        if (leaving != 0 && SettingsPage::Notices(leaving)) {
            g_menu_pad.Drop(leaves);
        }
    }
}

void PS4_SYSV_ABI AfterMenu(u32, const Hooks::Arguments* arguments, u64) {
    g_menu_pad.GiveBack();
    g_now = {};
    const s32 state = Load<s32>(arguments->rdi + MenuState);
    const bool open = state == StateActive || state == StateOpening || state == StateOpened;
    g_updated.store(open ? Milliseconds() : 0, std::memory_order_relaxed);
}

using Corners = std::array<std::array<float, 2>, 7>;

// The arrow, from its tip down its left side and around, before Scale makes it rows of the screen:
// its ink and the white in it, drawn as unevenly as the menu's panels.
constexpr float Scale = 0.7f;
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
        points.push_back({{at[0] + corner[0] * Scale + (before[0] + after[0]) / reach,
                           at[1] + corner[1] * Scale + (before[1] + after[1]) / reach},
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

u32 ButtonOf(char icon) {
    constexpr std::array<std::pair<char, u32>, 16> Icons{{{'A', 0x100},
                                                          {'B', 0x200},
                                                          {'C', 0x2},
                                                          {'D', 0x4},
                                                          {'E', 0x300},
                                                          {'e', 0x2000},
                                                          {'f', 0x1000},
                                                          {'g', 0x8000},
                                                          {'h', 0x4000},
                                                          {'i', ButtonL1},
                                                          {'j', ButtonR1},
                                                          {'n', 0x8},
                                                          {'o', 0x10},
                                                          {'p', 0x40},
                                                          {'q', 0x80},
                                                          {'r', 0x20}}};
    // The keyboard's own keys of this menu stand in characters the game leaves empty.
    switch (icon) {
    case '0': // Escape
        return Bit(CancelButton);
    case '1':
        return 0x8000;
    case '2':
    case '5': // Space
        return Bit(ConfirmButton);
    case '3': // Backspace
        return ButtonTriangle;
    case '4': // Delete, which leaves for the desktop as R2 does
    case '8':
        return 0x200;
    case '7':
        return 0x100;
    case '9':
        return ButtonR1;
    default:
        break;
    }
    const auto it = std::ranges::find(Icons, icon, &std::pair<char, u32>::first);
    return it != Icons.end() ? it->second : 0;
}

const State& Now() {
    return g_now;
}

bool MenuOpen() {
    return Milliseconds() - g_updated.load(std::memory_order_relaxed) < Gone || VitaMenus::Open() ||
           TitleOpen();
}

std::optional<State> StepTitle() {
    g_title.store(Milliseconds(), std::memory_order_relaxed);
    if (Asking()) {
        return std::nullopt;
    }
    ReadMouse();
    return std::exchange(g_now, {});
}

bool TitleOpen() {
    return Milliseconds() - g_title.load(std::memory_order_relaxed) < TitleGone;
}

void Look(bool has_mouse) {
    if (has_mouse) {
        ReadMouse();
    } else {
        g_now = {};
    }
}

bool TakeBack() {
    return g_back.exchange(false);
}

void Point(std::optional<std::array<float, 2>> at) {
    g_point = at;
}

std::optional<std::array<float, 2>> Pointed() {
    return g_shown ? std::optional{Screen::FromWindow(g_x, g_y)} : g_point.load();
}

void Watch(const SDL_Event& event) {
    constexpr int Tilted = 16000;
    switch (event.type) {
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
        g_focused = event.window.timestamp;
        break;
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
        g_moved = !ImGui::Core::IsGamepadInputCaptured();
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
        !MenuOpen() || ImGui::Core::IsGamepadInputCaptured()) {
        return false;
    }
    g_shown = true;
    // The click that brings the window to the front is not for what lies under it.
    constexpr s64 FocusClick = 100'000'000;
    if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN &&
        static_cast<s64>(event.button.timestamp - g_focused) < FocusClick) {
        return true;
    }
    if (event.type == SDL_EVENT_MOUSE_WHEEL) {
        g_wheel += event.wheel.y;
    } else if (event.button.button == SDL_BUTTON_LEFT) {
        g_held = true;
        g_pressed = true;
    } else if (event.button.button == SDL_BUTTON_RIGHT) {
        g_back = true;
    } else {
        // The title and its Gallery go by the player's own bindings, which may be on these.
        return !TitleOpen();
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
    const std::optional<std::array<float, 2>> at = Pointed();
    if (freed && at) {
        // A pixel's height.
        const float rim = Screen::FromWindow(0.0f, 1.0f)[1] - Screen::FromWindow(0.0f, 0.0f)[1];
        Add(points, Ink, *at, 0.0f, rim);
        Add(points, Paper, *at, 1.0f, rim);
    }
    return points;
}

void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    g_base = module_base;
    Texts::Add(&FindMeasured);
    const auto ok = [](Hooks::Result result) {
        return result == Hooks::Result::Hooked || result == Hooks::Result::Chained;
    };
    if (!ok(Hooks::ObserveReturn(module_base, UpdateMenu, c, capacity, &AfterMenu, 0)) ||
        !ok(Hooks::ObserveEntry(module_base, UpdateMenu, c, capacity, &BeforeMenu, 0))) {
        LOG_ERROR(Input, "GRRport: the pause menu is not the expected code");
        return;
    }
    if (!ok(Hooks::ObserveEntry(module_base, DrawLabel, c, capacity, &OnLabel, 0)) ||
        !ok(Hooks::ObserveReturn(module_base, UpdateQuestion, c, capacity, &AfterQuestion, 0)) ||
        !ok(Hooks::ObserveEntry(module_base, UpdateQuestion, c, capacity, &BeforeQuestion, 0)) ||
        !ok(Hooks::ObserveReturn(module_base, UpdateScriptQuestion, c, capacity, &AfterQuestion,
                                 0)) ||
        !ok(Hooks::ObserveEntry(module_base, UpdateScriptQuestion, c, capacity, &BeforeQuestion,
                                1))) {
        LOG_ERROR(Input, "GRRport: the pause menu's texts are not the expected code");
    }
    if (!ok(Hooks::ObserveReturn(module_base, UpdateGallery, c, capacity, &AfterGallery, 0)) ||
        !ok(Hooks::ObserveEntry(module_base, UpdateGallery, c, capacity, &BeforeGallery, 0))) {
        LOG_ERROR(Input, "GRRport: the Gallery is not the expected code");
    }
    if (!ok(Hooks::ObserveReturn(module_base, DrawMap, c, capacity, &AfterMapDraw, 0)) ||
        !ok(Hooks::ObserveEntry(module_base, DrawMap, c, capacity, &BeforeMapDraw, 0)) ||
        !ok(Hooks::ObserveEntry(module_base, DrawScene, c, capacity, &OnScene, 0))) {
        LOG_ERROR(Input, "GRRport: the pause menu's map is not the expected code");
    }
}

} // namespace GrrPort::Grr::MenuMouse
