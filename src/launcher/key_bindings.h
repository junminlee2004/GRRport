// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <windows.h>
// windows.h first
#include "input/pad_bindings.h"

// The keys of the game's functions (Input::GameFunctions), one input config key name per function
// in its order, empty for none.
namespace GrrPort::Launcher {

using KeyBindings = std::vector<std::string>;

/// GRRport's default keys.
KeyBindings DefaultKeyBindings();

/// The keys of the input config's gr2_ lines; the default keys when it has none.
KeyBindings ReadKeyBindings(const std::filesystem::path& file);

/// Writes the keys as the input config's gr2_ lines, in place of its keyboard and mouse lines for
/// the pad inputs the functions use.
bool SaveKeyBindings(const std::filesystem::path& file, const KeyBindings& keys);

/// The inputs of the global input config's hotkeys, one per Input::KeyboardHotkeys entry in its
/// order: key names with commas between them, empty for none.
using HotkeyInputs = std::vector<std::string>;

HotkeyInputs DefaultHotkeys();

/// Each hotkey's last line, or its default inputs where the config has none, as the game adds it.
HotkeyInputs ReadHotkeys(const std::filesystem::path& file);

/// Shows the Key Bindings dialog over owner, with the hotkeys after the game's functions. Returns
/// the edited keys on OK and leaves the edited hotkeys in hotkeys.
std::optional<KeyBindings> EditKeyBindings(HWND owner, const KeyBindings& keys,
                                           HotkeyInputs& hotkeys);

/// Shows the Button Bindings dialog over owner, naming the pad's buttons as layout's prompts show
/// them ("xbox", "switch", ...). Returns the edited buttons on OK.
std::optional<Input::PadBindings::Map> EditPadBindings(HWND owner,
                                                       const Input::PadBindings::Map& buttons,
                                                       std::string_view layout);

} // namespace GrrPort::Launcher
