// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <map>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json_fwd.hpp>

#include "common/types.h"

// Keyboard button prompts that follow the player's bindings. The keyboard pack's members are the
// game's prompt textures and its button font with every key left blank, and its slots say where
// each label goes and how big it is. When the game starts, the key bound to each PlayStation
// button is drawn there: key names in the game's own DIN Round, made bolder, the mouse buttons,
// the wheel, Space, Shift and the arrows as symbols.
namespace PromptPacks::Keyboard {

/// A key as a prompt shows it: a name, or a symbol of keyboard_symbols.h.
struct Label {
    std::string text;
    std::string symbol;
};

/// The label of each slot button ("cross", "R2", "Lstick", "slide", ...) from the player's input
/// config. Buttons with no key bound are missing.
std::map<std::string, Label> BoundLabels();

/// Draws labels, by slot button, into the members of the keyboard pack, keyed by lower-case
/// archive and member path, as slots describes; font is the game's DIN Round. Buttons without
/// a label show a dash. False when a member could not be drawn; the members are unusable then.
bool Compose(const nlohmann::json& slots, std::span<const u8> font,
             const std::map<std::string, Label>& labels,
             std::map<std::pair<std::string, std::string>, std::vector<u8>>& members);

} // namespace PromptPacks::Keyboard
