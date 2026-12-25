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
#include "video_core/grrport/grr/menu_mouse.h"
#include "video_core/grrport/grr/texts.h"
#include "video_core/grrport/hooks.h"
#include "video_core/grrport/window.h"

namespace GrrPort::Grr::MenuMouse {

namespace {

using Clock = std::chrono::steady_clock;

// void FUN_006031e0(menu, closing): an update of the pause menu and, within it, of its tabs.
constexpr Hooks::Entry UpdateMenu{0x6031e0, 6, Hooks::FramePrologue};
// void FUN_012c7bb0(view): an update of a question, which reads the pad. The view shows while +0x19
// is set, and +0x1fc is not 0 once it is answered.
constexpr Hooks::Entry UpdateQuestion{0x12c7bb0, 6, Hooks::FramePrologue};
constexpr u64 QuestionShows = 0x19;
constexpr u64 QuestionAnswer = 0x1fc;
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
constexpr s32 IconTabs = 4;
constexpr s32 FirstIcon = 3;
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
        // The menu refuses some tabs in some places.
        constexpr s64 Patience = 3000;
        g_tab_until = Milliseconds() + Patience;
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
    s64 drawn = 0;
};
// By their records, which stay. Behind the mutex: the menu draws outside its update.
std::map<const u8*, Caption> g_captions;
std::mutex g_captions_mutex;

constexpr float CaptionTop = 486.0f;
constexpr float CaptionBottom = 526.0f;
constexpr std::string_view MeasureKey = "grrmouse:";

// The pad's buttons by their characters in the game's font of icons.
u32 ButtonOf(char icon) {
    constexpr std::array<std::pair<char, u32>, 15> Icons{{{'A', 0x100},
                                                          {'B', 0x200},
                                                          {'C', 0x2},
                                                          {'D', 0x4},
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
    const auto it = std::ranges::find(Icons, icon, &std::pair<char, u32>::first);
    return it != Icons.end() ? it->second : 0;
}

// A caption's icons and labels take turns, each a run of its own.
Caption ReadCaption(const u8* record) {
    const Texts::Record text = Texts::Decode(record);
    Caption caption{.alignment = text.layout[0]};
    for (size_t i = 0; i + 1 < text.runs.size(); i += 2) {
        const auto [first, last, look] = text.runs[i];
        std::string_view icon = Texts::Part(text.text, first - 1u, last - first + 1u);
        icon.remove_prefix(std::min(icon.find_first_not_of(' '), icon.size()));
        Texts::Record until = text;
        until.runs.resize(i + 2);
        until.text = std::string(Texts::Part(text.text, 0, until.runs.back().last));
        until.text.resize(until.text.find_last_not_of(' ') + 1);
        until.runs.back().last = static_cast<u16>(Texts::Characters(until.text));
        caption.prompts.push_back({icon.empty() ? 0 : ButtonOf(icon.front()), Texts::Keep(until)});
    }
    return caption;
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
    const auto* const record = Call<const u8*>(FindRecord, Load<u64>(Data(TextTable)), key);
    if (record == nullptr) {
        return;
    }
    std::array<u8, StyleBytes> style;
    std::memcpy(style.data(), reinterpret_cast<const void*>(registers->rdx), style.size());
    std::scoped_lock lock{g_captions_mutex};
    auto it = g_captions.find(record);
    if (it == g_captions.end()) {
        it = g_captions.emplace(record, ReadCaption(record)).first;
    }
    Caption& caption = it->second;
    caption.x = std::bit_cast<float>(static_cast<u32>(registers->xmm0));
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
        const float at = g_now.x - caption.x +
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

// When a question last waited for its answer. What is under it gets nothing of the mouse.
s64 g_asked = 0;
Pad g_question_pad;

bool Asking() {
    constexpr s64 Fresh = 150;
    return Milliseconds() - g_asked < Fresh;
}

void PS4_SYSV_ABI BeforeQuestion(u32, const Hooks::Registers* registers, u64) {
    const u64 view = registers->rdi;
    if (!MenuOpen() || Load<u8>(view + QuestionShows) == 0 ||
        Load<s32>(view + QuestionAnswer) != 0) {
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
        if (y >= 457.0f && y < 515.0f) {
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

void PS4_SYSV_ABI BeforeMenu(u32, const Hooks::Registers* registers, u64) {
    const u64 menu = registers->rdi;
    g_now = {};
    if (!MenuOpen() || Load<s32>(menu + MenuState) != StateActive || Asking()) {
        g_prompt = 0;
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
    u32 buttons = g_back.exchange(false) ? Bit(CancelButton) : 0;
    buttons |= TabButtons(menu);
    if (g_now.pressed) {
        g_prompt = CaptionButton();
        buttons |= g_prompt;
    } else if (!g_now.held) {
        g_prompt = 0;
    }
    if ((buttons | g_prompt) != 0) {
        g_menu_pad.Press(buttons, g_prompt);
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
        !ok(Hooks::ObserveEntry(module_base, UpdateQuestion, c, capacity, &BeforeQuestion, 0))) {
        LOG_ERROR(Input, "GRRport: the pause menu's texts are not the expected code");
    }
}

} // namespace GrrPort::Grr::MenuMouse
