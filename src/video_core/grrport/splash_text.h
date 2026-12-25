// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <memory>
#include <string_view>
#include <vector>
#include <ft2build.h>
#include FT_FREETYPE_H

#include "common/types.h"

namespace GrrPort {

/// Draws a line of text on the CPU for the splash, which has no pipelines yet, in the built-in
/// fonts that the current language needs.
class SplashText {
public:
    /// Letters of a height in pixels.
    explicit SplashText(u32 pixels);
    ~SplashText();

    SplashText(const SplashText&) = delete;
    SplashText& operator=(const SplashText&) = delete;

    /// The size of the box around a text in UTF-8, or 0 without a font.
    u32 Width(std::string_view text);
    u32 Height() const;

    /// How much of each pixel of a box of width x Height() the text, centred in it, covers, and
    /// how much the rim around its letters does.
    void Draw(std::string_view text, u32 width, std::vector<u8>& letters, std::vector<u8>& rim);

private:
    struct Font {
        std::shared_ptr<std::vector<unsigned char>> file;
        FT_Face face = nullptr;
    };

    void Open(Font& font, const char* path, u32 pixels);
    /// The slot of the character's glyph in the first font that has it, rendered if wanted.
    FT_GlyphSlot Glyph(char32_t character, bool render);
    s32 Advance(std::u32string_view text);

    FT_Library library = nullptr;
    std::array<Font, 2> fonts;
    s32 rim_radius;
    s32 ascent = 0;
    s32 descent = 0;
};

} // namespace GrrPort
