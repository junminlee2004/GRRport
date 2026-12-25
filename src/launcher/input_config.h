// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>
#include <SDL3/SDL_gamepad.h>

#include "input/game_functions.h"

// The launcher's lines of the input config and of the global one, for its windows on Windows and
// on Linux: the stick and trigger deadzones, the touch pad swipe switch, the back paddles, the
// keys of the game's functions and the hotkeys. Input::PadBindings has the pad buttons' lines.
namespace GrrPort::Launcher {

/// A config line without its comment and spaces, as the input config parser reads it.
std::string Compact(std::string_view line);

/// The inputs of "lctrl,lshift,end".
std::vector<std::string> KeysOf(std::string_view inputs);

inline constexpr int DeadzoneLow = 1;
inline constexpr int DeadzoneHigh = 127;

/// The input config's names of the sticks, then of the triggers, in the order of Deadzones.
inline constexpr std::array<std::string_view, 4> AxisNames{"leftjoystick", "rightjoystick", "l2",
                                                           "r2"};

/// The minimum and maximum deadzone of each stick and trigger.
using Deadzones = std::array<std::array<int, 2>, AxisNames.size()>;

/// The "analog_deadzone = axis, min, max" lines. An axis without one keeps the parser's 1 and 127.
Deadzones ReadDeadzones(const std::filesystem::path& file);

/// A line of the input config to write: the start of the line it replaces, as Compact gives it,
/// and the line.
struct ConfigLine {
    std::string prefix;
    std::string line;
};

std::vector<ConfigLine> DeadzoneLines(const Deadzones& deadzones);

/// Rewrites the input config's lines that start with each prefix and adds the missing ones at its
/// end.
bool SaveConfigLines(const std::filesystem::path& file, const std::vector<ConfigLine>& changes);

/// Whether the input config turns touch pad swipes on: its last touchpad_swipe_enabled line.
bool ReadTouchSwipe(const std::filesystem::path& file);

ConfigLine TouchSwipeLine(bool on);

/// The back paddles by the input config's two names each: upper left, upper right, lower left,
/// lower right.
struct PaddleName {
    std::string_view name;
    std::string_view short_name;
};
inline constexpr std::array PaddleNames{
    PaddleName{"lpaddle_high", "l4"},
    PaddleName{"rpaddle_high", "r4"},
    PaddleName{"lpaddle_low", "l5"},
    PaddleName{"rpaddle_low", "r5"},
};

/// What a paddle can press: nothing, a PlayStation button by the input config's name, or L2 and R2
/// together for the gravity slide.
inline constexpr std::array<std::string_view, 18> PaddleButtons{
    "",          "cross", "circle", "square",  "triangle",        "l1",     "r1",       "l2",
    "r2",        "l3",    "r3",     "options", "touchpad_center", "pad_up", "pad_down", "pad_left",
    "pad_right", "l2,r2"};

/// Each paddle's place in PaddleButtons.
using PaddleBindings = std::array<int, PaddleNames.size()>;

/// A paddle's first line counts, and one for L2 and one for R2 together.
PaddleBindings ReadPaddles(const std::filesystem::path& file);

/// Puts the paddles' lines at the input config's end, beside the buttons' own lines.
bool SavePaddles(const std::filesystem::path& file, const PaddleBindings& paddles);

/// The keys of the game's functions (Input::GameFunctions), one input config key name per function
/// in its order, empty for none.
using KeyBindings = std::vector<std::string>;

/// GRRport's default keys.
KeyBindings DefaultKeyBindings();

/// The keys of the input config's gr2_ lines, or of the pad's button for a function without one;
/// the default keys when it has no gr2_ lines.
KeyBindings ReadKeyBindings(const std::filesystem::path& file);

/// Writes the keys as the input config's gr2_ lines, in place of its keyboard and mouse lines for
/// the pad inputs the functions use.
bool SaveKeyBindings(const std::filesystem::path& file, const KeyBindings& keys);

/// The inputs of the global input config's hotkeys, one per Input::KeyboardHotkeys entry in its
/// order: key names with commas between them, empty for none.
using HotkeyInputs = std::vector<std::string>;

HotkeyInputs DefaultHotkeys();

/// The default hotkeys with the trophy list's own keys, unless one of the keys is among them.
HotkeyInputs ResetHotkeys(const KeyBindings& keys, const HotkeyInputs& hotkeys);

/// Each hotkey's last line, or its default inputs where the config has none, as the game adds it.
HotkeyInputs ReadHotkeys(const std::filesystem::path& file);

/// The lines of the hotkeys that differ from saved. An unchanged hotkey keeps its lines: a config
/// may give it several.
std::vector<ConfigLine> HotkeyLines(const HotkeyInputs& hotkeys, const HotkeyInputs& saved);

/// The global input config's pad buttons for the trophy list: its last line of them.
std::string ReadTrophyButtons(const std::filesystem::path& file);

ConfigLine TrophyButtonsLine(const std::string& inputs);

/// The English label of the row other than skip that has the same keys in any order, a hotkey or,
/// for a hotkey, a function; empty when none has them. The hotkeys' rows follow the functions'. A
/// key moves between functions, but never to or from a hotkey.
std::string_view InputOwner(const KeyBindings& keys, const HotkeyInputs& hotkeys,
                            std::string_view inputs, size_t skip);

/// The PlayStation button the Button Bindings dialog binds for a function, or empty for the left
/// stick's. The gravity slide holds R2 too, which is Evade's.
std::string_view GameButton(const Input::GameFunctions::Function& function);

/// What a back paddle bound to a function presses, as its place in PaddleButtons; 0 for a function
/// without a button.
int PaddleChoice(const Input::GameFunctions::Function& function);

/// Whether a paddle's place in PaddleButtons presses the function's button. A hand-written line can
/// give a paddle L2 alone, which counts as the gravity slide's.
bool PaddlePresses(int paddle, const Input::GameFunctions::Function& function);

/// A pad button by the input config's input name; triggers are axes.
struct PadInput {
    std::string_view name;
    SDL_GamepadButton button;
    SDL_GamepadAxis axis;
};

inline constexpr std::array<PadInput, 20> PadInputs{{
    {"cross", SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_AXIS_INVALID},
    {"circle", SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_AXIS_INVALID},
    {"square", SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_AXIS_INVALID},
    {"triangle", SDL_GAMEPAD_BUTTON_NORTH, SDL_GAMEPAD_AXIS_INVALID},
    {"l1", SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, SDL_GAMEPAD_AXIS_INVALID},
    {"r1", SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, SDL_GAMEPAD_AXIS_INVALID},
    {"l2", SDL_GAMEPAD_BUTTON_INVALID, SDL_GAMEPAD_AXIS_LEFT_TRIGGER},
    {"r2", SDL_GAMEPAD_BUTTON_INVALID, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER},
    {"l3", SDL_GAMEPAD_BUTTON_LEFT_STICK, SDL_GAMEPAD_AXIS_INVALID},
    {"r3", SDL_GAMEPAD_BUTTON_RIGHT_STICK, SDL_GAMEPAD_AXIS_INVALID},
    {"options", SDL_GAMEPAD_BUTTON_START, SDL_GAMEPAD_AXIS_INVALID},
    {"back", SDL_GAMEPAD_BUTTON_BACK, SDL_GAMEPAD_AXIS_INVALID},
    {"pad_up", SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_AXIS_INVALID},
    {"pad_down", SDL_GAMEPAD_BUTTON_DPAD_DOWN, SDL_GAMEPAD_AXIS_INVALID},
    {"pad_left", SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_AXIS_INVALID},
    {"pad_right", SDL_GAMEPAD_BUTTON_DPAD_RIGHT, SDL_GAMEPAD_AXIS_INVALID},
    {"lpaddle_high", SDL_GAMEPAD_BUTTON_LEFT_PADDLE1, SDL_GAMEPAD_AXIS_INVALID},
    {"rpaddle_high", SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1, SDL_GAMEPAD_AXIS_INVALID},
    {"lpaddle_low", SDL_GAMEPAD_BUTTON_LEFT_PADDLE2, SDL_GAMEPAD_AXIS_INVALID},
    {"rpaddle_low", SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2, SDL_GAMEPAD_AXIS_INVALID},
}};

} // namespace GrrPort::Launcher
