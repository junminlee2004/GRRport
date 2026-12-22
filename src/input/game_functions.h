// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <span>
#include <string_view>

// The game's own functions, bound to keys by the input config's gr2_<function> lines.
namespace Input::GameFunctions {

struct Function {
    /// The input config's output name.
    std::string_view name;
    /// The function's name in the launcher.
    std::string_view label;
    /// What it presses on the pad, as the launcher shows it.
    std::string_view pad;
    /// The pad output it binds, or empty when it presses more than one.
    std::string_view output;
    /// Its key in GRRport's default input config, or empty for none.
    std::string_view key;
};

/// Every function, in the launcher's order.
std::span<const Function> Functions();

/// The function an input config output names, or null.
const Function* Find(std::string_view name);

} // namespace Input::GameFunctions
