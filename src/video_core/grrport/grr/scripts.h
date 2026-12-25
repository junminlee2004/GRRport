// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>
#include <string_view>
#include <vector>

#include "common/types.h"

namespace Xbyak {
class CodeGenerator;
}

// Changes to the game's Lua scripts. The game compiles each script from its source text, so the
// text is changed in memory on the way to the compiler. A script that lacks any of the expected
// text runs as the game has it.
namespace GrrPort::Grr::Scripts {

/// Text a script holds exactly `count` times, and what stands there instead. Without line breaks
/// in `to`, the script's own line numbers stay.
struct Replacement {
    std::string_view from;
    std::string_view to;
    size_t count = 1;
};

/// A global function for the changed script: takes the Lua state, returns its number of results.
struct Function {
    const char* name;
    s32(PS4_SYSV_ABI* run)(void* lua);
};

/// Changes a script, named by the end of its path in lower case, such as "/menu/title.lua". The
/// texts must outlive the game. Call before Install, once for each script.
void Change(std::string_view script, std::vector<Replacement> replacements,
            std::vector<Function> functions = {});

/// Whether the script was changed when the game last loaded it.
bool Changed(std::string_view script);

/// Pushes a function's result.
void Push(void* lua, bool value);

/// When the executable loads. Its stubs go to c, within capacity bytes.
void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

} // namespace GrrPort::Grr::Scripts
