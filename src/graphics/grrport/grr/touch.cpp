// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <utility>
#include <vector>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_touch.h>

#include "common/logging/log.h"
#include "graphics/grrport/grr/menu_mouse.h"
#include "graphics/grrport/grr/screen.h"
#include "graphics/grrport/grr/touch.h"
#include "graphics/grrport/hooks.h"
#include "graphics/grrport/window.h"
#include "imgui/renderer/imgui_core.h"
#include "input/input_handler.h"
#include "input/input_mouse.h"

namespace GrrPort::Grr::Touch {

namespace {

// void FUN_0059ea70(): each frame, gives the open comics the pad. There the button that confirms
// goes to the next panel, and the one that cancels to the one before.
constexpr Hooks::Entry UpdateComics{0x59ea70, 6, Hooks::FramePrologue};
constexpr u64 ConfirmButton = 0x19e83b8;
constexpr u64 CancelButton = 0x19e83bc;
// bool FUN_005a0d00(const char* name): whether the comic of that name is open, or any for null.
constexpr u64 ComicOpen = 0x5a0d00;

// void FUN_01292bb0(mark): a frame of the mark on a boss that is open to the finishing attack. It
// waits for triangle, which it takes while the mark is in reach and near the screen's middle.
constexpr Hooks::Entry UpdateMark{0x1292bb0, 6, Hooks::FramePrologue};
constexpr u32 ButtonTriangle = 0x1000;
constexpr u64 MarkState = 0x32c;
constexpr s32 MarkWaits = 3;
constexpr u64 MarkTakes = 0x1a4;
// Where it is on the screen, in 100 pixels of 960 x 540 from the middle, up, and whether it shows.
constexpr u64 MarkPlace = 0xa0;
constexpr u64 MarkShows = 0x100;
// Where it is in the world, and from how far away it can be used.
constexpr u64 MarkPoint = 0x350;
constexpr u64 MarkRange = 0x360;
constexpr u64 Player = 0x22d5288;
constexpr u64 PlayerState = 0x240;
constexpr s32 PlayerPlays = 4;
constexpr u64 PlayerPoint = 0x3c0;

// void FUN_006f2350(controls, inputs) starts a dodge: R2 pressed with the left stick tilted, the
// way that it points in the inputs: x right, z down.
constexpr Hooks::Entry StartDodge{0x6f2350, 6, Hooks::FramePrologue};
constexpr u64 InputsPressed = 0x84;
constexpr u32 PressedDodge = 0x800;

// The pad the game reads, as menu_mouse.cpp's.
constexpr u64 ActivePlayer = 0x22a34e4;
constexpr u64 PlayerUsers = 0x22ef900;
constexpr u64 PlayerBytes = 0x260;
constexpr u64 PadState = 0x40f490;
constexpr u64 PadPressed = 0x4;

// Pixels of the game's screen of 960 x 540, and nanoseconds. A swipe goes that far in that time,
// and a slower finger moves the camera. A tap or a swipe waits that long for the game to take it.
constexpr float TapReach = 100.0f;
constexpr float SwipeWay = 80.0f;
constexpr u64 SwipeTime = 300'000'000;
constexpr u64 Patience = 250'000'000;
// The mouse's movement, in counts, for a finger that goes across the whole screen: half a turn.
constexpr float TurnAcross = 8000.0f;
// Fingers closer than this count as this far apart.
constexpr float LeastApart = 20.0f;

using Point = std::array<float, 2>;

struct Finger {
    SDL_TouchID screen;
    SDL_FingerID id;
    // On the game's screen, now and where it came down.
    Point at;
    Point from;
    u64 since;
    // SDL makes the mouse's events of this one.
    bool leads;
    // It came down in play, not on a menu.
    bool plays;
    bool swiped = false;
};

struct Tap {
    Point at;
    u64 time;
};

struct Swipe {
    // Of length 1, right and down.
    Point way;
    u64 time;
};

std::mutex g_mutex;
std::vector<Finger> g_fingers;
float g_growth = 0.0f;
std::optional<Tap> g_tap;
// One swipe, for a comic and for a dodge.
std::optional<Swipe> g_turn;
std::optional<Swipe> g_dodge;

VAddr g_base = 0;

using StartDodgeFunction = void PS4_SYSV_ABI (*)(u64 controls, u64 inputs);
StartDodgeFunction g_start_dodge = nullptr;

// The button that a hooked function sees pressed, where it was not, until it returns.
enum Reader : u32 { Comics, Mark, ReaderCount };
struct Press {
    u8* pressed = nullptr;
    u32 added = 0;
};
std::array<Press, ReaderCount> g_presses;

template <typename T>
T Load(u64 address) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
    return value;
}

template <typename T>
void Store(u64 address, T value) {
    std::memcpy(reinterpret_cast<void*>(address), &value, sizeof(value));
}

u64 Data(u64 address) {
    return g_base + address - Hooks::CodeBase;
}

void Show(u32 reader, u32 button) {
    using PadOf = u8* PS4_SYSV_ABI (*)(u32 user);
    const u64 player = Data(PlayerUsers) + Load<u32>(Data(ActivePlayer)) * PlayerBytes;
    u8* const pressed = reinterpret_cast<PadOf>(Data(PadState))(Load<u32>(player)) + PadPressed;
    const u32 before = Load<u32>(reinterpret_cast<u64>(pressed));
    g_presses[reader] = {pressed, button & ~before};
    Store(reinterpret_cast<u64>(pressed), before | button);
}

void PS4_SYSV_ABI GiveBack(u32 reader, const Hooks::Arguments*, u64) {
    if (const auto [pressed, added] = std::exchange(g_presses[reader], {}); pressed != nullptr) {
        const u64 word = reinterpret_cast<u64>(pressed);
        Store(word, Load<u32>(word) & ~added);
    }
}

// The way of a swipe that is not too old.
std::optional<Point> TakeSwipe(std::optional<Swipe>& waiting) {
    std::scoped_lock lock{g_mutex};
    const std::optional<Swipe> swipe = std::exchange(waiting, std::nullopt);
    if (!swipe || SDL_GetTicksNS() >= swipe->time + Patience) {
        return std::nullopt;
    }
    return swipe->way;
}

void PS4_SYSV_ABI BeforeComics(u32 reader, const Hooks::Registers*, u64) {
    using IsOpenFunction = bool PS4_SYSV_ABI (*)(const char* name);
    if (reinterpret_cast<IsOpenFunction>(Data(ComicOpen))(nullptr)) {
        // The swipe is the comic's: the play that may go on right after it does not dodge.
        TakeSwipe(g_dodge);
    }
    if (const auto way = TakeSwipe(g_turn); way && std::abs((*way)[0]) > std::abs((*way)[1])) {
        Show(reader, 1u << Load<u8>(Data((*way)[0] < 0.0f ? ConfirmButton : CancelButton)));
    }
}

// Shows the game R2 and the stick for this one look, and leaves both as they were.
void PS4_SYSV_ABI OnStartDodge(u64 controls, u64 inputs) {
    const auto way = TakeSwipe(g_dodge);
    // With the setting on, the swipe goes to the touch pad, where the game takes it.
    if (!way || Input::IsTouchpadSwipeEnabled()) {
        return g_start_dodge(controls, inputs);
    }
    using Direction = std::array<float, 3>;
    const auto stick = Load<Direction>(inputs);
    const u32 pressed = Load<u32>(inputs + InputsPressed);
    Store(inputs, Direction{(*way)[0], 0.0f, (*way)[1]});
    Store(inputs + InputsPressed, pressed | PressedDodge);
    g_start_dodge(controls, inputs);
    Store(inputs, stick);
    Store(inputs + InputsPressed, pressed);
}

// As the mark measures it.
bool InReach(u64 mark) {
    const u64 player = Load<u64>(Data(Player));
    float distance = 0.0f;
    if (player != 0 && Load<s32>(player + PlayerState) == PlayerPlays) {
        const auto from = Load<std::array<float, 3>>(player + PlayerPoint);
        const auto to = Load<std::array<float, 3>>(mark + MarkPoint);
        distance = std::hypot(to[0] - from[0], to[1] - from[1], to[2] - from[2]);
    }
    return distance < Load<float>(mark + MarkRange);
}

// A finger on the mark needs no aim: it may be anywhere on the screen.
void PS4_SYSV_ABI BeforeMark(u32 reader, const Hooks::Registers* registers, u64) {
    const u64 mark = registers->rdi;
    std::scoped_lock lock{g_mutex};
    if (!g_tap || SDL_GetTicksNS() >= g_tap->time + Patience) {
        return;
    }
    const auto place = Load<Point>(mark + MarkPlace);
    if (Load<s32>(mark + MarkState) != MarkWaits || Load<u8>(mark + MarkShows) == 0 ||
        std::hypot(g_tap->at[0] - 480.0f - 100.0f * place[0],
                   g_tap->at[1] - 270.0f + 100.0f * place[1]) >= TapReach ||
        !InReach(mark)) {
        return;
    }
    g_tap.reset();
    Store<u8>(mark + MarkTakes, 1);
    Show(reader, ButtonTriangle);
}

// The two fingers' distance, or 0 without two.
float Apart() {
    const auto first = std::ranges::find(g_fingers, true, &Finger::leads);
    const auto second = std::ranges::find(g_fingers, false, &Finger::leads);
    if (first == g_fingers.end() || second == g_fingers.end()) {
        return 0.0f;
    }
    return std::max(std::hypot(first->at[0] - second->at[0], first->at[1] - second->at[1]),
                    LeastApart);
}

// Whether the camera goes with the fingers: with one alone that is no swipe.
bool MovesCamera(u64 time) {
    return g_fingers.size() == 1 && g_fingers[0].plays && !g_fingers[0].swiped &&
           time >= g_fingers[0].since + SwipeTime;
}

void Follow(const SDL_TouchFingerEvent& event, bool plays) {
    const auto finger = std::ranges::find_if(g_fingers, [&](const Finger& known) {
        return known.screen == event.touchID && known.id == event.fingerID;
    });
    if (event.type == SDL_EVENT_FINGER_UP || event.type == SDL_EVENT_FINGER_CANCELED) {
        if (finger != g_fingers.end()) {
            // A tap has not dodged, turned the camera or held the slide.
            if (event.type == SDL_EVENT_FINGER_UP && finger->plays && !finger->swiped &&
                g_fingers.size() == 1 && event.timestamp < finger->since + SwipeTime) {
                g_tap = {finger->from, event.timestamp};
            }
            g_fingers.erase(finger);
        }
        return;
    }
    const Window::Size window = Window::PixelSize();
    const Point at = Screen::FromWindow(event.x * static_cast<float>(window.width),
                                        event.y * static_cast<float>(window.height));
    if (event.type == SDL_EVENT_FINGER_DOWN && finger == g_fingers.end()) {
        if (SDL_GetTouchDeviceType(event.touchID) != SDL_TOUCH_DEVICE_DIRECT) {
            return;
        }
        // SDL's mouse goes with the first one until it leaves, and then with the next to come.
        const bool leads = std::ranges::none_of(g_fingers, &Finger::leads);
        g_fingers.push_back({event.touchID, event.fingerID, at, at, event.timestamp, leads, plays});
        g_growth = 0.0f;
        return;
    }
    if (finger == g_fingers.end()) {
        return;
    }
    const float apart = Apart();
    finger->at = at;
    if (apart != 0.0f) {
        g_growth += std::log(Apart() / apart);
    }
    const float x = at[0] - finger->from[0];
    const float y = at[1] - finger->from[1];
    const float way = std::hypot(x, y);
    if (finger->plays && !finger->swiped && g_fingers.size() == 1 && way >= SwipeWay &&
        event.timestamp - finger->since < SwipeTime) {
        finger->swiped = true;
        g_turn = g_dodge = Swipe{{x / way, y / way}, event.timestamp};
    }
}

} // namespace

Pinch TakePinch() {
    std::scoped_lock lock{g_mutex};
    if (Apart() == 0.0f) {
        return {};
    }
    return {std::ranges::find(g_fingers, false, &Finger::leads)->at, std::exchange(g_growth, 0.0f)};
}

bool Take(const SDL_Event& event) {
    const bool plays = !MenuMouse::MenuOpen() && !ImGui::Core::IsGamepadInputCaptured();
    std::unique_lock lock{g_mutex};
    bool of_finger = false;
    switch (event.type) {
    case SDL_EVENT_FINGER_DOWN:
    case SDL_EVENT_FINGER_MOTION:
    case SDL_EVENT_FINGER_UP:
    case SDL_EVENT_FINGER_CANCELED:
        Follow(event.tfinger, plays);
        break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        g_fingers.clear();
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        of_finger = event.button.which == SDL_TOUCH_MOUSEID;
        break;
    case SDL_EVENT_MOUSE_MOTION:
        of_finger = event.motion.which == SDL_TOUCH_MOUSEID;
        break;
    default:
        break;
    }
    const bool slides = plays && std::ranges::count(g_fingers, true, &Finger::plays) >= 2;
    const bool turns = plays && MovesCamera(event.common.timestamp);
    const bool rests = plays && !g_fingers.empty() && !turns;
    lock.unlock();
    Input::HoldSlide(slides);
    // While the window holds the mouse, as it does in play, SDL sends no mouse motion of a finger
    // but counts it to the mouse's movement.
    Input::IgnoreMouseMovement(rests);
    if (turns && event.type == SDL_EVENT_FINGER_MOTION) {
        const Window::Size window = Window::PixelSize();
        const float shape = static_cast<float>(window.height) / static_cast<float>(window.width);
        Input::OnMouseMotion(event.tfinger.dx * TurnAcross, event.tfinger.dy * TurnAcross * shape);
    }
    return of_finger && plays && !Input::IsTouchpadSwipeEnabled();
}

void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    g_base = module_base;
    const auto hook = [&](const Hooks::Entry& entry, Hooks::EntryObserver before, Reader reader) {
        const auto ok = [](Hooks::Result result) {
            return result == Hooks::Result::Hooked || result == Hooks::Result::Chained;
        };
        if (!ok(Hooks::ObserveReturn(module_base, entry, c, capacity, &GiveBack, reader)) ||
            !ok(Hooks::ObserveEntry(module_base, entry, c, capacity, before, reader))) {
            LOG_ERROR(Input,
                      "GRRport: the code at {:#x} that takes a touch is not the expected one",
                      entry.address);
        }
    };
    hook(UpdateComics, &BeforeComics, Comics);
    hook(UpdateMark, &BeforeMark, Mark);
    const void* original = nullptr;
    if (Hooks::Replace(module_base, StartDodge, c, capacity,
                       reinterpret_cast<const void*>(&OnStartDodge),
                       &original) == Hooks::Result::Hooked) {
        g_start_dodge = reinterpret_cast<StartDodgeFunction>(const_cast<void*>(original));
    } else {
        LOG_ERROR(Input, "GRRport: the start of a dodge is not the expected code");
    }
}

} // namespace GrrPort::Grr::Touch
