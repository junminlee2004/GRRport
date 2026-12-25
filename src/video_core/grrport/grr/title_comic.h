// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <functional>
#include <optional>
#include <span>
#include <vector>

#include "common/types.h"

// The title screen's comic, title.gcd, with one more button. A comic is a header of 16 bytes with
// the number of its chunks, the table of the chunks, and the chunks: nodes, draws, texts,
// materials, animations and others, which name each other by their place among their kind.
namespace GrrPort::Grr::TitleComic {

/// An entry of the table.
struct Chunk {
    u32 type;
    u32 offset;
    u32 size;
    u32 zero;
};
static_assert(sizeof(Chunk) == 16);

/// The chunks the button adds to the table.
inline constexpr u32 AddedChunks = 18;
/// Chunks from this offset up are not in the game's file but in Comic::data.
inline constexpr u32 DataOffset = 0xc0000000;
/// A type the game's loader passes over.
inline constexpr u32 UnusedType = 0xffff;

struct Comic {
    std::vector<Chunk> table;
    std::vector<u8> data;
};

/// Reads size bytes of the game's file at offset.
using ReadFile = std::function<void(u8* to, u32 offset, u32 size)>;

/// The comic with a copy of the Credits button below Credits, which moves up with Gallery. The
/// copy's text is the one at `text_key`, drawn `text_scale` as large, its button prompt is
/// "button05", and its animations are those of Credits with "exit" for "free" in their names and
/// "btn05ex" for "btn02cv". Nothing when the file is not built as expected.
std::optional<Comic> AddExit(std::span<const Chunk> table, const ReadFile& read,
                             const char* text_key, float text_scale);

} // namespace GrrPort::Grr::TitleComic
