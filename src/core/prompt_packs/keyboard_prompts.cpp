// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstring>
#include <optional>
#include <set>
#include <string_view>

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#include FT_TRUETYPE_TABLES_H
#include <nlohmann/json.hpp>

#include "common/logging/log.h"
#include "common/string_util.h"
#include "core/prompt_packs/keyboard_prompts.h"
#include "core/prompt_packs/keyboard_symbols.h"

namespace PromptPacks::Keyboard {
namespace {

// A button with no key bound.
const Label Dash{{}, "minus"};

constexpr FT_Int32 LoadFlags = FT_LOAD_NO_SCALE | FT_LOAD_NO_BITMAP | FT_LOAD_NO_HINTING;

u32 ReadBe(const u8* bytes, u32 count) {
    u32 value = 0;
    for (u32 i = 0; i < count; ++i) {
        value = value << 8 | bytes[i];
    }
    return value;
}

void WriteBe(u8* bytes, u32 count, u32 value) {
    for (u32 i = count; i-- > 0; value >>= 8) {
        bytes[i] = static_cast<u8>(value);
    }
}

void AppendBe(std::vector<u8>& bytes, u32 count, u32 value) {
    bytes.resize(bytes.size() + count);
    WriteBe(bytes.data() + bytes.size() - count, count, value);
}

// ------------------------------------------------------------------------------------ outlines
struct Contour {
    std::vector<FT_Vector> points;
    std::vector<unsigned char> tags;
};

// Outer contours run clockwise with y up, as TrueType wants them.
using Shape = std::vector<Contour>;

void AppendOutline(Shape& shape, const FT_Outline& outline) {
    int first = 0;
    for (int i = 0; i < outline.n_contours; ++i) {
        const int end = outline.contours[i] + 1;
        shape.push_back({{outline.points + first, outline.points + end},
                         {outline.tags + first, outline.tags + end}});
        first = end;
    }
}

// The opposite winding cuts a shape out of the one around it.
void Reverse(Shape& shape) {
    for (Contour& contour : shape) {
        std::ranges::reverse(contour.points);
        std::ranges::reverse(contour.tags);
    }
}

FT_BBox Bounds(const Shape& shape) {
    FT_BBox box{LONG_MAX, LONG_MAX, LONG_MIN, LONG_MIN};
    for (const Contour& contour : shape) {
        for (const FT_Vector& point : contour.points) {
            box.xMin = std::min(box.xMin, point.x);
            box.xMax = std::max(box.xMax, point.x);
            box.yMin = std::min(box.yMin, point.y);
            box.yMax = std::max(box.yMax, point.y);
        }
    }
    return box;
}

void Transform(Shape& shape, float scale_x, float scale_y, float move_x, float move_y) {
    for (Contour& contour : shape) {
        for (FT_Vector& point : contour.points) {
            point.x = static_cast<FT_Pos>(std::lround(point.x * scale_x + move_x));
            point.y = static_cast<FT_Pos>(std::lround(point.y * scale_y + move_y));
        }
    }
}

class Font {
public:
    explicit Font(std::span<const u8> file) {
        if (FT_Init_FreeType(&library) != 0) {
            library = nullptr;
        } else if (FT_New_Memory_Face(library, file.data(), static_cast<FT_Long>(file.size()), 0,
                                      &face) != 0) {
            face = nullptr;
        }
    }

    ~Font() {
        if (face != nullptr) {
            FT_Done_Face(face);
        }
        if (library != nullptr) {
            FT_Done_FreeType(library);
        }
    }

    Font(const Font&) = delete;
    Font& operator=(const Font&) = delete;

    FT_Library library{};
    FT_Face face{};
};

// What a slot shows: its own key, else the one bound to its button.
Label LabelOf(const nlohmann::json& slot, const std::map<std::string, Label>& labels) {
    if (const auto key = slot.find("key"); key != slot.end()) {
        return {key->value("text", ""), key->value("symbol", "")};
    }
    const auto found = labels.find(slot.at("button").get<std::string>());
    return found != labels.end() ? found->second : Dash;
}

bool IsMouse(const Label& label) {
    static constexpr std::array<std::string_view, 10> Names{
        "mouse",      "lmb",        "rmb",         "mmb",        "wheel_up",
        "wheel_down", "wheel_left", "wheel_right", "mouse_back", "mouse_forward"};
    return std::ranges::find(Names, label.symbol) != Names.end();
}

// The label around (0, 0) with cap height cap, at most max_width wide.
Shape TraceSymbol(std::string_view name, float cap, float max_width) {
    const auto symbol = std::ranges::find(Symbols, name, &Symbol::name);
    if (symbol == Symbols.end()) {
        return {};
    }
    Shape shape;
    size_t first = 0;
    for (const size_t end : symbol->contour_ends) {
        Contour contour;
        for (size_t i = first; i < end; ++i) {
            contour.points.push_back({symbol->points[i * 2], symbol->points[i * 2 + 1]});
        }
        contour.tags.assign(contour.points.size(), FT_CURVE_TAG_ON);
        shape.push_back(std::move(contour));
        first = end;
    }
    Reverse(shape);
    const FT_BBox box = Bounds(shape);
    const float scale = std::min(cap * symbol->height / static_cast<float>(box.yMax - box.yMin),
                                 std::min(cap * symbol->width, max_width) /
                                     static_cast<float>(box.xMax - box.xMin));
    Transform(shape, scale, scale, -static_cast<float>(box.xMin + box.xMax) / 2 * scale,
              -static_cast<float>(box.yMin + box.yMax) / 2 * scale);
    return shape;
}

Shape TraceText(const Font& font, std::string_view text, float cap, float max_width) {
    const auto* os2 = static_cast<const TT_OS2*>(FT_Get_Sfnt_Table(font.face, FT_SFNT_OS2));
    float cap_units =
        os2 != nullptr && os2->sCapHeight > 0 ? os2->sCapHeight : font.face->units_per_EM * 0.7f;
    // The game has DIN Round in its regular weight only, too thin at the size of a prompt.
    const FT_Pos bolder = std::lround(cap_units * 0.075f);
    cap_units += static_cast<float>(bolder);
    Shape shape;
    FT_Pos pen = 0;
    for (const char c : text) {
        if (FT_Load_Char(font.face, static_cast<unsigned char>(c), LoadFlags) != 0) {
            continue;
        }
        FT_Outline& outline = font.face->glyph->outline;
        FT_Outline_Embolden(&outline, bolder);
        FT_Outline_Translate(&outline, pen, 0);
        AppendOutline(shape, outline);
        pen += font.face->glyph->advance.x + bolder;
    }
    if (shape.empty()) {
        return shape;
    }
    const FT_BBox box = Bounds(shape);
    const float width = static_cast<float>(box.xMax - box.xMin);
    float scale = cap / cap_units;
    float condense = 1.0f;
    if (width * scale > max_width) {
        condense = std::max(0.78f, max_width / (width * scale));
        scale = std::min(scale, max_width / (width * condense));
    }
    // Punctuation sits on its own ink box; names sit on the cap height.
    const bool punctuation = text.size() == 1 && !std::isalnum(static_cast<unsigned char>(text[0]));
    const float middle =
        punctuation ? static_cast<float>(box.yMin + box.yMax) / 2.0f : cap_units / 2.0f;
    Transform(shape, scale * condense, scale,
              -static_cast<float>(box.xMin + box.xMax) / 2 * scale * condense, -middle * scale);
    return shape;
}

Shape Trace(const Font& font, const Label& label, float cap, float max_width) {
    return label.symbol.empty() ? TraceText(font, label.text, cap, max_width)
                                : TraceSymbol(label.symbol, cap, max_width);
}

// ------------------------------------------------------------------------------------ textures
// The game's UI textures all share one format: RGBA8 sRGB as BGRA, one mip, 1D thin micro tiles.
constexpr u32 GnfHeader = 0x100;
constexpr u32 GnfFormat = 0x24A00008;
constexpr u32 GnfLayout = 0x94D00F2E;

struct Canvas {
    u8* texels;
    u32 width;
    u32 height;
    u32 pitch;
    std::array<float, 3> bgr;
};

void PaintSpans(int y, int count, const FT_Span* spans, void* user) {
    const Canvas& canvas = *static_cast<Canvas*>(user);
    const u32 row = canvas.height - 1 - static_cast<u32>(y);
    for (int i = 0; i < count; ++i) {
        const float a = spans[i].coverage / 255.0f;
        for (u32 x = spans[i].x, end = x + spans[i].len; x < end; ++x) {
            // 8x8 tiles in rows, and inside a tile the bits x0, y0, x1, y1, x2, y2.
            u32 index = (row / 8 * (canvas.pitch / 8) + x / 8) * 64;
            for (u32 bit = 0; bit < 3; ++bit) {
                index |= (x >> bit & 1) << (bit * 2) | (row >> bit & 1) << (bit * 2 + 1);
            }
            u8* texel = canvas.texels + static_cast<size_t>(index) * 4;
            const float below = texel[3] / 255.0f * (1 - a);
            const float alpha = a + below;
            for (u32 c = 0; c < 3 && alpha > 0; ++c) {
                texel[c] =
                    static_cast<u8>(std::lround((canvas.bgr[c] * a + texel[c] * below) / alpha));
            }
            texel[3] = static_cast<u8>(std::lround(alpha * 255));
        }
    }
}

bool PaintLabel(const Font& font, const Label& label, const nlohmann::json& slot,
                std::vector<u8>& member) {
    const size_t offset = slot.at("offset").get<size_t>();
    std::array<u32, 8> words;
    if (offset + GnfHeader > member.size()) {
        return false;
    }
    u8* const gnf = member.data() + offset;
    std::memcpy(words.data(), gnf + 0x10, sizeof(words));
    Canvas canvas{gnf + GnfHeader, (words[2] & 0x3FFF) + 1, (words[2] >> 14 & 0x3FFF) + 1,
                  (words[4] >> 13 & 0x3FFF) + 1};
    if (std::memcmp(gnf, "GNF ", 4) != 0 || words[1] != GnfFormat || words[3] != GnfLayout ||
        canvas.pitch % 8 != 0 || canvas.pitch < canvas.width ||
        offset + GnfHeader + static_cast<size_t>(canvas.pitch) * ((canvas.height + 7) & ~7u) * 4 >
            member.size()) {
        return false;
    }
    const auto& rgb = slot.at("rgb");
    canvas.bgr = {rgb.at(2).get<float>(), rgb.at(1).get<float>(), rgb.at(0).get<float>()};
    const auto& center = slot.at("center");
    // FreeType's rasterizer counts in 64ths of a pixel, y up.
    Shape shape = Trace(font, label, slot.at("cap").get<float>() * 64,
                        slot.at("max_width").get<float>() * 64);
    Transform(shape, 1, 1, center.at(0).get<float>() * 64,
              (static_cast<float>(canvas.height) - center.at(1).get<float>()) * 64);
    Contour all;
    std::vector<unsigned short> ends;
    for (const Contour& contour : shape) {
        all.points.insert(all.points.end(), contour.points.begin(), contour.points.end());
        all.tags.insert(all.tags.end(), contour.tags.begin(), contour.tags.end());
        ends.push_back(static_cast<unsigned short>(all.points.size() - 1));
    }
    FT_Outline outline{};
    outline.n_contours = static_cast<decltype(outline.n_contours)>(ends.size());
    outline.n_points = static_cast<decltype(outline.n_points)>(all.points.size());
    outline.points = all.points.data();
    outline.tags = all.tags.data();
    outline.contours = ends.data();
    FT_Raster_Params params{};
    params.flags = FT_RASTER_FLAG_AA | FT_RASTER_FLAG_DIRECT | FT_RASTER_FLAG_CLIP;
    params.gray_spans = &PaintSpans;
    params.user = &canvas;
    params.clip_box = {0, 0, static_cast<FT_Pos>(canvas.width), static_cast<FT_Pos>(canvas.height)};
    return FT_Outline_Render(font.library, &outline, &params) == 0;
}

// Copies the texture at offset in from over the same texture in to. False when they differ in size.
bool CopyTexture(const std::vector<u8>& from, std::vector<u8>& to, size_t offset) {
    if (offset + GnfHeader > from.size() || offset + GnfHeader > to.size() ||
        std::memcmp(from.data() + offset + 0x18, to.data() + offset + 0x18, 12) != 0) {
        return false;
    }
    u32 size;
    std::memcpy(&size, from.data() + offset + 12, sizeof(size));
    if (size > from.size() - offset || size > to.size() - offset) {
        return false;
    }
    std::memcpy(to.data() + offset, from.data() + offset, size);
    return true;
}

// ---------------------------------------------------------------------------------------- font
// A glyph record of the glyf table, with every coordinate in two bytes.
std::vector<u8> GlyphRecord(const Shape& shape) {
    const FT_BBox box = Bounds(shape);
    std::vector<u8> record;
    AppendBe(record, 2, static_cast<u32>(shape.size()));
    for (const FT_Pos bound : {box.xMin, box.yMin, box.xMax, box.yMax}) {
        AppendBe(record, 2, static_cast<u32>(bound));
    }
    u32 points = 0;
    for (const Contour& contour : shape) {
        points += static_cast<u32>(contour.points.size());
        AppendBe(record, 2, points - 1);
    }
    AppendBe(record, 2, 0); // No instructions.
    for (const Contour& contour : shape) {
        for (const unsigned char tag : contour.tags) {
            record.push_back(FT_CURVE_TAG(tag) == FT_CURVE_TAG_ON ? 1 : 0);
        }
    }
    for (const auto axis : {&FT_Vector::x, &FT_Vector::y}) {
        FT_Pos last = 0;
        for (const Contour& contour : shape) {
            for (const FT_Vector& point : contour.points) {
                AppendBe(record, 2, static_cast<u32>(point.*axis - last));
                last = point.*axis;
            }
        }
    }
    record.resize((record.size() + 3) & ~size_t{3});
    return record;
}

u32 Checksum(std::span<const u8> bytes) {
    u32 sum = 0;
    for (size_t i = 0; i < bytes.size(); i += 4) {
        const u32 count = static_cast<u32>(std::min<size_t>(4, bytes.size() - i));
        sum += ReadBe(bytes.data() + i, count) << (8 * (4 - count));
    }
    return sum;
}

// Puts other shapes in a TrueType font's glyphs, by glyph index, and gives those in widths the
// width of another.
bool ReplaceGlyphs(std::vector<u8>& font, const std::map<FT_UInt, Shape>& shapes,
                   const std::map<FT_UInt, FT_UInt>& widths) {
    struct Table {
        u32 tag;
        std::vector<u8> bytes;
    };
    std::vector<Table> tables;
    const u32 count = ReadBe(font.data() + 4, 2);
    for (u32 i = 0; i < count; ++i) {
        const u8* const entry = font.data() + 12 + i * 16;
        const u8* const start = font.data() + ReadBe(entry + 8, 4);
        tables.push_back({ReadBe(entry, 4), {start, start + ReadBe(entry + 12, 4)}});
    }
    const auto table = [&](std::string_view tag) -> std::vector<u8>& {
        return std::ranges::find(tables, ReadBe(reinterpret_cast<const u8*>(tag.data()), 4),
                                 &Table::tag)
            ->bytes;
    };
    std::vector<u8>& head = table("head");
    std::vector<u8>& maxp = table("maxp");
    std::vector<u8>& hmtx = table("hmtx");
    std::vector<u8>& loca = table("loca");
    std::vector<u8>& glyf = table("glyf");
    const u32 wide_metrics = ReadBe(table("hhea").data() + 34, 2);
    if (ReadBe(head.data() + 50, 2) != 0) {
        return false; // Long glyph offsets: not the game's font.
    }
    std::vector<u8> records;
    std::vector<u8> offsets;
    u32 most_points = ReadBe(maxp.data() + 6, 2);
    u32 most_contours = ReadBe(maxp.data() + 8, 2);
    for (u32 glyph = 0; glyph < ReadBe(maxp.data() + 4, 2); ++glyph) {
        AppendBe(offsets, 2, static_cast<u32>(records.size() / 2));
        const auto shape = shapes.find(glyph);
        if (shape == shapes.end()) {
            records.insert(records.end(), glyf.data() + ReadBe(loca.data() + glyph * 2, 2) * 2,
                           glyf.data() + ReadBe(loca.data() + glyph * 2 + 2, 2) * 2);
            continue;
        }
        const std::vector<u8> record = GlyphRecord(shape->second);
        records.insert(records.end(), record.begin(), record.end());
        u32 points = 0;
        for (const Contour& contour : shape->second) {
            points += static_cast<u32>(contour.points.size());
        }
        most_points = std::max(most_points, points);
        most_contours = std::max(most_contours, static_cast<u32>(shape->second.size()));
        if (glyph >= wide_metrics) {
            return false;
        }
        WriteBe(hmtx.data() + glyph * 4 + 2, 2, static_cast<u32>(Bounds(shape->second).xMin));
    }
    for (const auto& [glyph, from] : widths) {
        if (glyph >= wide_metrics || from >= wide_metrics) {
            return false;
        }
        WriteBe(hmtx.data() + glyph * 4, 2, ReadBe(hmtx.data() + from * 4, 2));
    }
    AppendBe(offsets, 2, static_cast<u32>(records.size() / 2));
    glyf = std::move(records);
    loca = std::move(offsets);
    WriteBe(maxp.data() + 6, 2, most_points);
    WriteBe(maxp.data() + 8, 2, most_contours);
    WriteBe(head.data() + 8, 4, 0);

    std::vector<u8> file(font.begin(), font.begin() + 12 + count * 16);
    for (u32 i = 0; i < count; ++i) {
        const std::vector<u8>& bytes = tables[i].bytes;
        u8* const entry = file.data() + 12 + i * 16;
        WriteBe(entry + 4, 4, Checksum(bytes));
        WriteBe(entry + 8, 4, static_cast<u32>(file.size()));
        WriteBe(entry + 12, 4, static_cast<u32>(bytes.size()));
        file.insert(file.end(), bytes.begin(), bytes.end());
        file.resize((file.size() + 3) & ~size_t{3});
    }
    const u32 adjustment = 0xB1B0AFBA - Checksum(file);
    for (u32 i = 0; i < count; ++i) {
        if (tables[i].tag == 0x68656164) { // head
            WriteBe(file.data() + ReadBe(file.data() + 12 + i * 16 + 8, 4) + 8, 4, adjustment);
        }
    }
    // An archive member keeps its count of 64 KiB blocks, and the game's font has one.
    if (file.size() > 0x10000) {
        return false;
    }
    font = std::move(file);
    return true;
}

// Cuts each label out of its glyph's key cap. A mouse stands on its own, without a key cap. For a
// pad only its changed buttons' glyphs change, and blank has the key caps.
bool ComposeFont(const Font& names, const std::vector<const nlohmann::json*>& slots,
                 const std::map<std::string, Label>& labels, std::vector<u8>& member,
                 const PadChanges* pad, std::span<const u8> blank) {
    const Font font{member};
    const Font keys{blank};
    if (font.face == nullptr || keys.face == nullptr) {
        return false;
    }
    const auto glyph_of = [&](const nlohmann::json& slot) {
        return FT_Get_Char_Index(font.face,
                                 static_cast<u8>(slot.at("glyph").get<std::string>()[0]));
    };
    std::map<FT_UInt, Shape> shapes;
    std::map<FT_UInt, FT_UInt> widths;
    for (const nlohmann::json* slot : slots) {
        const std::string button = slot->at("button").get<std::string>();
        const FT_UInt glyph = glyph_of(*slot);
        if (glyph == 0) {
            return false;
        }
        if (pad != nullptr) {
            const auto shown = pad->shown.find(button);
            if (shown == pad->shown.end()) {
                continue;
            }
            const auto source = std::ranges::find_if(slots, [&](const nlohmann::json* other) {
                return other->at("button").get<std::string>() == shown->second;
            });
            if (source != slots.end()) {
                if (FT_Load_Glyph(font.face, glyph_of(**source), LoadFlags) != 0) {
                    return false;
                }
                AppendOutline(shapes[glyph], font.face->glyph->outline);
                continue;
            }
        }
        const std::string cap = slot->value("from", slot->at("glyph").get<std::string>());
        const FT_UInt key_glyph = FT_Get_Char_Index(keys.face, static_cast<u8>(cap[0]));
        if (key_glyph == 0 || FT_Load_Glyph(keys.face, key_glyph, LoadFlags) != 0) {
            return false;
        }
        if (slot->contains("from")) {
            widths[glyph] = key_glyph;
        }
        const Label label = LabelOf(*slot, labels);
        Shape shape;
        AppendOutline(shape, keys.face->glyph->outline);
        const FT_BBox key = Bounds(shape);
        const float height = static_cast<float>(key.yMax - key.yMin);
        Shape cut = IsMouse(label) ? Trace(names, label, height / 1.45f, height)
                                   : Trace(names, label, slot->at("cap").get<float>(),
                                           slot->at("max_width").get<float>());
        Transform(cut, 1, 1, static_cast<float>(key.xMin + key.xMax) / 2,
                  static_cast<float>(key.yMin + key.yMax) / 2);
        if (IsMouse(label)) {
            shape.clear();
        } else {
            Reverse(cut);
        }
        shape.insert(shape.end(), cut.begin(), cut.end());
        shapes[glyph] = std::move(shape);
    }
    return ReplaceGlyphs(member, shapes, widths);
}

} // namespace

bool Compose(const nlohmann::json& slots, std::span<const u8> font,
             const std::map<std::string, Label>& labels, Members& members, const PadChanges* pad) {
    const Font names{font};
    if (names.face == nullptr) {
        LOG_ERROR(Loader, "Prompt packs: the keyboard prompts' font did not load");
        return false;
    }
    try {
        // The textures a pad's changed buttons are on, by member and offset.
        std::set<std::pair<Members::key_type, size_t>> textures;
        for (const nlohmann::json& slot : slots) {
            if (pad == nullptr || slot.contains("glyph") ||
                !pad->shown.contains(slot.at("button").get<std::string>())) {
                continue;
            }
            const Members::key_type key{Common::ToLower(slot.at("archive").get<std::string>()),
                                        Common::ToLower(slot.at("member").get<std::string>())};
            const size_t offset = slot.at("offset").get<size_t>();
            if (textures.emplace(key, offset).second &&
                !CopyTexture(pad->blank.at(key), members.at(key), offset)) {
                LOG_ERROR(Loader, "Prompt packs: {} is not the size of its blank texture",
                          key.second);
                return false;
            }
        }
        std::map<Members::key_type, std::vector<const nlohmann::json*>> glyphs;
        for (const nlohmann::json& slot : slots) {
            const std::pair key{Common::ToLower(slot.at("archive").get<std::string>()),
                                Common::ToLower(slot.at("member").get<std::string>())};
            if (slot.contains("glyph")) {
                glyphs[key].push_back(&slot);
                continue;
            }
            if (pad != nullptr && !textures.contains({key, slot.at("offset").get<size_t>()})) {
                continue;
            }
            // With a pad's prompts the menu follows its bindings.
            nlohmann::json bound = slot;
            if (pad != nullptr) {
                bound.erase("key");
            }
            if (!PaintLabel(names, LabelOf(bound, labels), slot, members.at(key))) {
                LOG_ERROR(Loader, "Prompt packs: no key can be drawn on {}", key.second);
                return false;
            }
        }
        for (const auto& [key, keys] : glyphs) {
            std::vector<u8>& member = members.at(key);
            if (!ComposeFont(names, keys, labels, member, pad,
                             pad != nullptr ? pad->blank.at(key) : member)) {
                LOG_ERROR(Loader, "Prompt packs: no key can be drawn in {}", key.second);
                return false;
            }
        }
        if (pad != nullptr) {
            LOG_INFO(Loader, "Prompt packs: {} pad buttons show their bindings", pad->shown.size());
        } else {
            LOG_INFO(Loader, "Prompt packs: drew {} keyboard prompts", slots.size());
        }
    } catch (const std::exception& e) { // Damaged slots.
        LOG_ERROR(Loader, "Prompt packs: the keyboard slots are missing or damaged: {}", e.what());
        return false;
    }
    return true;
}

} // namespace PromptPacks::Keyboard
