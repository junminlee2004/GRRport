// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cctype>
#include <charconv>
#include <fstream>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <system_error>
#include <utility>

#include "input/input_handler.h"
#include "input/pad_bindings.h"
#include "launcher/input_config.h"

namespace GrrPort::Launcher {

namespace Game = Input::GameFunctions;

namespace {

constexpr std::string_view TouchSwipePrefix = "touchpad_swipe_enabled=";

constexpr std::string_view TrophyButtonsPrefix = "hotkey_trophy_list_pad=";

std::string DeadzonePrefix(std::string_view axis) {
    return "analog_deadzone=" + std::string(axis) + ",";
}

// The paddle and the button of a line such as "cross=l4", or nothing for any other line.
std::optional<std::pair<size_t, int>> PaddleLine(std::string_view compact) {
    const size_t equals = compact.find('=');
    if (equals == std::string_view::npos || equals == 0) {
        return std::nullopt;
    }
    const std::string_view input = compact.substr(equals + 1);
    const auto paddle = std::ranges::find_if(PaddleNames, [&](const PaddleName& candidate) {
        return input == candidate.name || input == candidate.short_name;
    });
    const auto button = std::ranges::find(PaddleButtons, compact.substr(0, equals));
    if (paddle == PaddleNames.end() || button == PaddleButtons.end()) {
        return std::nullopt;
    }
    return std::pair{static_cast<size_t>(paddle - PaddleNames.begin()),
                     static_cast<int>(button - PaddleButtons.begin())};
}

} // namespace

std::string Compact(std::string_view line) {
    std::string compact(line.substr(0, line.find('#')));
    std::erase_if(compact, [](unsigned char c) { return std::isspace(c) != 0; });
    return compact;
}

std::vector<std::string> KeysOf(std::string_view inputs) {
    std::vector<std::string> keys;
    for (const auto key : std::views::split(inputs, ',')) {
        if (!key.empty()) {
            keys.emplace_back(key.begin(), key.end());
        }
    }
    return keys;
}

Deadzones ReadDeadzones(const std::filesystem::path& file) {
    Deadzones deadzones;
    deadzones.fill({DeadzoneLow, DeadzoneHigh});
    std::ifstream in(file);
    for (std::string line; std::getline(in, line);) {
        const std::string compact = Compact(line);
        for (size_t i = 0; i < AxisNames.size(); ++i) {
            const std::string prefix = DeadzonePrefix(AxisNames[i]);
            if (!compact.starts_with(prefix)) {
                continue;
            }
            const char* const last = compact.data() + compact.size();
            int low = 0;
            int high = 0;
            const auto [comma, low_error] =
                std::from_chars(compact.data() + prefix.size(), last, low);
            if (low_error != std::errc{} || comma == last || *comma != ',') {
                continue;
            }
            const auto [end, high_error] = std::from_chars(comma + 1, last, high);
            if (high_error == std::errc{} && end == last) {
                deadzones[i] = {std::clamp(low, DeadzoneLow, DeadzoneHigh),
                                std::clamp(high, DeadzoneLow, DeadzoneHigh)};
            }
        }
    }
    return deadzones;
}

bool SaveConfigLines(const std::filesystem::path& file, const std::vector<ConfigLine>& changes) {
    std::vector<std::string> lines;
    {
        std::ifstream in(file);
        for (std::string line; std::getline(in, line);) {
            lines.push_back(std::move(line));
        }
    }
    std::vector<bool> written(changes.size());
    for (std::string& line : lines) {
        const std::string compact = Compact(line);
        for (size_t i = 0; i < changes.size(); ++i) {
            if (compact.starts_with(changes[i].prefix)) {
                line = changes[i].line;
                written[i] = true;
            }
        }
    }
    for (size_t i = 0; i < changes.size(); ++i) {
        if (!written[i]) {
            lines.push_back(changes[i].line);
        }
    }
    std::ofstream out(file, std::ios::trunc);
    for (const std::string& line : lines) {
        out << line << '\n';
    }
    return !out.fail();
}

std::vector<ConfigLine> DeadzoneLines(const Deadzones& deadzones) {
    std::vector<ConfigLine> lines;
    for (size_t i = 0; i < AxisNames.size(); ++i) {
        lines.push_back(
            {DeadzonePrefix(AxisNames[i]), "analog_deadzone = " + std::string(AxisNames[i]) + ", " +
                                               std::to_string(deadzones[i][0]) + ", " +
                                               std::to_string(deadzones[i][1])});
    }
    return lines;
}

// The place of L2 and R2 together in PaddleButtons.
constexpr int BothTriggers = static_cast<int>(PaddleButtons.size()) - 1;

PaddleBindings ReadPaddles(const std::filesystem::path& file) {
    PaddleBindings paddles{};
    std::ifstream in(file);
    for (std::string line; std::getline(in, line);) {
        const auto bound = PaddleLine(Compact(line));
        if (!bound) {
            continue;
        }
        int& paddle = paddles[bound->first];
        const std::string_view first = PaddleButtons[paddle];
        const std::string_view button = PaddleButtons[bound->second];
        if (paddle == 0) {
            paddle = bound->second;
        } else if ((first == "l2" && button == "r2") || (first == "r2" && button == "l2")) {
            paddle = BothTriggers;
        }
    }
    return paddles;
}

bool SavePaddles(const std::filesystem::path& file, const PaddleBindings& paddles) {
    std::vector<std::string> lines;
    {
        std::ifstream in(file);
        if (!in) {
            return false;
        }
        for (std::string line; std::getline(in, line);) {
            if (!PaddleLine(Compact(line))) {
                lines.push_back(std::move(line));
            }
        }
    }
    for (size_t i = 0; i < paddles.size(); ++i) {
        for (const std::string& button : KeysOf(PaddleButtons[paddles[i]])) {
            lines.push_back(button + " = " + std::string(PaddleNames[i].name));
        }
    }
    std::ofstream out(file, std::ios::trunc);
    for (const std::string& line : lines) {
        out << line << '\n';
    }
    return !out.fail();
}

bool ReadTouchSwipe(const std::filesystem::path& file) {
    bool on = false;
    std::ifstream in(file);
    for (std::string line; std::getline(in, line);) {
        const std::string compact = Compact(line);
        if (compact.starts_with(TouchSwipePrefix)) {
            const std::string_view value =
                std::string_view{compact}.substr(TouchSwipePrefix.size());
            on = value == "true" || value == "1";
        }
    }
    return on;
}

std::string ReadTrophyButtons(const std::filesystem::path& file) {
    std::string inputs;
    std::ifstream in(file);
    for (std::string line; std::getline(in, line);) {
        const std::string compact = Compact(line);
        if (compact.starts_with(TrophyButtonsPrefix)) {
            inputs = compact.substr(TrophyButtonsPrefix.size());
        }
    }
    return inputs == "unmapped" ? std::string{} : inputs;
}

ConfigLine TouchSwipeLine(bool on) {
    return {std::string(TouchSwipePrefix),
            std::string("touchpad_swipe_enabled = ") + (on ? "true" : "false")};
}

ConfigLine TrophyButtonsLine(const std::string& inputs) {
    return {std::string(TrophyButtonsPrefix),
            "hotkey_trophy_list_pad = " + (inputs.empty() ? "unmapped" : inputs)};
}

KeyBindings DefaultKeyBindings() {
    KeyBindings keys;
    for (const Game::Function& function : Game::Functions()) {
        keys.emplace_back(function.key);
    }
    return keys;
}

KeyBindings ReadKeyBindings(const std::filesystem::path& file) {
    const auto functions = Game::Functions();
    KeyBindings keys = DefaultKeyBindings();
    // The keys older configs have on the pad's buttons, for the functions without a line.
    KeyBindings pad_keys(functions.size());
    std::vector<bool> has_line(functions.size());
    bool any = false;
    std::ifstream in(file);
    for (std::string line; std::getline(in, line);) {
        const std::string compact = Compact(line);
        const auto equal = compact.find('=');
        if (equal == std::string::npos || equal == 0) {
            continue;
        }
        const Game::Function* const function = Game::Find(compact.substr(0, equal));
        if (function == nullptr) {
            const std::string input = compact.substr(equal + 1);
            const auto pressed =
                std::ranges::find(functions, compact.substr(0, equal), &Game::Function::output);
            if (pressed != functions.end() &&
                Input::string_to_keyboard_key_map.contains(input.substr(0, input.find(',')))) {
                pad_keys[pressed - functions.begin()] = input;
            }
            continue;
        }
        has_line[function - functions.data()] = true;
        if (!any) {
            any = true;
            keys.assign(functions.size(), {});
        }
        std::string& key = keys[function - functions.data()];
        if (key.empty() && compact.substr(equal + 1) != "unmapped") {
            key = compact.substr(equal + 1);
        }
    }
    for (size_t i = 0; i < functions.size(); ++i) {
        if (!has_line[i] && !pad_keys[i].empty()) {
            keys[i] = pad_keys[i];
        }
    }
    return keys;
}

HotkeyInputs DefaultHotkeys() {
    HotkeyInputs inputs;
    for (const Input::KeyboardHotkey& hotkey : Input::KeyboardHotkeys) {
        inputs.push_back(Compact(hotkey.input));
    }
    return inputs;
}

HotkeyInputs ReadHotkeys(const std::filesystem::path& file) {
    HotkeyInputs inputs = DefaultHotkeys();
    std::ifstream in(file);
    for (std::string line; std::getline(in, line);) {
        const std::string compact = Compact(line);
        for (size_t i = 0; i < inputs.size(); ++i) {
            const std::string prefix = std::string(Input::KeyboardHotkeys[i].name) + "=";
            if (compact.starts_with(prefix)) {
                const std::string input = compact.substr(prefix.size());
                inputs[i] = input == "unmapped" ? std::string{} : input;
            }
        }
    }
    return inputs;
}

bool SaveKeyBindings(const std::filesystem::path& file, const KeyBindings& keys) {
    const auto functions = Game::Functions();
    // The pad inputs the functions bind, and L2 and L3, which earlier configs gave keys.
    std::set<std::string_view> pad_outputs{"l2", "l3"};
    for (const Game::Function& function : functions) {
        if (!function.output.empty()) {
            pad_outputs.insert(function.output);
        }
    }
    const auto keyboard_only = [](std::string_view inputs) {
        while (!inputs.empty()) {
            const auto comma = inputs.find(',');
            if (!Input::string_to_keyboard_key_map.contains(std::string(inputs.substr(0, comma)))) {
                return false;
            }
            if (comma == std::string_view::npos) {
                break;
            }
            inputs.remove_prefix(comma + 1);
        }
        return true;
    };
    const auto blank = [](std::string_view line) {
        return std::ranges::all_of(line, [](unsigned char c) { return std::isspace(c) != 0; });
    };
    // The removed lines leave no runs of blank lines.
    std::vector<std::string> lines;
    std::optional<size_t> block_at;
    {
        std::ifstream in(file);
        for (std::string line; std::getline(in, line);) {
            const std::string compact = Compact(line);
            const auto equal = compact.find('=');
            if (equal != std::string::npos) {
                const std::string output = compact.substr(0, equal);
                if (output.starts_with("gr2_") ||
                    (pad_outputs.contains(output) && keyboard_only(compact.substr(equal + 1)))) {
                    block_at = block_at.value_or(lines.size());
                    continue;
                }
            }
            if (blank(line) && !lines.empty() && blank(lines.back())) {
                continue;
            }
            lines.push_back(std::move(line));
        }
    }
    std::vector<std::string> block;
    for (size_t i = 0; i < functions.size(); ++i) {
        const std::string& key = i < keys.size() ? keys[i] : std::string{};
        block.push_back(std::string(functions[i].name) + " = " + (key.empty() ? "unmapped" : key));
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

std::vector<ConfigLine> HotkeyLines(const HotkeyInputs& hotkeys, const HotkeyInputs& saved) {
    std::vector<ConfigLine> lines;
    for (size_t i = 0; i < hotkeys.size(); ++i) {
        const std::string name(Input::KeyboardHotkeys[i].name);
        if (hotkeys[i] != saved[i]) {
            lines.push_back(
                {name + "=", name + " = " + (hotkeys[i].empty() ? "unmapped" : hotkeys[i])});
        }
    }
    return lines;
}

std::string_view InputOwner(const KeyBindings& keys, const HotkeyInputs& hotkeys,
                            std::string_view inputs, size_t skip) {
    const auto functions = Game::Functions();
    std::vector<std::string> wanted = KeysOf(inputs);
    std::ranges::sort(wanted);
    for (size_t i = 0; i < hotkeys.size(); ++i) {
        std::vector<std::string> held = KeysOf(hotkeys[i]);
        std::ranges::sort(held);
        if (functions.size() + i != skip && held == wanted) {
            return Input::KeyboardHotkeys[i].label;
        }
    }
    for (size_t i = 0; skip >= functions.size() && i < functions.size(); ++i) {
        if (keys[i] == inputs) {
            return functions[i].label;
        }
    }
    return {};
}

HotkeyInputs ResetHotkeys(const KeyBindings& keys, const HotkeyInputs& hotkeys) {
    constexpr size_t Trophies = Input::TrophyListHotkey;
    HotkeyInputs reset = DefaultHotkeys();
    if (InputOwner(keys, reset, hotkeys[Trophies], keys.size() + Trophies).empty()) {
        reset[Trophies] = hotkeys[Trophies];
    }
    return reset;
}

std::string_view GameButton(const Game::Function& function) {
    if (function.name == "gr2_gravity_slide") {
        return "l2";
    }
    const auto buttons = Input::PadBindings::GameButtons();
    return std::ranges::find(buttons, function.output) != buttons.end() ? function.output
                                                                        : std::string_view{};
}

int PaddleChoice(const Game::Function& function) {
    if (function.name == "gr2_gravity_slide") {
        return BothTriggers;
    }
    const std::string_view button = GameButton(function);
    return button.empty()
               ? 0
               : static_cast<int>(std::ranges::find(PaddleButtons, button) - PaddleButtons.begin());
}

bool PaddlePresses(int paddle, const Game::Function& function) {
    return paddle != 0 &&
           (paddle == PaddleChoice(function) || PaddleButtons[paddle] == GameButton(function));
}

} // namespace GrrPort::Launcher
