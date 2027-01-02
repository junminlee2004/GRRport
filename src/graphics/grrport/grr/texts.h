// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "common/types.h"

namespace Xbyak {
class CodeGenerator;
}

// The game's texts, which it looks up by key in the language it shows, with the port's own beside
// them.
namespace GrrPort::Grr::Texts {

/// The first and the last character of a stretch, from 1, and its look, whose second byte is the
/// font.
struct Run {
    u16 first;
    u16 last;
    std::array<u8, 4> look;
};

struct Record {
    std::string text;
    /// The alignment and a byte more.
    std::array<u8, 2> layout{};
    std::vector<Run> runs;
};

Record Decode(const u8* record);

/// The record as the game reads it, in memory that stays: the game keeps pointers to it.
const u8* Keep(Record record);

/// A text in one run, with the look of another.
Record Plain(std::string text, const Record& like);

/// A button's icon and what it does.
struct Prompt {
    std::string icon;
    std::string label;
};

/// The prompts of a caption, whose icons and labels take turns in it.
std::vector<Prompt> PromptsOf(const Record& caption);

/// A caption of these prompts, with the look of another.
Record Caption(std::span<const Prompt> prompts, const Record& like);

/// The label of an icon in one of the game's captions, or nothing.
std::string LabelOf(const char* key, std::string_view icon, u32 language);

size_t Characters(std::string_view text);

/// The count characters of text from the first, counted from 0.
std::string_view Part(std::string_view text, size_t first, size_t count);

/// Draw thread: the stretches with the pad's buttons of the text whose picture has its texture
/// object at texture, which is PictureTexture into it; none for other textures.
std::vector<Run> ButtonsOf(u64 texture);
inline constexpr u64 PictureTexture = 0x78;

/// Asked at every lookup: the record of a key, from Keep, or null to leave it to the game.
using Source = const u8* (*)(std::string_view key, u32 language);

/// Adds a source. Before Install.
void Add(Source source);

/// The game's own record of a key, with the button prompts shown now, or null.
const u8* Own(const char* key, u32 language);

/// The language the game shows, one of its own numbers.
u32 Shown();

/// English text in one of the game's languages.
std::string Say(std::string_view english, u32 language = Shown());

/// Game's thread, in a page's frame: draws the text of a key on a screen of 960 x 540, about x or
/// from it as the text's record says. The game's pages have their texts outlined, its comics not.
/// If front is true, the text is drawn over the comics, as the credits are.
void Draw(float x, float y, float size, const std::array<float, 4>& colour, const std::string& key,
          bool outlined = true, bool front = false);

/// When the executable loads, before what adds sources is put in place. False if the game's code
/// is not the expected one: no source is asked then. Its stub goes to c, within capacity bytes.
bool Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

} // namespace GrrPort::Grr::Texts
