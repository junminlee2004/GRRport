// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <map>
#include <string>
#include <string_view>

#include "core/prompt_packs/keyboard_prompts.h"
#include "input/pad_bindings.h"

// Pad button prompts that follow the player's button bindings. A game button with another pad
// button than by default shows that button: in the button font by the pad's own glyph of it, on
// the textures by its name or mark on the keyboard pack's blank ones.
namespace PromptPacks::Pad {

/// Each slot button ("cross", "R2", ...) whose game button has another pad button than by
/// default, and the slot button that shows that pad button. A slot without it shows its label.
std::map<std::string, std::string> Changed(const Input::PadBindings::Map& buttons);

/// The label of the pad button bound to each slot button, as layout's prompts ("playstation",
/// "xbox", "switch", "steamdeck", "steamcontroller") show it.
std::map<std::string, Keyboard::Label> Labels(std::string_view layout,
                                              const Input::PadBindings::Map& buttons);

} // namespace PromptPacks::Pad
