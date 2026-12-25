// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <string>
#include <imgui_internal.h>

#include "core/language/language.h"
#include "core/libraries/font/font_internal.h"
#include "video_core/grrport/splash_text.h"

namespace GrrPort {

namespace {

// The font of the console languages whose letters the Latin, Greek and Cyrillic one lacks.
const char* ScriptFont(int console_language) {
    switch (console_language) {
    case 0:
        return "@builtin/NotoSansCJK-Regular.jp.ttc";
    case 9:
        return "@builtin/NotoSansCJK-Regular.kr.ttc";
    case 10:
        return "@builtin/NotoSansCJK-Regular.tc.ttc";
    case 11:
        return "@builtin/NotoSansCJK-Regular.sc.ttc";
    case 27:
        return "@builtin/NotoSansThai-Regular.ttf";
    default:
        return nullptr;
    }
}

std::u32string Characters(std::string_view text) {
    std::u32string characters;
    const char* const end = text.data() + text.size();
    for (const char* at = text.data(); at < end;) {
        unsigned int character = 0;
        at += ImTextCharFromUtf8(&character, at, end);
        characters.push_back(character);
    }
    return characters;
}

} // namespace

SplashText::SplashText(u32 pixels) : rim_radius{std::max(static_cast<s32>(pixels) / 12, 1)} {
    if (FT_Init_FreeType(&library) != 0) {
        library = nullptr;
        return;
    }
    Open(fonts[0], "@builtin/NotoSans-Regular.ttf", pixels);
    if (const char* const path = ScriptFont(Language::Current()); path != nullptr) {
        Open(fonts[1], path, pixels);
    }
}

SplashText::~SplashText() {
    for (const Font& font : fonts) {
        if (font.face != nullptr) {
            FT_Done_Face(font.face);
        }
    }
    if (library != nullptr) {
        FT_Done_FreeType(library);
    }
}

void SplashText::Open(Font& font, const char* path, u32 pixels) {
    u32 index = 0;
    font.file = Libraries::Font::Internal::LoadBuiltinFontBytesShared(path, &index);
    if (font.file == nullptr ||
        FT_New_Memory_Face(library, font.file->data(), static_cast<FT_Long>(font.file->size()),
                           static_cast<FT_Long>(index), &font.face) != 0) {
        font.face = nullptr;
        return;
    }
    FT_Set_Pixel_Sizes(font.face, 0, pixels);
    ascent = std::max(ascent, static_cast<s32>(font.face->size->metrics.ascender >> 6));
    descent = std::max(descent, static_cast<s32>(-font.face->size->metrics.descender >> 6));
}

FT_GlyphSlot SplashText::Glyph(char32_t character, bool render) {
    for (const Font& font : fonts) {
        if (font.face == nullptr) {
            continue;
        }
        const FT_UInt glyph = FT_Get_Char_Index(font.face, static_cast<FT_ULong>(character));
        if (glyph != 0 &&
            FT_Load_Glyph(font.face, glyph, render ? FT_LOAD_RENDER : FT_LOAD_DEFAULT) == 0) {
            return font.face->glyph;
        }
    }
    return nullptr;
}

s32 SplashText::Advance(std::u32string_view text) {
    s32 width = 0;
    for (const char32_t character : text) {
        if (const FT_GlyphSlot glyph = Glyph(character, false); glyph != nullptr) {
            width += static_cast<s32>(glyph->advance.x >> 6);
        }
    }
    return width;
}

u32 SplashText::Width(std::string_view text) {
    const s32 width = Advance(Characters(text));
    return width != 0 ? static_cast<u32>(width + 2 * rim_radius) : 0;
}

u32 SplashText::Height() const {
    return static_cast<u32>(ascent + descent + 2 * rim_radius);
}

void SplashText::Draw(std::string_view text, u32 box_width, std::vector<u8>& letters,
                      std::vector<u8>& rim) {
    const std::u32string characters = Characters(text);
    const s32 width = static_cast<s32>(box_width);
    const s32 height = static_cast<s32>(Height());
    const size_t count = static_cast<size_t>(width) * height;
    const auto at = [width](s32 x, s32 y) { return static_cast<size_t>(y) * width + x; };
    letters.assign(count, 0);
    s32 pen = (width - Advance(characters)) / 2;
    for (const char32_t character : characters) {
        const FT_GlyphSlot glyph = Glyph(character, true);
        if (glyph == nullptr) {
            continue;
        }
        const FT_Bitmap& bitmap = glyph->bitmap;
        for (s32 row = 0; row < static_cast<s32>(bitmap.rows); row++) {
            const s32 y = rim_radius + ascent - glyph->bitmap_top + row;
            for (s32 column = 0; column < static_cast<s32>(bitmap.width); column++) {
                const s32 x = pen + glyph->bitmap_left + column;
                if (x >= 0 && x < width && y >= 0 && y < height) {
                    u8& covered = letters[at(x, y)];
                    covered = std::max(covered, bitmap.buffer[row * bitmap.pitch + column]);
                }
            }
        }
        pen += static_cast<s32>(glyph->advance.x >> 6);
    }
    // The rim is the letters grown by its radius along the rows, then along the columns.
    std::vector<u8> rows(count, 0);
    rim.assign(count, 0);
    for (s32 y = 0; y < height; y++) {
        for (s32 x = 0; x < width; x++) {
            for (s32 from = std::max(x - rim_radius, 0);
                 from <= std::min(x + rim_radius, width - 1); from++) {
                rows[at(x, y)] = std::max(rows[at(x, y)], letters[at(from, y)]);
            }
        }
    }
    for (s32 y = 0; y < height; y++) {
        for (s32 x = 0; x < width; x++) {
            for (s32 from = std::max(y - rim_radius, 0);
                 from <= std::min(y + rim_radius, height - 1); from++) {
                rim[at(x, y)] = std::max(rim[at(x, y)], rows[at(x, from)]);
            }
        }
    }
}

} // namespace GrrPort
