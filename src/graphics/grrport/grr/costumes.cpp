// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <span>
#include <string>
#include <string_view>

#include "common/logging/log.h"
#include "core/game_check/game_patches.h"
#include "graphics/grrport/grr/costumes.h"
#include "graphics/grrport/grr/scripts.h"
#include "graphics/grrport/hooks.h"

namespace GrrPort::Grr::Costumes {

namespace {

// home.lua tells the wardrobe which outfits are unlocked, then opens it.
constexpr std::string_view OpenWardrobe = "UI:initCostumeScene()";

// The switches in the patch file's entries without bytes, in the wardrobe's order after Kat's own
// clothes.
constexpr std::string_view All = "Unlock All Costumes";
constexpr std::array<std::string_view, 4> Outfits{"Unlock School Uniform", "Unlock Maid Outfit",
                                                  "Unlock Catsuit", "Unlock Military Uniform"};

// The switches that give Kat's own clothes another character's model. Its skeleton must have
// the bones all of her outfits share, or her kicks crash the game, as with Yunica's.
struct Look {
    std::string_view name;
    const char* normal;
    // While she shifts gravity. Only Raven has one of her own.
    const char* glowing;
};
constexpr std::array<Look, 2> Looks{{
    {"Play as Queen Alua", "kit13_base", "kit13_base"},
    {"Play as Raven", "cro01_base", "cro02_base"},
}};
const Look* g_look{};

// The game's parameters are one tree of data sheets, read from this file once.
constexpr std::string_view Parameters = "/Game/Param/globals.evs";

// Loads a data sheet file by name; gives its handle.
constexpr Hooks::Entry LoadSheet{0x548580, 6, Hooks::FramePrologue};
// The top sheet of a handle.
constexpr u64 TopSheet = 0x548540;

struct Sheet;

// A sheet's row holds fields, or one sheet's holder in the top sheet.
struct Field {
    const char* name;
    u32 name_hash;
    u32 type;
    union {
        const char* text;
        Sheet* sheet;
    };
};
static_assert(sizeof(Field) == 0x18);

struct Row {
    const char* name;
    u32 name_hash;
    u32 fields;
    Field* field;
};

struct Sheet {
    u64 unknown;
    const char* name;
    u64 name_hash;
    const char* type;
    u32 type_hash;
    s32 rows;
    void* index;
    Row** row;
};
static_assert(sizeof(Sheet) == 0x38);

using TopSheetFunction = Sheet* PS4_SYSV_ABI (*)(u64 handle);
TopSheetFunction g_top_sheet{};

Row* FindRow(const Sheet* sheet, std::string_view name) {
    for (s32 i = 0; sheet != nullptr && i < sheet->rows; ++i) {
        if (name == sheet->row[i]->name) {
            return sheet->row[i];
        }
    }
    return nullptr;
}

Field* FindField(const Row* row, std::string_view name) {
    for (Field& field : row != nullptr ? std::span(row->field, row->fields) : std::span<Field>()) {
        if (name == field.name) {
            return &field;
        }
    }
    return nullptr;
}

const Sheet* SheetOf(const Field* field) {
    return field != nullptr ? field->sheet : nullptr;
}

void PS4_SYSV_ABI OnLoadSheet(u32, const Hooks::Arguments* arguments, u64 handle) {
    const char* file = reinterpret_cast<const char*>(arguments->rdi);
    if (file == nullptr || Parameters != file) {
        return;
    }
    const Row* characters = FindRow(g_top_sheet(handle), "character");
    const Sheet* sheet =
        characters != nullptr ? reinterpret_cast<Sheet* const*>(characters->field)[2] : nullptr;
    // Every character's row names the one sheet of all outfits.
    const Row* outfit = FindRow(SheetOf(FindField(FindRow(sheet, "kit"), "asset")), "kit");
    Field* skeleton = FindField(outfit, "rig");
    const Sheet* models = SheetOf(FindField(outfit, "model"));
    Field* normal = FindField(FindRow(models, "normal"), "filename");
    Field* glowing = FindField(FindRow(models, "super"), "filename");
    if (skeleton == nullptr || normal == nullptr || glowing == nullptr) {
        LOG_ERROR(Render_Vulkan, "GRRport: Kat's outfit is not where it is expected");
        return;
    }
    skeleton->text = normal->text = g_look->normal;
    glowing->text = g_look->glowing;
}

} // namespace

void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    const auto look = std::ranges::find_if(
        Looks, [](const Look& each) { return GamePatches::IsEnabled(each.name, "", false); });
    if (look != Looks.end()) {
        g_look = &*look;
        g_top_sheet = reinterpret_cast<TopSheetFunction>(module_base + TopSheet - Hooks::CodeBase);
        if (Hooks::ObserveReturn(module_base, LoadSheet, c, capacity, &OnLoadSheet, 0) !=
            Hooks::Result::Hooked) {
            LOG_ERROR(Render_Vulkan, "GRRport: the parameters' loader is not the expected code");
        }
    }
    static std::string open;
    const bool all = GamePatches::IsEnabled(All, "", false);
    for (size_t i = 0; i < Outfits.size(); ++i) {
        if (all || GamePatches::IsEnabled(Outfits[i], "", false)) {
            open += "UI:setCostumeInfo(" + std::to_string(i + 1) + ", true) ";
        }
    }
    if (!open.empty()) {
        open += OpenWardrobe;
        Scripts::Change("/event/home.lua", {{OpenWardrobe, open}});
    }
}

} // namespace GrrPort::Grr::Costumes
