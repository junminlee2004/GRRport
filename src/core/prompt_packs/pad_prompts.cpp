// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <utility>

#include "core/prompt_packs/pad_prompts.h"

namespace PromptPacks::Pad {

namespace {

using Keyboard::Label;

// The slot buttons that show a game button, and that game button by the input config's name. The
// gravity slide's picture has L2 on "slide" and R2 beside it.
constexpr std::array<std::pair<std::string_view, std::string_view>, 16> GameSlots{{
    {"cross", "cross"},
    {"circle", "circle"},
    {"square", "square"},
    {"triangle", "triangle"},
    {"L1", "l1"},
    {"R1", "r1"},
    {"L2", "l2"},
    {"R2", "r2"},
    {"L3", "l3"},
    {"R3", "r3"},
    {"OPTIONS", "options"},
    {"pad_up", "pad_up"},
    {"pad_down", "pad_down"},
    {"pad_left", "pad_left"},
    {"pad_right", "pad_right"},
    {"slide", "l2"},
}};

Label Text(std::string text) {
    return Label{std::move(text), {}};
}

Label Mark(std::string symbol) {
    return Label{{}, std::move(symbol)};
}

// A pad button's label on the layout's pad, by the input config's name.
Label PadLabel(std::string_view layout, std::string_view button) {
    struct Row {
        std::string_view button;
        Label playstation;
        Label xbox;
        Label nintendo;
        Label valve;
    };
    const std::array<Row, 16> rows{{
        {"cross", Mark("ps_cross"), Text("A"), Text("B"), Text("A")},
        {"circle", Mark("ps_circle"), Text("B"), Text("A"), Text("B")},
        {"square", Mark("ps_square"), Text("X"), Text("Y"), Text("X")},
        {"triangle", Mark("ps_triangle"), Text("Y"), Text("X"), Text("Y")},
        {"l1", Text("L1"), Text("LB"), Text("L"), Text("L1")},
        {"r1", Text("R1"), Text("RB"), Text("R"), Text("R1")},
        {"l2", Text("L2"), Text("LT"), Text("ZL"), Text("L2")},
        {"r2", Text("R2"), Text("RT"), Text("ZR"), Text("R2")},
        {"l3", Text("L3"), Text("LS"), Text("LS"), Text("L3")},
        {"r3", Text("R3"), Text("RS"), Text("RS"), Text("R3")},
        {"options", Text("OPTIONS"), Mark("menu"), Mark("plus"), Mark("menu")},
        {"back", Text("SHARE"), Mark("view"), Mark("minus"), Mark("view")},
        {"pad_up", Mark("arrow_up"), Mark("arrow_up"), Mark("arrow_up"), Mark("arrow_up")},
        {"pad_down", Mark("arrow_down"), Mark("arrow_down"), Mark("arrow_down"),
         Mark("arrow_down")},
        {"pad_left", Mark("arrow_left"), Mark("arrow_left"), Mark("arrow_left"),
         Mark("arrow_left")},
        {"pad_right", Mark("arrow_right"), Mark("arrow_right"), Mark("arrow_right"),
         Mark("arrow_right")},
    }};
    const Row& row = *std::ranges::find(rows, button, &Row::button);
    return layout == "xbox"          ? row.xbox
           : layout == "switch"      ? row.nintendo
           : layout == "playstation" ? row.playstation
                                     : row.valve;
}

} // namespace

std::map<std::string, std::string> Changed(const Input::PadBindings::Map& buttons) {
    const Input::PadBindings::Map defaults = Input::PadBindings::Defaults();
    std::map<std::string, std::string> changed;
    for (const auto& [slot, game_button] : GameSlots) {
        const std::string& bound = buttons.find(game_button)->second;
        if (bound == defaults.find(game_button)->second) {
            continue;
        }
        const auto shown = std::ranges::find(
            GameSlots, bound, &std::pair<std::string_view, std::string_view>::second);
        changed.emplace(slot, shown != GameSlots.end() ? shown->first : std::string_view{});
    }
    return changed;
}

std::map<std::string, Label> Labels(std::string_view layout,
                                    const Input::PadBindings::Map& buttons) {
    std::map<std::string, Label> labels;
    for (const auto& [slot, game_button] : GameSlots) {
        if (const std::string& bound = buttons.find(game_button)->second; !bound.empty()) {
            labels.emplace(slot, PadLabel(layout, bound));
        }
    }
    return labels;
}

} // namespace PromptPacks::Pad
