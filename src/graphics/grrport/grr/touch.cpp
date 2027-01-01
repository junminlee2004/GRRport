// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>
#include <span>
#include <utility>
#include <vector>
#ifdef _WIN32
#include <Windows.h>
#endif
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_touch.h>

#include "common/logging/log.h"
#include "core/recompiled/recompiled.h"
#include "graphics/grrport/grr/buttons.h"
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

// void FUN_00756fb0(scene): a frame of a scene in which two characters talk in bubbles, a page at a
// time. Both the button that confirms and the one that cancels go to the next page, once the last
// one's has come to rest.
constexpr Hooks::Entry UpdateTalk{0x756fb0, 6, Hooks::FramePrologue};
// u64 FUN_00757900(scene): goes to the next page: does what the one made ready says, and makes the
// one after it ready. void FUN_00757dd0(scene, page) does that.
constexpr Hooks::Entry NextPage{0x757900, 6, Hooks::FramePrologue};
constexpr u64 MakePageReady = 0x757dd0;
// In the scene: its pages, the end of them and the one to make ready next, a page's commands and
// their end, what the page made ready has loaded, the window with the text, what the scene waits
// for, 0 for nothing, and whether its first page shows.
constexpr u64 TalkPages = 0x298;
constexpr u64 TalkPagesEnd = 0x2a0;
constexpr u64 TalkNext = 0x2c0;
constexpr u64 PageBytes = 0x20;
constexpr u64 PageCommands = 0x8;
constexpr u64 TalkReady = 0x2d0;
constexpr u64 TalkReadyEnd = 0x2d8;
constexpr u64 ReadyBytes = 0x30;
constexpr u64 ReadyObject = 0x10;
constexpr u64 TalkWindow = 0x318;
constexpr u64 TalkWaits = 0x320;
constexpr s32 WaitsForButton = 1;
constexpr u64 TalkStarted = 0x332;

// A command of a page. The parts: the one at the left, the one at the right, the backdrop and the
// window. Create names one of the kinds and then the part, and Play an animation, by the hash of
// its name. A text is said by the one at the left or the right, or by who spoke last.
enum class Does : u32 { Create, Play, ChangeText, Delete, Wait };
struct Command {
    Does does;
    u32 part;
    u32 value;
    std::array<char, 32> name;
};
static_assert(sizeof(Command) == 0x2c);
constexpr u32 Backdrop = 2;
constexpr u32 KindBackdrop = 1;
constexpr u32 KindWindow = 3;
constexpr u32 LastSpeaker = 5;
constexpr u32 FrameIn = 0x942311c9;
constexpr u32 FrameOut = 0x64762eca;
constexpr u32 ChangeFace = 0xc14e9df9;
constexpr u32 ScaleDown = 0xf7148201;
constexpr u32 BackdropIn = 0xae01fb20;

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
// Both triggers, which hold the gravity slide.
constexpr u32 ButtonsSlide = 0x300;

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
constexpr float TapWay = 24.0f;
constexpr u64 SwipeTime = 300'000'000;
constexpr u64 Patience = 250'000'000;
// How long a tap presses its button at least: a few frames.
constexpr u32 PressMilliseconds = 80;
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
    // It came down in play, not on a menu or on a button.
    bool plays;
    // Those of the pad it holds, by the button on the screen that it came down on, and those that a
    // tap presses, by the panel of one.
    u32 buttons;
    u32 taps;
    // Within what time it is a tap.
    u64 tap_time;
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
// The buttons that a tap presses for a moment, and until when.
struct Pressed {
    u32 buttons = 0;
    u64 until = 0;
};
Pressed g_pressed;
// When a comic or a talk was last open, whose pages turn by swipes from anywhere.
std::atomic<u64> g_pages_at{0};
// One swipe, for a comic and for a dodge.
std::optional<Swipe> g_turn;
std::optional<Swipe> g_dodge;

VAddr g_base = 0;

using StartDodgeFunction = void PS4_SYSV_ABI (*)(u64 controls, u64 inputs);
StartDodgeFunction g_start_dodge = nullptr;
using NextPageFunction = u64 PS4_SYSV_ABI (*)(u64 scene);
NextPageFunction g_next_page = nullptr;

// The button that a hooked function sees pressed, where it was not, until it returns.
enum Reader : u32 { Comics, Talk, Mark, ReaderCount };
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
    u8* const pressed =
        Core::Recompiled::Call(reinterpret_cast<PadOf>(Data(PadState)), Load<u32>(player)) +
        PadPressed;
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
std::optional<Point> TakeSwipe(std::optional<Swipe>& waiting, bool keep = false) {
    std::scoped_lock lock{g_mutex};
    const std::optional<Swipe> swipe = waiting;
    if (!keep) {
        waiting.reset();
    }
    if (!swipe || SDL_GetTicksNS() >= swipe->time + Patience) {
        return std::nullopt;
    }
    return swipe->way;
}

// Where a swipe turns to, as the page under the finger goes with it: 1 to the next one, -1 to the
// one before, or 0.
s32 TakeTurn(bool keep = false) {
    const auto way = TakeSwipe(g_turn, keep);
    return !way || std::abs((*way)[0]) <= std::abs((*way)[1]) ? 0 : (*way)[0] < 0.0f ? 1 : -1;
}

void PS4_SYSV_ABI BeforeComics(u32 reader, const Hooks::Registers*, u64) {
    using IsOpenFunction = bool PS4_SYSV_ABI (*)(const char* name);
    const bool open =
        Core::Recompiled::Call(reinterpret_cast<IsOpenFunction>(Data(ComicOpen)), nullptr);
    Buttons::InComic(open);
    if (!open) {
        return;
    }
    g_pages_at = SDL_GetTicksNS();
    // The swipe is the comic's: the play that may go on right after it does not dodge.
    TakeSwipe(g_dodge);
    if (const s32 turn = TakeTurn(); turn != 0) {
        Show(reader, 1u << Load<u8>(Data(turn > 0 ? ConfirmButton : CancelButton)));
    }
}

std::span<const Command> CommandsOf(u64 page) {
    return {Load<const Command*>(page + PageCommands),
            Load<const Command*>(page + PageCommands + sizeof(u64))};
}

// What a scene shows once a page is done: the commands that made its people and its backdrop, by
// their parts, null for what is not there, and that of its text, with who says it.
struct Stage {
    std::array<const Command*, 3> parts{};
    const Command* text = nullptr;
    u32 speaker = 0;
};

Stage StageAfter(u64 pages, s64 last) {
    Stage stage;
    std::array<const Command*, 3> made{};
    for (s64 i = 0; i <= last; i++) {
        for (const Command& command : CommandsOf(pages + static_cast<u64>(i) * PageBytes)) {
            const u32 part = command.part;
            if (command.does == Does::ChangeText ||
                (command.does == Does::Create && part == KindWindow)) {
                stage.text = &command;
                stage.speaker = command.value != LastSpeaker ? command.value : stage.speaker;
            } else if (command.does == Does::Create) {
                const u32 at = part == KindBackdrop ? Backdrop : command.value;
                if (at < made.size()) {
                    stage.parts[at] = made[at] = &command;
                }
            } else if (part < made.size() &&
                       (command.does == Does::Delete ||
                        (command.does == Does::Play && command.value == FrameOut))) {
                stage.parts[part] = nullptr;
            } else if (part < made.size() && command.does == Does::Play &&
                       command.value == FrameIn) {
                stage.parts[part] = made[part];
            }
        }
    }
    return stage;
}

// The page a scene shows, and the last one before it that waits for a button, -1 without.
struct Pages {
    u64 first;
    s64 shown;
    s64 before = -1;
};
Pages PagesOf(u64 scene) {
    const u64 first = Load<u64>(scene + TalkPages);
    const u64 next = Load<u64>(scene + TalkNext);
    // After the last page none is made ready. One without commands has nothing ready either.
    const bool ready = next != Load<u64>(scene + TalkPagesEnd) ||
                       Load<u64>(scene + TalkReady) != Load<u64>(scene + TalkReadyEnd);
    Pages pages{first, static_cast<s64>((next - first) / PageBytes) - (ready ? 2 : 1)};
    for (s64 i = pages.shown - 1; i >= 0 && pages.before < 0; i--) {
        const auto commands = CommandsOf(first + static_cast<u64>(i) * PageBytes);
        if (std::ranges::none_of(commands, [](const Command& command) {
                return command.does == Does::Wait && command.part != WaitsForButton;
            })) {
            pages.before = i;
        }
    }
    return pages;
}

bool WaitsForPage(u64 scene) {
    return Load<u8>(scene + TalkStarted) != 0 && Load<s32>(scene + TalkWaits) == WaitsForButton;
}

// Goes a page back, which the game does not: makes a page ready that undoes what has changed since
// the one before. The scene shows it as soon as it is ready.
bool GoBack(u64 scene) {
    const auto [first, shown, before] = PagesOf(scene);
    if (before < 0 || Load<u64>(scene + TalkWindow) == 0) {
        return false;
    }
    const Stage now = StageAfter(first, shown);
    const Stage then = StageAfter(first, before);
    if (then.text == nullptr) {
        return false;
    }
    std::vector<Command> commands;
    for (u32 part = 0; part < now.parts.size(); part++) {
        const Command* const from = now.parts[part];
        const Command* const to = then.parts[part];
        if (from == to || (from != nullptr && to != nullptr &&
                           std::strcmp(from->name.data(), to->name.data()) == 0)) {
            continue;
        }
        if (to != nullptr) {
            commands.push_back(*to);
            commands.push_back({Does::Play, part,
                                part == Backdrop  ? BackdropIn
                                : from != nullptr ? ChangeFace
                                                  : FrameIn});
            if (part < Backdrop && part != then.speaker && now.speaker == then.speaker) {
                // Who does not speak is smaller: the game sees to it when the speaker changes.
                commands.push_back({Does::Play, part, ScaleDown});
            }
        } else {
            commands.push_back(part == Backdrop ? Command{Does::Delete, part}
                                                : Command{Does::Play, part, FrameOut});
        }
    }
    commands.push_back({Does::ChangeText, KindWindow, then.speaker, then.text->name});

    // The next page's are not used. As the game frees one.
    for (u64 at = Load<u64>(scene + TalkReady); at != Load<u64>(scene + TalkReadyEnd);
         at += ReadyBytes) {
        const u64 object = Load<u64>(at + ReadyObject);
        if (Load<Does>(at) == Does::Create && object != 0) {
            Core::Recompiled::Call(reinterpret_cast<void PS4_SYSV_ABI (*)(u64)>(
                                       Load<u64>(Load<u64>(object) + sizeof(u64))),
                                   object);
        }
    }
    const std::array page{u64{0}, reinterpret_cast<u64>(commands.data()),
                          reinterpret_cast<u64>(commands.data() + commands.size()), u64{0}};
    Core::Recompiled::Call(
        reinterpret_cast<void PS4_SYSV_ABI (*)(u64, const u64*)>(Data(MakePageReady)), scene,
        page.data());
    Store(scene + TalkNext, first + static_cast<u64>(before + 1) * PageBytes);
    Store<s32>(scene + TalkWaits, 0);
    return true;
}

// The swipe waits until the page has come to rest.
void PS4_SYSV_ABI BeforeTalk(u32 reader, const Hooks::Registers* registers, u64) {
    g_pages_at = SDL_GetTicksNS();
    TakeSwipe(g_dodge);
    const s32 turn = TakeTurn(true);
    if (turn > 0 || (turn < 0 && PagesOf(registers->rdi).before >= 0)) {
        Show(reader, 1u << Load<u8>(Data(ConfirmButton)));
    }
}

u64 PS4_SYSV_ABI OnNextPage(u64 scene) {
    if (WaitsForPage(scene) && TakeTurn() < 0 && GoBack(scene)) {
        return 0;
    }
    return Core::Recompiled::Call(g_next_page, scene);
}

// Shows the game R2 and the stick for this one look, and leaves both as they were.
void PS4_SYSV_ABI OnStartDodge(u64 controls, u64 inputs) {
    const auto way = TakeSwipe(g_dodge);
    if (way) {
        // It turns no page of what may open right after it.
        TakeSwipe(g_turn);
    }
    // With the setting on, the swipe goes to the touch pad, where the game takes it.
    if (!way || Input::IsTouchpadSwipeEnabled()) {
        return Core::Recompiled::Call(g_start_dodge, controls, inputs);
    }
    using Direction = std::array<float, 3>;
    const auto stick = Load<Direction>(inputs);
    const u32 pressed = Load<u32>(inputs + InputsPressed);
    Store(inputs, Direction{(*way)[0], 0.0f, (*way)[1]});
    Store(inputs + InputsPressed, pressed | PressedDodge);
    Core::Recompiled::Call(g_start_dodge, controls, inputs);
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

// Whether a finger is one of play: that on the panel of a button is not until it is no tap.
bool Counts(const Finger& finger, u64 time) {
    return finger.plays && (finger.taps == 0 || time >= finger.since + SwipeTime);
}

bool PlaysAlone(const Finger& finger) {
    return finger.plays && std::ranges::count(g_fingers, true, &Finger::plays) == 1;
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

// The finger that the camera goes with: one alone that is no swipe. Null without.
const Finger* MovesCamera(u64 time) {
    const auto counts = [time](const Finger& finger) { return Counts(finger, time); };
    const auto finger = std::ranges::find_if(g_fingers, counts);
    return std::ranges::count_if(g_fingers, counts) == 1 && !finger->swiped &&
                   time >= finger->since + SwipeTime
               ? &*finger
               : nullptr;
}

void Press(u32 buttons) {
    if (buttons == 0) {
        return;
    }
    g_pressed = {buttons, SDL_GetTicksNS() + SDL_MS_TO_NS(PressMilliseconds)};
    // An event has Take look again, that of a finger which is not down.
    SDL_AddTimer(
        PressMilliseconds + 1,
        [](void*, SDL_TimerID, Uint32) -> Uint32 {
            SDL_Event event{};
            event.type = SDL_EVENT_FINGER_CANCELED;
            SDL_PushEvent(&event);
            return 0;
        },
        nullptr);
}

void Follow(const SDL_TouchFingerEvent& event, bool plays) {
    const auto finger = std::ranges::find_if(g_fingers, [&](const Finger& known) {
        return known.screen == event.touchID && known.id == event.fingerID;
    });
    if (event.type == SDL_EVENT_FINGER_UP || event.type == SDL_EVENT_FINGER_CANCELED) {
        if (finger != g_fingers.end()) {
            const bool up = event.type == SDL_EVENT_FINGER_UP;
            // A tap has not dodged, turned the camera or held the slide.
            const bool taps = up && finger->plays && !finger->swiped &&
                              event.timestamp - finger->since < finger->tap_time;
            const float moved =
                std::hypot(finger->at[0] - finger->from[0], finger->at[1] - finger->from[1]);
            if (up && event.timestamp < finger->since + SDL_MS_TO_NS(PressMilliseconds)) {
                Press(finger->buttons);
            }
            if (taps && finger->taps != 0 && moved < TapWay) {
                Press(finger->taps);
            } else if (taps && finger->taps == 0 && PlaysAlone(*finger)) {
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
        Buttons::Want();
        auto [button, panel] = plays ? Buttons::At(at) : Buttons::Touched{};
        const bool pages = SDL_GetTicksNS() < g_pages_at + Patience;
        if (pages && button != 0) {
            // The finger may turn the page: its button waits until it is lifted.
            panel = std::exchange(button, 0);
        }
        g_fingers.push_back({event.touchID, event.fingerID, at, at, event.timestamp, leads,
                             plays && button == 0, button, panel,
                             pages ? std::numeric_limits<u64>::max() : SwipeTime});
        if ((button | panel) != 0) {
            // The touch pad does not get the tap as well.
            Input::CancelTouchpadSwipe();
        }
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
    if (!finger->swiped && PlaysAlone(*finger) && way >= SwipeWay &&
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
    // Windows tells of a touch screen before SDL does, which waits for the first touch.
    static const bool has_screen = [] {
        int count = 0;
        SDL_free(SDL_GetTouchDevices(&count));
#ifdef _WIN32
        count += GetSystemMetrics(SM_MAXIMUMTOUCHES);
#endif
        return count > 0;
    }();
    if (has_screen) {
        Buttons::Want();
    }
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
    const auto counts = [&](const Finger& finger) {
        return Counts(finger, event.common.timestamp);
    };
    u32 buttons = plays && std::ranges::count_if(g_fingers, counts) >= 2 ? ButtonsSlide : 0;
    if (plays && SDL_GetTicksNS() < g_pressed.until) {
        buttons |= g_pressed.buttons;
    }
    for (const Finger& finger : g_fingers) {
        buttons |= plays ? finger.buttons : 0;
    }
    const Finger* const turning = plays ? MovesCamera(event.common.timestamp) : nullptr;
    const bool turns = turning != nullptr && turning->screen == event.tfinger.touchID &&
                       turning->id == event.tfinger.fingerID;
    const bool rests = plays && !g_fingers.empty() && (turning == nullptr || !turning->leads);
    lock.unlock();
    Input::HoldButtons(buttons);
    // While the window holds the mouse, as it does in play, SDL sends no mouse motion of a finger
    // but counts it to the mouse's movement.
    Input::IgnoreMouseMovement(rests);
    if (event.type == SDL_EVENT_FINGER_MOTION && turns) {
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
    hook(UpdateTalk, &BeforeTalk, Talk);
    hook(UpdateMark, &BeforeMark, Mark);
    const void* original = nullptr;
    if (Hooks::Replace(module_base, NextPage, c, capacity,
                       reinterpret_cast<const void*>(&OnNextPage),
                       &original) == Hooks::Result::Hooked) {
        g_next_page = reinterpret_cast<NextPageFunction>(const_cast<void*>(original));
    } else {
        LOG_ERROR(Input, "GRRport: the pages of a talk are not turned by the expected code");
    }
    if (Hooks::Replace(module_base, StartDodge, c, capacity,
                       reinterpret_cast<const void*>(&OnStartDodge),
                       &original) == Hooks::Result::Hooked) {
        g_start_dodge = reinterpret_cast<StartDodgeFunction>(const_cast<void*>(original));
    } else {
        LOG_ERROR(Input, "GRRport: the start of a dodge is not the expected code");
    }
}

} // namespace GrrPort::Grr::Touch
