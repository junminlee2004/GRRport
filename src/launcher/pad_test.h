// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <chrono>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <SDL3/SDL_gamepad.h>

#include "common/types.h"

// The Test Controller Input dialog's gamepad: it reads the pad's buttons,
// sticks, triggers, touch pad and motion sensors, draws them through a Canvas and rumbles the pad.
namespace GrrPort::Launcher::PadTest {

/// A rectangle in pixels at 96 DPI from the view's top left corner. Right and bottom are outside.
struct Area {
    int left;
    int top;
    int right;
    int bottom;
};

struct Color {
    u8 red;
    u8 green;
    u8 blue;
};

/// What the dialog draws the view with.
class Canvas {
public:
    virtual void Box(const Area& area, Color fill, Color edge) = 0;
    virtual void Ellipse(const Area& area, Color fill, Color edge) = 0;
    /// UTF-8 text in the dialogs' font, in the middle of the area or at its left.
    virtual void Text(const Area& area, const std::string& text, Color color, bool centered) = 0;

protected:
    ~Canvas() = default;
};

inline constexpr int ViewWidth = 540;
inline constexpr int ViewHeight = 304;

/// The pad's inputs the view shows, by the input config's names.
inline constexpr std::array<std::string_view, 20> Inputs{
    "cross",     "circle",       "square",       "triangle",    "l1",
    "r1",        "l2",           "r2",           "l3",          "r3",
    "options",   "back",         "pad_up",       "pad_down",    "pad_left",
    "pad_right", "lpaddle_high", "rpaddle_high", "lpaddle_low", "rpaddle_low"};

/// Each of Inputs by the name the view shows.
using Names = std::array<std::string, Inputs.size()>;

struct Pad {
    SDL_JoystickID id;
    std::string name;
    std::string guid;
};

class Session {
public:
    Session();
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    /// The gamepads connected now, in SDL's order.
    std::vector<Pad> Pads() const;
    /// Tests the pad, in place of the one before.
    void Open(SDL_JoystickID id);
    /// The pad tested, while it is connected.
    bool Connected() const;
    bool CanRumble() const;

    /// Reads the pad, and ends a rumble whose time is up.
    void Update();
    void Paint(Canvas& canvas, const Names& names) const;

    /// Runs the large motor, or else the small one, for a second at full strength.
    void Rumble(bool large);

    /// Whether OPTIONS and SHARE have been held together long enough to close the dialog.
    bool HeldToClose() const;

private:
    using Clock = std::chrono::steady_clock;

    struct Reading {
        std::array<bool, Inputs.size()> has{};
        std::array<bool, Inputs.size()> down{};
        // The left stick's x and y, then the right one's, from -1 to 1.
        std::array<float, 4> sticks{};
        std::array<float, 2> triggers{};
        bool touch_pad = false;
        bool touch_click = false;
        // The fingers on the touch pad, from 0 to 1 across and down.
        std::vector<std::array<float, 2>> fingers;
        bool gyro = false;
        bool accelerometer = false;
        // Degrees per second about the pad's pitch, yaw and roll axes.
        std::array<float, 3> turn{};
        // Acceleration along x, y and z in g.
        std::array<float, 3> pull{};
    };

    void Close();

    bool gamepads = false;
    SDL_Gamepad* pad = nullptr;
    Reading reading;
    std::optional<Clock::time_point> rumble_end;
    std::optional<Clock::time_point> held_since;
};

} // namespace GrrPort::Launcher::PadTest
