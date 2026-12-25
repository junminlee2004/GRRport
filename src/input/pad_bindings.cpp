// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <vector>

#include "input/pad_bindings.h"

namespace Input::PadBindings {

namespace {

constexpr std::array<std::string_view, 16> Buttons{
    "cross", "circle", "square",  "triangle",        "l1",     "r1",       "l2",       "r2",
    "l3",    "r3",     "options", "touchpad_center", "pad_up", "pad_down", "pad_left", "pad_right",
};

// The pad buttons, triggers included, that a controller line can name as its input.
constexpr std::array<std::string_view, 16> PadInputs{
    "cross", "circle", "square",  "triangle", "l1",     "r1",       "l2",       "r2",
    "l3",    "r3",     "options", "back",     "pad_up", "pad_down", "pad_left", "pad_right",
};

std::string Compact(std::string_view line) {
    std::string compact{line.substr(0, line.find('#'))};
    std::erase_if(compact, [](unsigned char c) { return std::isspace(c) != 0; });
    return compact;
}

} // namespace

std::span<const std::string_view> GameButtons() {
    return Buttons;
}

Map Defaults() {
    Map buttons;
    for (const std::string_view button : Buttons) {
        buttons.emplace(button, button);
    }
    buttons["touchpad_center"] = "back";
    return buttons;
}

std::optional<std::pair<std::string, std::string>> ParseLine(std::string_view compact) {
    const auto equal = compact.find('=');
    if (equal == std::string_view::npos) {
        return std::nullopt;
    }
    const std::string_view output = compact.substr(0, equal);
    std::string_view input = compact.substr(equal + 1);
    // The input config's other name for it.
    if (input == "share") {
        input = "back";
    }
    if (std::ranges::find(Buttons, output) == Buttons.end() ||
        (input != "unmapped" && std::ranges::find(PadInputs, input) == PadInputs.end())) {
        return std::nullopt;
    }
    return std::pair{std::string{output}, input == "unmapped" ? std::string{} : std::string{input}};
}

Map Read(const std::filesystem::path& file) {
    Map buttons;
    std::ifstream in(file);
    for (std::string line; std::getline(in, line);) {
        if (auto pad = ParseLine(Compact(line))) {
            const auto [at, added] = buttons.try_emplace(std::move(pad->first), pad->second);
            if (!added && at->second.empty()) {
                at->second = std::move(pad->second);
            }
        }
    }
    if (buttons.empty()) {
        return Defaults();
    }
    for (const std::string_view button : Buttons) {
        buttons.try_emplace(std::string(button));
    }
    return buttons;
}

bool Save(const std::filesystem::path& file, const Map& buttons) {
    const auto blank = [](std::string_view line) {
        return std::ranges::all_of(line, [](unsigned char c) { return std::isspace(c) != 0; });
    };
    // The removed lines leave no runs of blank lines.
    std::vector<std::string> lines;
    std::optional<size_t> block_at;
    {
        std::ifstream in(file);
        if (!in) {
            return false;
        }
        for (std::string line; std::getline(in, line);) {
            if (ParseLine(Compact(line))) {
                block_at = block_at.value_or(lines.size());
                continue;
            }
            if (blank(line) && !lines.empty() && blank(lines.back())) {
                continue;
            }
            lines.push_back(std::move(line));
        }
    }
    std::vector<std::string> block;
    if (!block_at) {
        block.emplace_back();
        block.emplace_back("# Controller bindings");
    }
    for (const std::string_view button : Buttons) {
        const auto bound = buttons.find(button);
        const bool none = bound == buttons.end() || bound->second.empty();
        block.push_back(std::string(button) + " = " + (none ? "unmapped" : bound->second));
    }
    const size_t at = block_at.value_or(lines.size());
    if (at < lines.size() && !blank(lines[at])) {
        block.emplace_back();
    }
    lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(at), block.begin(), block.end());
    std::ofstream out(file, std::ios::trunc);
    for (const std::string& line : lines) {
        out << line << '\n';
    }
    return !out.fail();
}

} // namespace Input::PadBindings
