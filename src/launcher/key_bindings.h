// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <windows.h>
// windows.h first
#include "input/pad_bindings.h"
#include "launcher/input_config.h"

namespace GrrPort::Launcher {

/// Shows the Key Bindings dialog over owner, with the hotkeys but the trophy list's after the
/// game's functions. Returns the keys on OK if they were changed or reset, and leaves the edited
/// hotkeys in hotkeys.
std::optional<KeyBindings> EditKeyBindings(HWND owner, const KeyBindings& keys,
                                           HotkeyInputs& hotkeys);

/// Shows the Button Bindings dialog over owner, naming the pad's buttons as layout's prompts show
/// them ("xbox", "switch", ...). Returns the buttons on OK if they were changed or reset, and
/// leaves the edited back paddles in paddles.
std::optional<Input::PadBindings::Map> EditPadBindings(HWND owner,
                                                       const Input::PadBindings::Map& buttons,
                                                       PaddleBindings& paddles,
                                                       std::string_view layout);

/// Waits over owner for up to three keys held together, or pad buttons if pad is true, until all
/// are let go, and returns them as an input config line's inputs. Empty when the countdown ends
/// first.
std::string CaptureCombination(HWND owner, HFONT font, UINT dpi, const std::wstring& function,
                               bool pad);

/// The text of an input config line's inputs ("l3,r3" -> "L3 + R3"), with pad buttons named as
/// layout's prompts show them.
std::wstring CombinationText(std::string_view inputs, bool pad, std::string_view layout);

/// What a pad button or back paddle does with those bindings: a game function, or else the
/// PlayStation button it presses. Empty for nothing.
std::wstring ButtonUse(const Input::PadBindings::Map& buttons, const PaddleBindings& paddles,
                       std::string_view input);

} // namespace GrrPort::Launcher
