// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>
#include <optional>
#include <span>

#include "common/types.h"
#include "video_core/grrport/grr/title_comic.h"

namespace Xbyak {
class CodeGenerator;
}

// Changes to the game's comics, the .gcd files its menus are, in memory while the game loads them.
namespace GrrPort::Grr::Comics {

/// Makes the changed comic from the table of the game's file. Runs in the job that loads it.
using Build = std::optional<TitleComic::Comic> (*)(std::span<const TitleComic::Chunk> table,
                                                   const TitleComic::ReadFile& read);

/// Changes the comic of a name while the script that uses it is changed: `added` is how many chunks
/// more than the file's the built one has. Before Install, at most twice.
void Change(const char* name, const char* script, u32 added, Build build);

/// Whether the comic was changed when the game last loaded it.
bool Changed(const char* name);

/// When the executable loads. Its stubs go to c, within capacity bytes. False if the game's code
/// is not the expected one: the comics stay as they are then.
bool Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

} // namespace GrrPort::Grr::Comics
