// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>
#include <fmt/format.h>

#include "common/logging/log.h"
#include "core/game_check/game_patches.h"
#include "core/recompiled/recompiled.h"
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

// The parts of a model that swing are named by its skeleton, and no list names Queen Alua's: her
// scarf and hair hung stiff. Her front hair has Kat's bones and her scarf has more of them.
// Cutscenes look for the name with _d first: there an empty list leaves her to their animations.
constexpr std::string_view SwingLists = "Ym_AssociateFile = {";
constexpr std::string_view AluaSwingLists =
    R"(Ym_AssociateFile = { kit13_base = {"Ym_Kit13", "/Game/Param/YureMono/Ym_Kit01.lua"}, )"
    R"(kit13_base_d = {"", "/Game/Param/YureMono/Ym_Kit01.lua"},)";
// Kat's parts, given to a function that makes Queen Alua's from them: the two scarves, longer and
// from their second bone as the first one is on her neck, and the front hair. Her scarves keep off
// her wide dress, which hangs on her legs, in the place of Kat's legs.
constexpr std::string_view KatParts = "Ym_Kit01 =";
constexpr std::string_view AluaParts =
    R"(local function WithAlua(kat) Ym_Kit13 = {{}, {}, unpack(kat, 12, 15)} )"
    R"(local body = {unpack(Ym_Kit01_Col_Scarf, 1, 5)} )"
    R"(for i, side in ipairs{"l", "r"} do local leg = "bn_" .. side .. "_" )"
    R"(table.insert(body, {Type = kYm_ColType_Cupsle, Rad = 0.17, Node0 = leg .. "thigh", )"
    R"(Pos0 = {0, 0, 0.12}, Node1 = leg .. "leg", Pos1 = {0, 0, 0}}) )"
    R"(table.insert(body, {Type = kYm_ColType_Cupsle, Rad = 0.26, Node0 = leg .. "leg", )"
    R"(Pos0 = {0, 0, 0}, Node1 = leg .. "foot", Pos1 = {0, 0, 0}}) end )"
    R"(for i, side in ipairs{"l", "r"} do local scarf = Ym_Kit13[i] )"
    R"(for key, value in pairs(kat[i]) do scarf[key] = value end scarf.Collision = body )"
    R"(for bone = 7, 15 do scarf[bone + 1] = {"bn_" .. side .. "_scarf" .. bone} end )"
    R"(scarf[17] = {"dm_" .. side .. "_scarf16"} table.remove(scarf, 1) end )"
    R"(return kat end Ym_Kit01 = WithAlua)";

// Writes a scarf's nodes into the skeleton as (scarf, bones): each bone's z toward the next one.
constexpr Hooks::Entry PlaceScarf{
    0x6a1590, 11, {0x55, 0x48, 0x89, 0xe5, 0x48, 0x81, 0xec, 0x10, 0x01, 0x00, 0x00}};
// The scarf's nodes, its flags, whose bit 0 says that a step placed the nodes, and each node's
// bone. Its root's flags, whose bit 3 keeps the skeleton as it is, and the root's owner.
constexpr u32 ScarfRoot = 0x20;
constexpr u32 ScarfFlags = 0x2c;
constexpr u32 ScarfNodes = 0x30;
constexpr u32 ScarfBones = 0x98;
constexpr u32 RootFlags = 0x30;
constexpr u32 RootOwner = 0x150;
// A bone's matrix: rows of 16 bytes for x, y, z, then its place.
constexpr u32 BoneStride = 0x40;
constexpr u32 BoneY = 0x10;
constexpr u32 BoneZ = 0x20;

// The game's hash of a name, FNV-1a.
constexpr u32 Hash(std::string_view name) {
    u32 hash = 0x811c9dc5;
    for (const char c : name) {
        hash = (hash ^ static_cast<u8>(c)) * 0x1000193;
    }
    return hash;
}

// Shifting fades the colour, outline and glow of six parts of Kat's shifting model, which the game
// knows by name. Raven's model has the same six under other names, so she got her look at once.
struct FadingPart {
    u32 values;
    std::string_view kat;
    std::string_view raven;
};
constexpr std::array FadingParts{FadingPart{7, "/kit_bodySG", "/cro_bodySG"},
                                 FadingPart{7, "/kit_upper_bodySG", "/cro_clothSG"},
                                 FadingPart{6, "/kit_mouthSG", "/cro_mouthSG"},
                                 FadingPart{7, "/kit_eyeSG", "/cro_eyeSG"},
                                 FadingPart{7, "/kit_hairSG", "/cro_hairSG"},
                                 FadingPart{1, "/kit_innerSG", "/cro_innerSG"}};
constexpr size_t FadingValues = 35;
// The part and the name of each value, then its normal and its shifted amount.
constexpr u64 FadingNames = 0x2308da0;
constexpr u64 Fades = 0x13c6750;
struct Fade {
    float normal;
    float shifted;
};
// The amounts of Raven's shifting model. Normally her hair's outline is as dark as the others.
constexpr std::array<float, FadingValues> RavenShifted{
    0.1f,    0.7f,   1.2f, 0.76f, 0.6156f, 0.671f, 1,       1,       4,       6,    0.76f, 0.6156f,
    0.671f,  1,      0.1f, 0.7f,  1.2f,    0.76f,  0.6156f, 0.671f,  0.1f,    0.7f, 1.2f,  0.76f,
    0.6156f, 0.671f, 1,    3,     2,       0,      0.8157f, 0.7529f, 0.8039f, 1,    1};
constexpr size_t HairOutline = 30;
constexpr size_t BodyGlow = 6;
// Makes the list of a model's values that change, as (list, model, names, count), and sets them.
constexpr Hooks::Entry ListValues{0x42ca10, 6, Hooks::FramePrologue};
constexpr Hooks::Entry SetValues{0x667170, 6, {0x41, 0x57, 0x41, 0x56, 0x41, 0x55}};

// The shades of her hair change as well, dark red to pale. They have no names, but the values a
// model is drawn with are a list that finds each by its place in the material.
struct Property {
    u32 unknown;
    u32 offset;
    u32 stride;
    u32 name;
};
struct ModelValue {
    ModelValue* next;
    const Property* property;
    u64 material;
    float value;
    float other;
};
static_assert(sizeof(ModelValue) == 0x20);
constexpr u32 ModelMaterials = 0x44;
constexpr u32 ModelValues = 0x178;
struct Shade {
    Property property;
    Fade fade;
};
constexpr std::array HairShades{
    Shade{{0, 0x78, 0xa8}, {0.3879f, 0.8038f}}, Shade{{0, 0x7c, 0xa8}, {0.1424f, 0.8964f}},
    Shade{{0, 0x80, 0xa8}, {0.1452f, 0.8943f}}, Shade{{0, 0x84, 0xa8}, {0, 0.3f}},
    Shade{{0, 0x88, 0xa8}, {0, 0.0703f}},       Shade{{0, 0x8c, 0xa8}, {0, 0.1254f}},
    Shade{{0, 0x90, 0xa8}, {0, 0.1865f}},       Shade{{0, 0x94, 0xa8}, {0.05f, 0.1f}},
    Shade{{0, 0xa0, 0xa8}, {0.003f, 0.1f}}};

// Kat's motions name the pictures of her face they show, and on Raven's model they painted Kat's
// eyes and mouth over hers. These are Raven's pictures for each of Kat's, by number: she has 17,
// drawn in another order, and none that look up or are worried or in pain without anger.
constexpr std::array<u8, 23> RavenEyes{1,  2, 3, 4,  5,  1, 2, 2, 3, 10, 11, 12,
                                       13, 8, 8, 14, 15, 2, 3, 1, 1, 1,  2};
constexpr std::array<u8, 23> RavenMouths{1,  2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12,
                                         13, 1, 6, 1, 1, 1, 1, 1, 1, 1,  1};
constexpr u32 EyeChannel = Hash("/eye");
constexpr u32 MouthChannel = Hash("/mouth");
constexpr u32 RavenFace = Hash("cro01_face_01");

// Ties a motion of materials to a player's model as (player, motion, pictures, first): once when
// the motion is added, and again when the player gets another model, as with Kat's outfits.
constexpr Hooks::Entry TieMotion{0x692d40, 6, Hooks::FramePrologue};
// The motion's tracks, and its pictures for each of their lists.
constexpr u32 MotionTracks = 0x10;
constexpr u32 MotionPictures = 0x40;
struct HeldList {
    s16 count;
    s16 track;
    s16 channel;
    u64* picture;
};
static_assert(sizeof(HeldList) == 0x10);
// Loads the pictures the tracks name as (pictures, 0, tracks, renamer), and frees them.
constexpr u64 LoadPictures = 0x690d80;
constexpr u64 FreePictures = 0x691220;
// The picture lists of the tracks, if any.
constexpr u64 PictureLists = 0x4655c0;
// The name of the picture that a model (its pointer's address) has itself in a channel.
constexpr u64 ModelPicture = 0x665940;

// Maps the bones of a model to those of another one, whose motions it plays, by their names, as
// (map, skeleton, the motions' skeleton). A bone without a match keeps its own place.
constexpr Hooks::Entry MapBones{0x761f00, 6, Hooks::FramePrologue};
// The place of a name in a skeleton, or -1.
constexpr u64 FindBone = 0x4655e0;
// A bone of Raven's hair that Kat lacks.
constexpr u32 RavenHair = Hash("bn_r_fr_hairC0");

struct BoneMap {
    s32 count;
    s16* bone;
};

// Each offset is from its own place. The names are in the order of the lists.
struct Lists {
    u32 magic;
    u32 count;
    u32 curves;
    u32 channels;
    u32 lists;
};
constexpr u32 ListsMagic = 0x47543031;
struct List {
    u32 count;
    u32 names;
};

struct Channel {
    u32 name;
    u64 slot;
};

// What a player moves of its model.
struct Channels {
    bool ready;
    u64 model;
    u64 materials;
    s32 count;
    const Channel* channel;
};
constexpr u32 PlayerChannels = 0xe8;

struct Pictures {
    s32 count = 0;
    u64* picture = nullptr;
};

// The game calls the third function of a renamer for each picture's name, list by list.
struct Renamer {
    const void* const* functions;
    std::vector<u32> names;
    size_t next = 0;
};

using LoadPicturesFunction = void PS4_SYSV_ABI (*)(Pictures* pictures, u64 container, u64 tracks,
                                                   Renamer* renamer);
using FreePicturesFunction = void PS4_SYSV_ABI (*)(Pictures* pictures);
using PictureListsFunction = const Lists* PS4_SYSV_ABI (*)(u64 tracks);
using FindBoneFunction = s32 PS4_SYSV_ABI (*)(u64 skeleton, u32 name);
using ModelPictureFunction = u32 PS4_SYSV_ABI (*)(const u64* model, u32 channel);
LoadPicturesFunction g_load_pictures{};
FreePicturesFunction g_free_pictures{};
PictureListsFunction g_picture_lists{};
FindBoneFunction g_find_bone{};
ModelPictureFunction g_model_picture{};
// The number of each of Kat's face pictures by its name. A second and a third drawing of a face
// have its number.
std::unordered_map<u32, u32> g_kat_faces;

using TopSheetFunction = Sheet* PS4_SYSV_ABI (*)(u64 handle);
TopSheetFunction g_top_sheet{};
u64 g_fading_names{};
Fade* g_fades{};
std::array<Fade, FadingValues> g_kat_fades;
std::array<ModelValue, HairShades.size()> g_hair_values;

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
    const Row* characters = FindRow(Core::Recompiled::Call(g_top_sheet, handle), "character");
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

template <typename T>
T Read(u64 address) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(T));
    return value;
}

// Queen Alua's right scarf has bones whose z points away from the next one, unlike her left scarf
// and both of Kat's: half a turn about x makes them fit.
void PS4_SYSV_ABI OnPlaceScarf(u32, const Hooks::Arguments* arguments, u64) {
    const u64 scarf = arguments->rdi;
    const u64 bones = arguments->rsi;
    const u64 root = Read<u64>(scarf + ScarfRoot);
    if (bones == 0 || (Read<u8>(scarf + ScarfFlags) & 1) == 0 ||
        (Read<u8>(root + RootFlags) & 8) != 0) {
        return;
    }
    const std::span nodes{Read<const s32*>(scarf + ScarfBones), Read<u32>(scarf + ScarfNodes)};
    const u64 skeleton = Read<u64>(Read<u64>(Read<u64>(root + RootOwner) + 0x10) + 0x18);
    const u64 names = skeleton + 0x20 + Read<u32>(skeleton + 0x20);
    if (nodes.empty() || Read<u32>(names + nodes.back() * sizeof(u32)) != Hash("dm_r_scarf16")) {
        return;
    }
    for (const s32 node : nodes) {
        for (const u32 row : {BoneY, BoneZ}) {
            float* const axis = reinterpret_cast<float*>(bones + node * BoneStride + row);
            std::transform(axis, axis + 3, axis, std::negate{});
        }
    }
}

bool IsRaven(u64 player) {
    const auto* channels = Read<const Channels*>(player + PlayerChannels);
    if (channels == nullptr || !channels->ready) {
        return false;
    }
    for (s32 i = 0; i < channels->count; ++i) {
        if (channels->channel[i].name == EyeChannel) {
            return Core::Recompiled::Call(g_model_picture, &channels->model, i) == RavenFace;
        }
    }
    return false;
}

template <typename T>
const T* Follow(const u32& offset) {
    return reinterpret_cast<const T*>(reinterpret_cast<const u8*>(&offset) + offset);
}

u32 RavenPicture(u32 channel, u32 name) {
    const auto face = g_kat_faces.find(name);
    if (face == g_kat_faces.end() || (channel != EyeChannel && channel != MouthChannel)) {
        return name;
    }
    const auto& faces = channel == EyeChannel ? RavenEyes : RavenMouths;
    return Hash(fmt::format("cro01_face_{:02}", faces[face->second - 1]));
}

u32 PS4_SYSV_ABI Rename(Renamer* renamer, u32) {
    return renamer->names[renamer->next++];
}

// A held picture starts with its name.
u32 NameOf(u64 picture) {
    return picture != 0 ? Read<u32>(picture) : 0;
}

// Gives Raven's model her own pictures, and Kat's model hers back.
void PS4_SYSV_ABI OnTieMotion(u32, const Hooks::Arguments* arguments, u64) {
    const u64 motion = arguments->rsi;
    const u64 tracks = Read<u64>(motion + MotionTracks);
    const Lists* lists = Core::Recompiled::Call(g_picture_lists, tracks);
    if (lists == nullptr || lists->magic != ListsMagic) {
        return;
    }
    const bool raven = IsRaven(arguments->rdi);
    static const std::array<const void*, 3> Functions{nullptr, nullptr,
                                                      reinterpret_cast<const void*>(&Rename)};
    Renamer renamer{Functions.data()};
    // Each picture's place where it is the other one's, else null.
    std::vector<u64*> wrong;
    for (u32 i = 0; i < lists->count; ++i) {
        const List& list = Follow<List>(lists->lists)[i];
        const u32 channel = Follow<u32>(lists->channels)[i];
        u64* held = Read<const HeldList*>(motion + MotionPictures)[i].picture;
        for (const u32 name : std::span{Follow<u32>(list.names), list.count}) {
            const u32 ravens = RavenPicture(channel, name);
            const bool swap = ravens != name && (NameOf(*held) == ravens) != raven;
            wrong.push_back(swap ? held : nullptr);
            renamer.names.push_back(raven ? ravens : name);
            ++held;
        }
    }
    if (std::ranges::all_of(wrong, [](const u64* place) { return place == nullptr; })) {
        return;
    }
    Pictures own;
    Core::Recompiled::Call(g_load_pictures, &own, 0, tracks, &renamer);
    for (size_t i = 0; i < wrong.size(); ++i) {
        if (wrong[i] != nullptr) {
            std::swap(*wrong[i], own.picture[i]);
        }
    }
    Core::Recompiled::Call(g_free_pictures, &own);
}

// Raven's fringe has the names of Kat's but grows elsewhere, up to 10 cm away: Kat's motions
// pulled it up her forehead.
void PS4_SYSV_ABI OnMapBones(u32, const Hooks::Arguments* arguments, u64) {
    const auto* map = reinterpret_cast<const BoneMap*>(arguments->rdi);
    const u64 skeleton = arguments->rsi;
    const u64 source = arguments->rdx;
    if (skeleton == 0 || source == 0 || map->bone == nullptr ||
        Core::Recompiled::Call(g_find_bone, skeleton, RavenHair) < 0 ||
        Core::Recompiled::Call(g_find_bone, source, RavenHair) >= 0) {
        return;
    }
    for (const char side : {'l', 'r'}) {
        for (const char lock : {'A', 'B'}) {
            for (u32 joint = 0; joint < 4; ++joint) {
                const s32 bone = Core::Recompiled::Call(
                    g_find_bone, skeleton,
                    Hash(fmt::format("bn_{}_fr_hair{}{}", side, lock, joint)));
                if (bone >= 0 && bone < map->count) {
                    map->bone[bone] = -1;
                }
            }
        }
    }
}

u64 Material(u64 model, u32 name) {
    const u64 materials = Read<u64>(model + 0x90) + Read<s32>(model + ModelMaterials + 4);
    for (u32 i = 0; i < Read<u32>(model + ModelMaterials); ++i) {
        const u64 material = Read<u64>(materials + i * 8);
        if (Read<u32>(material) == name) {
            return material;
        }
    }
    return 0;
}

void PS4_SYSV_ABI OnListValues(u32, const Hooks::Registers* registers, u64) {
    if (registers->rdx != g_fading_names) {
        return;
    }
    // Kat's other outfits keep her names.
    const u64 hair = Material(registers->rsi, Hash("/cro_hairSG"));
    std::array<Fade, FadingValues> fades = g_kat_fades;
    if (hair != 0) {
        for (size_t i = 0; i < fades.size(); ++i) {
            fades[i].shifted = RavenShifted[i];
        }
        for (size_t i = HairOutline; i < HairOutline + 3; ++i) {
            fades[i].normal = 0.1f;
        }
    }
    std::memcpy(g_fades, &fades, sizeof(fades));
    u64 name = g_fading_names;
    for (const FadingPart& part : FadingParts) {
        for (u32 i = 0; i < part.values; ++i, name += 2 * sizeof(u32)) {
            *reinterpret_cast<u32*>(name) = Hash(hair != 0 ? part.raven : part.kat);
        }
    }
    auto** const list = reinterpret_cast<ModelValue**>(registers->rsi + ModelValues);
    const auto listed = [list] {
        for (const ModelValue* value = *list; value != nullptr; value = value->next) {
            if (value == g_hair_values.data()) {
                return true;
            }
        }
        return false;
    };
    if (hair == 0 || listed()) {
        return;
    }
    for (size_t i = g_hair_values.size(); i-- > 0;) {
        const Shade& shade = HairShades[i];
        g_hair_values[i] = {*list, &shade.property, hair, shade.fade.normal,
                            Read<float>(hair + shade.property.offset)};
        *list = &g_hair_values[i];
    }
}

void PS4_SYSV_ABI OnSetValues(u32, const Hooks::Registers* registers, u64) {
    const float shifted = Read<float>(registers->rsi + BodyGlow * sizeof(float));
    for (size_t i = 0; i < g_hair_values.size(); ++i) {
        const Fade& fade = HairShades[i].fade;
        g_hair_values[i].value = std::lerp(fade.normal, fade.shifted, shifted);
    }
}

template <typename T>
void Resolve(VAddr module_base, u64 address, T& function) {
    function = reinterpret_cast<T>(module_base + address - Hooks::CodeBase);
}

void InstallScarf(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    const Hooks::Result result =
        Hooks::ObserveReturn(module_base, PlaceScarf, c, capacity, &OnPlaceScarf, 0);
    if (result != Hooks::Result::Hooked && result != Hooks::Result::Chained) {
        LOG_ERROR(Render_Vulkan, "GRRport: the scarf's step is not the expected code");
        return;
    }
    Scripts::Change("/yuremono/ym_common.lua", {{SwingLists, AluaSwingLists}});
    Scripts::Change("/yuremono/ym_kit01.lua", {{KatParts, AluaParts}});
}

void InstallRaven(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    g_fading_names = module_base + FadingNames - Hooks::CodeBase;
    Resolve(module_base, Fades, g_fades);
    std::memcpy(&g_kat_fades, g_fades, sizeof(g_kat_fades));
    if (Hooks::ObserveEntry(module_base, ListValues, c, capacity, &OnListValues, 0) !=
            Hooks::Result::Hooked ||
        Hooks::ObserveEntry(module_base, SetValues, c, capacity, &OnSetValues, 0) !=
            Hooks::Result::Hooked) {
        LOG_ERROR(Render_Vulkan, "GRRport: the fade of a shift is not the expected code");
    }
    for (u32 number = 1; number <= RavenEyes.size(); ++number) {
        for (const std::string_view drawing : {"", "_02", "_03"}) {
            g_kat_faces[Hash(fmt::format("kit01_face_{:02}{}", number, drawing))] = number;
        }
    }
    Resolve(module_base, LoadPictures, g_load_pictures);
    Resolve(module_base, FreePictures, g_free_pictures);
    Resolve(module_base, PictureLists, g_picture_lists);
    Resolve(module_base, ModelPicture, g_model_picture);
    Resolve(module_base, FindBone, g_find_bone);
    if (Hooks::ObserveReturn(module_base, MapBones, c, capacity, &OnMapBones, 0) !=
        Hooks::Result::Hooked) {
        LOG_ERROR(Render_Vulkan, "GRRport: the map of bones is not the expected code");
    }
    if (Hooks::ObserveReturn(module_base, TieMotion, c, capacity, &OnTieMotion, 0) !=
        Hooks::Result::Hooked) {
        LOG_ERROR(Render_Vulkan, "GRRport: the face's motions are not the expected code");
    }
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
        if (g_look == &Looks[0]) {
            InstallScarf(module_base, c, capacity);
        } else {
            InstallRaven(module_base, c, capacity);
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
