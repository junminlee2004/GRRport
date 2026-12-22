// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <utility>

#include "input/game_functions.h"

namespace Input::GameFunctions {

namespace {

// FUN_00657300 turns the pad's buttons into the player's actions by the table 0x13c68f0. Dodge
// (FUN_006f2350) wants the left stick tilted. The gravity slide (FUN_006f2710) wants L2 and R2. On
// the map (FUN_00630d00) the D-pad jumps to places: left to Kat, down to the nearest manhole.
constexpr Function Table[]{
    {"gr2_move_forward", "Move Forward", "Left stick up", "axis_left_y_minus", "w"},
    {"gr2_move_back", "Move Back", "Left stick down", "axis_left_y_plus", "s"},
    {"gr2_move_left", "Move Left", "Left stick left", "axis_left_x_minus", "a"},
    {"gr2_move_right", "Move Right", "Left stick right", "axis_left_x_plus", "d"},
    {"gr2_jump", "Jump", "Cross", "cross", "space"},
    {"gr2_attack", "Normal Attack", "Square", "square", "leftbutton"},
    {"gr2_special_attack", "Special Attack", "Triangle", "triangle", "f"},
    {"gr2_stasis_field", "Stasis Field (Grab)", "Circle", "circle", "r"},
    {"gr2_shift_gravity", "Shift Gravity", "R1", "r1", "rightbutton"},
    {"gr2_return_gravity", "Return Gravity", "L1", "l1", "q"},
    {"gr2_gravity_slide", "Gravity Slide (Hold)", "L2 + R2", "", "lshift"},
    {"gr2_evade", "Evade", "R2", "r2", "e"},
    {"gr2_pad_up", "First-person View", "D-pad up", "pad_up", "1"},
    {"gr2_reset_camera", "Reset Camera", "D-pad down", "pad_down", "middlebutton"},
    {"gr2_pad_left", "D-pad left", "D-pad left", "pad_left", "left"},
    {"gr2_pad_right", "D-pad right", "D-pad right", "pad_right", "right"},
    {"gr2_close_up", "Close-up", "Tap the touch pad", "touchpad_center", "c"},
    {"gr2_pause", "Pause", "OPTIONS", "options", "escape"},
};

} // namespace

std::span<const Function> Functions() {
    return Table;
}

const Function* Find(std::string_view name) {
    // What earlier configs called the lines on the same pad inputs.
    constexpr std::pair<std::string_view, std::string_view> Renamed[]{
        {"gr2_panther", "gr2_close_up"},      {"gr2_photo_mode", "gr2_pad_up"},
        {"gr2_first_person", "gr2_pad_left"}, {"gr2_map", "gr2_pad_right"},
        {"gr2_gesture", "gr2_reset_camera"},
    };
    for (const auto& [old_name, new_name] : Renamed) {
        if (name == old_name) {
            name = new_name;
        }
    }
    const auto it = std::ranges::find(Table, name, &Function::name);
    return it != std::end(Table) ? &*it : nullptr;
}

} // namespace Input::GameFunctions
