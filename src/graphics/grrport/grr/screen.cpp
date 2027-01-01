// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <xbyak/xbyak.h>

#include "common/logging/log.h"
#include "core/recompiled/recompiled.h"
#include "graphics/grrport/grr/buttons.h"
#include "graphics/grrport/grr/device.h"
#include "graphics/grrport/grr/menu_mouse.h"
#include "graphics/grrport/grr/screen.h"
#include "graphics/grrport/grr/shaders/grr_screen_frag.h"
#include "graphics/grrport/grr/shaders/grr_screen_mask_frag.h"
#include "graphics/grrport/grr/shaders/grr_screen_vert.h"
#include "graphics/grrport/grr/textures.h"
#include "graphics/grrport/hooks.h"
#include "graphics/grrport/pipelines.h"
#include "graphics/grrport/window.h"

namespace GrrPort::Grr::Screen {

namespace {

// The executable's addresses assume this base.
constexpr u64 ImageBase = 0x400000;

// The device wrapper's draws: FUN_00413d30(device, primitive, first vertex, count) and
// FUN_004142c0(device, primitive, first index, count, instances), which draw nothing while
// +0xb98 is set or without a vertex program.
constexpr Hooks::Entry Draw{0x413d30, 6, Hooks::FramePrologue};
constexpr Hooks::Entry DrawIndexed{0x4142c0, 6, Hooks::FramePrologue};
// The graphics system and its back buffers: target objects of 0x78 bytes from +0x320, their
// colour registers at +0x18, whose +0x18 holds the width and the height in 16 bits each;
// FUN_004162f0 makes the one at index +0x2874 the 2D pass's target.
constexpr u64 Graphics = 0x22a9c50;
constexpr u64 BackBufferIndex = 0x2874;
constexpr u64 BackBuffers = 0x320;
constexpr u64 BackBufferBytes = 0x78;
constexpr u64 TargetColour = 0x18;
constexpr u64 ColourSize = 0x18;
// The texture (FUN_00416180 of the 1920 x 1080 sRGB target 0x22d3a88, FUN_00467370) a frame the
// game captures ends in (Scene::Header::capture), which the 2D pass draws from while the 3D frame
// stops, as a comic's backdrop through a colour matrix: the renderer's held frame.
constexpr u64 FrameTexture = 0x22d3b18;
// The device's state as its flush (FUN_00413dd0) sends it: CB_BLEND0_CONTROL; the colour target's
// registers (CB_COLOR_BASE, then CB_COLOR_INFO fifth), which +0x1e0 points at while there is one;
// the index buffer object, whose first word points at its address and size, with 32-bit indices
// when +0xc is set; the vertex binding, its V#s from +0x18; by slot, the texture objects, their
// T#s and S#s; the programs. Its viewport is always the whole target (FUN_00412260).
constexpr u64 DeviceBlend = 0x180;
constexpr u64 DeviceColourBlend = 0x178;
constexpr u64 DeviceAlphaBlend = 0x17c;
constexpr u64 DeviceColourTarget = 0x1e0;
constexpr u64 DeviceColourRegisters = 0x1f0;
constexpr u64 ColourInfo = 0x10;
constexpr u64 DeviceIndexBuffer = 0x250;
constexpr u64 IndexBufferWide = 0xc;
constexpr u64 IndexRecordBytes = 0x8;
constexpr u64 DeviceVertexBinding = 0x258;
constexpr u64 BindingSharps = 0x18;
constexpr u64 DeviceTextures = 0x4f8;
constexpr u64 DeviceTextureSharps = 0x684;
constexpr u64 TextureSharpBytes = 0x20;
constexpr u64 DeviceSamplers = 0xa84;
constexpr u64 DeviceVertexProgram = 0xb88;
constexpr u64 DevicePixelProgram = 0xb90;
constexpr u64 DeviceNoDraw = 0xb98;
// A program object's name, and its own constants, which FUN_00417e00 writes and FUN_00418620
// sends with each draw: their block's index (~0 without), their size in bytes and their memory.
constexpr u64 ProgramName = 0x8;
constexpr u64 ProgramBlock = 0x100;
constexpr u64 ProgramBlockBytes = 0x104;
constexpr u64 ProgramBlockData = 0x318;
// A constant buffer's most.
constexpr u32 MaxBlockBytes = 64 * 1024;
constexpr u32 MaxNameBytes = 64;
// CB_COLOR_INFO's format field, and COLOR_8.
constexpr u32 FormatShift = 2;
constexpr u32 FormatMask = 0x1f;
constexpr u32 Colour8 = 1;
// VGT_PRIMITIVE_TYPE.
constexpr u32 PrimitiveMask = 0x3f;
constexpr u32 TriangleList = 4;
constexpr u32 TriangleStrip = 6;
// CB_BLEND0_CONTROL's enable bit and the values the 2D draws set: the comic's six colour blends
// (FUN_005af4d0) and the fades' SrcAlpha, 1 - SrcAlpha. The bit for a separate alpha blend, which
// keeps the target's alpha, is state of its own, so each comes with it and without.
constexpr u32 BlendEnable = 1u << 30;
constexpr u32 SeparateAlpha = 1u << 29;
constexpr std::array<u32, Scene::ScreenBlends> BlendControls{
    0,          0x61000501, 0x41000501, 0x61000101, 0x41000101, 0x61000200, 0x41000200, 0x61000009,
    0x41000009, 0x61000109, 0x41000109, 0x61000309, 0x41000309, 0x61000504, 0x41000504};

// Which pixels a blend leaves as they are: those of 0, those of alpha 0, or none for sure.
constexpr u32 Leaves(u32 blend) {
    const u32 factors = BlendControls[blend] & 0x1f1f;
    return factors == 0x0504                                                        ? 2
           : factors == 0x0501 || (factors & 0xff00) == 0x0100 || factors == 0x0309 ? 1
                                                                                    : 0;
}

// An S#'s CLAMP_X, 0 when it repeats, and its XY_MAG_FILTER, 0 for point sampling.
constexpr u32 SamplerClampX = 7;
constexpr u32 SamplerMagShift = 20;
constexpr u32 SamplerFilterMask = 3;

// What a draw reads of a V#: its base, stride, records, and its data and number formats.
struct Stream {
    u64 base;
    u32 stride;
    u32 records;
    u32 data_format;
    u32 number_format;
};
// BUF_DATA_FORMAT 32_32_32, 32_32 and 32_32_32_32, and BUF_NUM_FORMAT_FLOAT.
constexpr u32 Float3 = 13;
constexpr u32 Float2 = 11;
constexpr u32 Float4 = 14;
constexpr u32 FloatNumbers = 7;

// The vertex programs in Scene::ScreenVertex*'s order, with the V# each reads for the position,
// the texture coordinates and the colour (NoSlot without), and those attributes' formats.
constexpr u32 NoSlot = ~0u;
struct VertexProgram {
    std::string_view name;
    std::array<u32, 3> slots;
};
constexpr std::array<VertexProgram, 5> VertexPrograms{{
    {"Screen2DColor_vso", {0, 1, 2}},
    {"ComicDemo2DColor_vso", {0, NoSlot, 1}},
    {"ComicDemo3DMap1Color_vso", {0, 1, 2}},
    {"ComicDemo3D_vso", {0, NoSlot, NoSlot}},
    {"ComicDemo3DMap1ColorSkin_vso", {0, 1, 2}},
}};
// A skinned draw's second binding (FUN_004135a0 merges the bindings' V#s at the device's +0x2b8):
// V# 3 its bone indices (8_8_8_8 uint), V# 4 their weights (32_32_32_32 float) 4 bytes on, a
// vertex of 20 bytes; its bones in the vertex program's constant buffer 1 (FUN_00412ca0: the
// device's +0x3b8 + 16 a slot, which +0x29c marks), float4 rows, 4 a bone.
constexpr u64 DeviceVertexSharps = 0x2b8;
constexpr u32 SkinSlot = 3;
constexpr u32 WeightSlot = 4;
constexpr u32 SkinBytes = Scene::ScreenSkinWords * 4;
constexpr u64 DeviceVertexBuffers = 0x3b8;
constexpr u64 DeviceVertexBufferMask = 0x29c;
constexpr u32 BoneBuffer = 1;
constexpr u32 Bytes4 = 10;
constexpr u32 UintNumbers = 4;
constexpr u32 BoneRows = 4;
constexpr u32 MaxBones = 255;
constexpr std::array<u32, 3> AttributeFormats{Float3, Float2, Float4};
constexpr std::array<u32, 3> AttributeBytes{12, 8, 16};
constexpr u32 NoAttribute = 0xff;

struct PixelProgram {
    std::string_view name;
    u32 id;
};
constexpr u32 Colmat = Scene::ScreenPixelColmat;
constexpr u32 Masked = Scene::ScreenPixelMasked;
constexpr u32 Scissor = Scene::ScreenPixelScissor;
constexpr std::array<PixelProgram, 20> PixelPrograms{{
    {"ScreenColor_fso", Scene::ScreenPixelColour},
    {"ScreenTexture_fso", Scene::ScreenPixelTexture},
    {"ScreenTextureGamma_fso", Scene::ScreenPixelTextureGamma},
    {"ComicDemoColor_fso", Scene::ScreenPixelComicColour},
    {"ComicDemoColorColmat_fso", Scene::ScreenPixelComicColour | Colmat},
    {"ComicDemoColorMasked_fso", Scene::ScreenPixelComicColour | Masked},
    {"ComicDemoColorMaskedColmat_fso", Scene::ScreenPixelComicColour | Masked | Colmat},
    {"ComicDemoMap1Bicubic_fso", Scene::ScreenPixelMap1},
    {"ComicDemoMap1ColmatBicubic_fso", Scene::ScreenPixelMap1 | Colmat},
    {"ComicDemoMap1MaskedBicubic_fso", Scene::ScreenPixelMap1 | Masked},
    {"ComicDemoMap1MaskedColmatBicubic_fso", Scene::ScreenPixelMap1 | Masked | Colmat},
    {"ComicDemoRamp_fso", Scene::ScreenPixelRamp},
    {"ComicDemoRampColmat_fso", Scene::ScreenPixelRamp | Colmat},
    {"ComicDemoRampMasked_fso", Scene::ScreenPixelRamp | Masked},
    {"ComicDemoRampMaskedColmat_fso", Scene::ScreenPixelRamp | Masked | Colmat},
    {"ComicDemoText_fso", Scene::ScreenPixelText},
    {"ComicDemoTextMasked_fso", Scene::ScreenPixelText | Masked},
    {"ComicDemoTextScissor_fso", Scene::ScreenPixelText | Scissor},
    {"ComicDemoTextMaskedScissor_fso", Scene::ScreenPixelText | Masked | Scissor},
    {"ComicDemoMask_fso", Scene::ScreenPixelMask},
}};
constexpr u32 Unknown = ~0u;
// MovieTexture_fso's program object. The movie player (FUN_00659200) draws each frame it decodes
// into its target with it, once, from its planes: the textures at +0x100 (Cb and Cr, slot 0) and
// +0x160 (Y, slot 1) of the player, whose target's texture is at +0x2c8. V# 1 holds the texture
// coordinates.
constexpr u64 MovieProgram = 0x22f06f8;
constexpr u64 MoviePicture = 0x2c8 - 0x100;
constexpr u32 MovieCoordinates = 1;
// Before it takes a frame, the player waits for the flip of the last picture, as the GPU could
// still read the frame before (FUN_004155b0, called there alone). Here the frame is copied at once,
// and with the wait a copy that took long made the picture miss its vblank.
constexpr Hooks::Entry MovieFlipWait{0x4155b0, 6, Hooks::FramePrologueR14};

// The game lays its 2D out for 16:9. How near the screen's edge a corner must be to reach it, from
// where on a draw's outer corners stay there, and how uneven those of the menus' borders are.
constexpr float LayoutAspect = 16.0f / 9.0f;
constexpr float EdgeReach = 0.99f;
constexpr float EdgePull = 0.985f;
constexpr float OuterCorners = 0.07f;
// Half of the layer the menus are laid out on, in its units.
constexpr std::array<float, 2> HalfLayer{4.8f, 2.72f};
// The title's art, the only flat quads this much wider than the screen; how far from the middle its
// narrowest layers reach, and the frame around them, which grows with the page behind the credits.
constexpr float WidePicture = 1.2f;
constexpr std::array<float, 2> HalfArt{1.235f, 1.08f};
constexpr float HalfFrame = 0.9125f;
// The title's buttons wait past the game's edge, their middles and their labels' left of the first;
// those that slide in start from -1.15. After one the second counts: the icon on it is drawn next.
constexpr float ButtonsWait = -1.19f;
constexpr float IconWaits = -1.02f;
constexpr u32 QuadIndices = 6;
// What follows an object of the scene is placed in the 2D layer through the scene's camera, which
// spans the whole screen. FUN_00591360, 01292bb0, 012a2130 and 012ad020 (marks of goals and of
// enemies, the finishing attack's prompt) turn pixels from the middle into the layer's units with
// these pairs, that nothing else reads; FUN_012915e0 (rings and scores at targets) keeps the
// camera's matrix, which 0x665f70 returns in rows.
constexpr std::array<u64, 4> MarkerScales{0x143bb50, 0x143ce10, 0x143d1a0, 0x143e720};
constexpr float MarkerScale = 0.01f;
constexpr u64 SceneCamera = 0x665f70;
constexpr Hooks::Entry TargetCamera{0x12918e8, 5, {0xe8, 0x83, 0x46, 0x3d, 0xff}};
// FUN_006bd0e0 places a point of the scene on 960x544 pixels, by which the targets near the
// reticle are found; here it halves the point's x, in half screens from the middle.
constexpr Hooks::Entry TargetPixel{0x6bd1d9, 8, {0xc5, 0xf2, 0x59, 0xca, 0xc5, 0xf2, 0x58, 0xca}};
// FUN_00560680 reads a cutscene's effects from its script: their count and list in the cutscene,
// an effect's place, its name and its model in the list. These are sheets held before the camera,
// just as wide as 16:9: dark corners, gradients, blurs and flashes. They always face it, so the
// game draws them with the size of their model's one node, not with that of the effect's matrix.
constexpr Hooks::Entry DemoEffects{0x560680, 6, Hooks::FramePrologue};
constexpr u64 DemoEffectCount = 0x2a0;
constexpr u64 DemoEffectList = 0x2a8;
constexpr u64 DemoEffectBytes = 0x110;
constexpr u64 DemoEffectPlace = 0x70;
constexpr u64 DemoEffectName = 0x80;
constexpr u64 DemoEffectModel = 0xc0;
constexpr u64 ModelPalettes = 0x2c;
constexpr u64 ModelData = 0x90;
constexpr u64 PaletteNodes = 0x30;
constexpr std::array<std::string_view, 4> DemoSheets{"gp_m_parts_4corners", "gp_m_parts_gradation",
                                                     "gp_m_parts_blur_", "gp_m_parts_flash"};
// FUN_005ac8e0 skips texts outside of these limits, -1 and 1, before the layer shrinks.
// FUN_005b39a0 skips meshes by two loads of its own pair, which it needs elsewhere too: the
// distances from the loads' ends to that one, and to this.
constexpr u64 SkipLimits = 0x143f6a0;
struct LimitLoad {
    u64 distance;
    u32 expected;
    u32 moved;
};
constexpr std::array<LimitLoad, 2> LimitLoads{{
    {0x5b4288, 0xe8b5e8, SkipLimits - 0x5b428c},
    {0x5b42a0, 0xe8b5cc, SkipLimits + 4 - 0x5b42a4},
}};
// FUN_005d41d0 skips cards of the Vita's mission log whose middle is outside of this rectangle.
constexpr u64 CardLimits = 0x22dc090;
constexpr std::array<float, 2> CardLimit{6.235f, 3.39f};
// The rectangle of a Scissor program in its constants, in bytes.
constexpr u32 ScissorConstants = 48;

// Why a draw is left out.
enum Lost : u32 {
    LostProgram,
    LostTarget,
    LostPrimitive,
    LostBlend,
    LostVertices,
    LostConstants,
    LostTexture,
    LostRoom,
    LostReasons,
};
// A draw written into the slot.
constexpr Lost Kept = LostReasons;
constexpr u32 ReportPasses = 600;
constexpr u32 LoggedNames = 32;

template <typename T>
T Read(u64 address) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(T));
    return value;
}

// The game's render thread only.
u64 g_module_base = 0;
bool g_active = false;
u8* g_slot = nullptr;
Scene::Header* g_header = nullptr;
// The 2D passes so far; the frame's back buffer (CB_COLOR_BASE), and the comic's mask as its T#
// holds it, once a draw has drawn into it.
u64 g_passes = 0;
u32 g_back_buffer = 0;
u64 g_mask = 0;
// What the 2D layer shrinks by around the screen's middle, along x and y, to keep its 16:9 shape.
std::array<float, 2> g_fit{1.0f, 1.0f};
// The game's screen in pixels, for other threads: its width and its height, 2 bytes each.
std::atomic<u32> g_shape = 0;
// How far this frame is with the title: its art came; the page's border came; a button that waits
// was left out.
enum class Title { No, Art, Page, Buttons } g_title = Title::No;
// The matrices of the title's art in this frame and where they went.
struct Art {
    u32 constants;
    std::array<float, 16> rows;
};
std::vector<Art> g_art;
// What TargetCamera's matrix is multiplied by, across its rows.
float* g_target_scale = nullptr;
// The programs met, by object: the name they had and what they are.
struct Known {
    u64 name;
    u32 id;
};
std::unordered_map<u64, Known> g_vertex_programs;
std::unordered_map<u64, Known> g_pixel_programs;
u32 g_logged_names = 0;
// Since the last report.
std::array<u32, LostReasons> g_lost{};
// Of the render thread: draws whose texture the frame's upload had no room for.
std::atomic<u32> g_waiting = 0;

// What ShowBoxes asked for, and the passes it still shows in: they run behind the game's frames, so
// it outlasts one without a call.
struct Page {
    float scroll = 0.0f;
    std::vector<Box> boxes;
    Menu menu = Menu::Tabs;
    u32 passes = 0;
};
std::mutex g_page_mutex;
Page g_next_page;
// This pass's. The texts on its boxes are drawn first, then the page's own draws, then its
// header's, before which the boxes and those texts belong.
Page g_page;
bool g_page_drawn = false;
std::vector<std::pair<Scene::ScreenDraw, Scene::ScreenCall>> g_page_texts;
// The rows between the header and the caption.
constexpr std::array<float, 2> PageRows{78.5f, 494.0f};
u32 g_peak_draws = 0;
u32 g_peak_words = 0;

std::string ReadName(u64 name) {
    std::string text;
    for (u32 i = 0; name != 0 && i < MaxNameBytes; i++) {
        const char c = Read<char>(name + i);
        if (c == 0) {
            break;
        }
        text += c;
    }
    return text;
}

// After a cutscene's effects are read.
void PS4_SYSV_ABI OnDemoEffects(u32, const Hooks::Arguments* arguments, u64) {
    const u64 list = Read<u64>(arguments->rdi + DemoEffectList);
    const s32 count = list != 0 ? Read<s32>(arguments->rdi + DemoEffectCount) : 0;
    for (s32 i = 0; i < count; i++) {
        const u64 effect = list + i * DemoEffectBytes;
        const std::string name = ReadName(effect + DemoEffectName);
        if (std::ranges::any_of(DemoSheets, [&](auto sheet) { return name.starts_with(sheet); })) {
            const auto widen = [](u64 x) { *reinterpret_cast<float*>(x) *= g_target_scale[0]; };
            widen(effect + DemoEffectPlace);
            const u64 handle = Read<u64>(effect + DemoEffectModel);
            if (const u64 model = handle != 0 ? Read<u64>(handle) : 0; model != 0) {
                const u64 palettes =
                    Read<u64>(model + ModelData) + Read<s32>(model + ModelPalettes);
                widen(Read<u64>(Read<u64>(palettes) + PaletteNodes));
            }
        }
    }
}

// The id of a program object, by its name: its index in VertexPrograms, or its PixelProgram id.
u32 Resolve(u64 program, bool vertex) {
    if (program == 0) {
        return Unknown;
    }
    auto& known = vertex ? g_vertex_programs : g_pixel_programs;
    const u64 name = Read<u64>(program + ProgramName);
    const auto [it, inserted] = known.try_emplace(program);
    if (!inserted && it->second.name == name) {
        return it->second.id;
    }
    const std::string text = ReadName(name);
    u32 id = Unknown;
    if (vertex) {
        const auto found = std::ranges::find(VertexPrograms, text, &VertexProgram::name);
        id = found != VertexPrograms.end() ? static_cast<u32>(found - VertexPrograms.begin())
                                           : Unknown;
    } else {
        const auto found = std::ranges::find(PixelPrograms, text, &PixelProgram::name);
        id = found != PixelPrograms.end() ? found->id : Unknown;
    }
    it->second = {name, id};
    if (id == Unknown && g_logged_names < LoggedNames) {
        g_logged_names++;
        LOG_INFO(Render_Vulkan, "GRRport: 2D pass: {} program {} not drawn",
                 vertex ? "vertex" : "pixel", text.empty() ? "(unnamed)" : text);
    }
    return id;
}

Stream ReadStream(u64 address) {
    const auto v = Read<std::array<u32, 4>>(address);
    return {
        .base = v[0] | (u64{v[1] & 0xfff} << 32),
        .stride = (v[1] >> 16) & 0x3fff,
        .records = v[2],
        .data_format = (v[3] >> 15) & 0xf,
        .number_format = (v[3] >> 12) & 0x7,
    };
}

// A program's own constants: where they lie and their size, 0 bytes without.
struct Block {
    u64 data;
    u32 bytes;
};
Block ReadBlock(u64 program) {
    if (Read<u32>(program + ProgramBlock) == ~0u) {
        return {};
    }
    return {Read<u64>(program + ProgramBlockData), Read<u32>(program + ProgramBlockBytes)};
}

// The address of the T# in the device's texture slot.
u64 SharpAddress(u64 device, u32 slot) {
    const auto sharp =
        Read<std::array<u32, 2>>(device + DeviceTextureSharps + TextureSharpBytes * slot);
    return (sharp[0] | (u64{sharp[1] & 0xff} << 32)) << 8;
}

// The descriptor of a texture object: a GNF texture's, or a run-time texture's copy; 0 without.
u32 FindTexture(u64 object) {
    if (object == 0) {
        return 0;
    }
    const u32 descriptor = Textures::Find(object, Textures::Use::Whole);
    return descriptor != 0 ? descriptor : Textures::FindRuntime(object, g_passes);
}

u32 Words(u64 bytes) {
    return static_cast<u32>((bytes + 3) / 4);
}

// Copies bytes at address into the 2D data, whose room the caller checked; returns their word.
u32 Append(u64 address, u64 bytes) {
    Scene::Header& header = *g_header;
    const u32 first = header.screen_words;
    if (bytes != 0) {
        std::memcpy(g_slot + header.layout.screen_data + first * 4ull,
                    reinterpret_cast<const void*>(address), bytes);
    }
    header.screen_words += Words(bytes);
    return first;
}

void Write(u32 word, const void* data, u64 bytes) {
    std::memcpy(g_slot + g_header->layout.screen_data + word * 4ull, data, bytes);
}

// Sets g_fit, and the game's own values that make up for it.
void SetFit(std::array<float, 2> fit) {
    if (fit == g_fit || g_target_scale == nullptr) {
        return;
    }
    g_fit = fit;
    const std::array whole{1.0f / fit[0], 1.0f / fit[1]};
    std::memcpy(g_target_scale, whole.data(), sizeof(whole));
    const auto write = [](u64 address, std::array<float, 2> pair) {
        std::memcpy(reinterpret_cast<void*>(g_module_base + address - ImageBase), pair.data(),
                    sizeof(pair));
    };
    for (const u64 scale : MarkerScales) {
        write(scale, {MarkerScale * whole[0], MarkerScale * whole[1]});
    }
    const float limit = whole[0] * whole[1];
    write(SkipLimits, {-limit, limit});
    write(CardLimits, {-CardLimit[0] * whole[0], -CardLimit[1] * whole[1]});
    write(CardLimits + 8, {CardLimit[0] * whole[0], CardLimit[1] * whole[1]});
}

// The constants that place a draw, 0 to 15 its matrix.
using Placing = std::array<float, 26>;

// Where they put a vertex on the screen, which reaches from -1 to 1.
std::array<float, 2> Place(const Placing& m, u64 vertex) {
    const auto at = Read<std::array<float, 3>>(vertex);
    const auto on = [&](u32 axis) {
        return (at[0] * m[axis] + at[1] * m[4 + axis] + at[2] * m[8 + axis] + m[12 + axis]) / m[15];
    };
    return {on(0), on(1)};
}

bool Flat(const Placing& m) {
    return m[3] == 0.0f && m[7] == 0.0f && m[11] == 0.0f && m[15] > 0.0f;
}

// The vertex a draw's index i names.
u32 VertexAt(const Scene::ScreenDraw& draw, u64 indices, u32 i) {
    return indices == 0                                  ? i
           : (draw.programs & Scene::ScreenIndex32) != 0 ? Read<u32>(indices + i * 4ull)
                                                         : u32{Read<u16>(indices + i * 2ull)};
}

// Whether a draw is a rectangle, turned or not, that the whole screen lies in.
bool CoversScreen(const Scene::ScreenDraw& draw, const Placing& m, u64 vertex_data, u64 indices,
                  u32 count) {
    const bool strip = (draw.programs & Scene::ScreenStrip) != 0;
    if (count != (strip ? 4 : QuadIndices) || !Flat(m)) {
        return false;
    }
    using Point = std::array<float, 2>;
    std::array<Point, QuadIndices> at;
    for (u32 i = 0; i < count; i++) {
        at[i] = Place(m, vertex_data + u64{VertexAt(draw, indices, i)} * draw.stride * 4);
    }
    // Its outline goes round by the two corners that only one of its triangles has.
    std::array<Point, 4> outline{at[0], at[1], at[3], at[2]};
    if (!strip) {
        const std::span first{at.data(), 3};
        const std::span second{at.data() + 3, 3};
        const auto alone = [](std::span<const Point> in, std::span<const Point> other) {
            return std::ranges::find_if(
                       in, [&](const Point& p) { return !std::ranges::contains(other, p); }) -
                   in.begin();
        };
        const auto a = alone(first, second);
        const auto b = alone(second, first);
        if (a == 3 || b == 3) {
            return false;
        }
        outline = {first[a], first[(a + 1) % 3], second[b], first[(a + 2) % 3]};
        if (!std::ranges::contains(second, outline[1]) ||
            !std::ranges::contains(second, outline[3])) {
            return false;
        }
    }
    // The outermost pixels' centres lie further in than this.
    constexpr float Rim = 0.9999f;
    float least = std::numeric_limits<float>::max();
    float most = std::numeric_limits<float>::lowest();
    for (u32 edge = 0; edge < 4; edge++) {
        const Point& from = outline[edge];
        const Point& to = outline[(edge + 1) % 4];
        for (const Point corner : {Point{-Rim, -Rim}, {Rim, -Rim}, {-Rim, Rim}, {Rim, Rim}}) {
            const float side = (to[0] - from[0]) * (corner[1] - from[1]) -
                               (to[1] - from[1]) * (corner[0] - from[0]);
            least = std::min(least, side);
            most = std::max(most, side);
        }
    }
    return least > 0.0f || most < 0.0f;
}

// Whether a draw leaves the screen as it is: a layer whose colour or picture the comic has faded
// out, under a blend that then adds nothing. The title keeps several of the screen's size.
bool FadedOut(u32 vertex, u32 pixel, u32 blend, const Block& block,
              const std::array<float, Scene::ScreenConstants>& constants) {
    // At most a third of a step of the 8-bit picture.
    const auto none = [](float x) { return std::abs(x) < 1e-4f; };
    const u32 kind = pixel & 0xf;
    const u32 leaves = Leaves(blend);
    const bool map = kind == Scene::ScreenPixelMap1;
    if (leaves == 0 || kind == Scene::ScreenPixelTexture ||
        kind == Scene::ScreenPixelTextureGamma) {
        return false;
    }
    if (map && none(constants[4])) {
        return true;
    }
    // The alphas of a ramp's three colours: the glows about the life gauge hold 0 at full health.
    if (kind == Scene::ScreenPixelRamp && none(constants[7]) && none(constants[11]) &&
        none(constants[15])) {
        return true;
    }
    // The colour the vertices' is multiplied by, whose alpha Map1 may leave aside.
    const bool moved =
        vertex == Scene::ScreenVertex3DMap1Color || vertex == Scene::ScreenVertex3DMap1ColorSkin;
    const u32 word = moved ? 16 : 0;
    if ((!moved && vertex != Scene::ScreenVertexScreen) || block.bytes < (word + 4) * 4 ||
        (map && constants[4] < 0.0f)) {
        return false;
    }
    const auto colour = Read<std::array<float, 4>>(block.data + word * 4);
    const bool premultiplies =
        map || kind == Scene::ScreenPixelComicColour || kind == Scene::ScreenPixelText;
    return none(colour[3]) && (premultiplies || leaves == 2 || std::ranges::all_of(colour, none));
}

// Fits the copy of a draw placed by a matrix, constants 0 to 15, to g_fit. A flat one of frame that
// spans the screen keeps its outer corners at the edges: a fade, the held frame, a bar above or
// below the page, the page's border, also while the page slides. A picture or a panel would
// stretch: it lies over its own middle, which a border leaves free. The held frame has the screen's
// shape: a part of the page that shows it shows its 16:9 middle. The page that slides
// away stops just past the game's edge and is drawn there for a while: a border past it has the
// 16:9 middle cut off all draws but those kept at the edges. False for the latter.
bool Fit(const Scene::ScreenDraw& draw, u32 texture, Placing& m, u64 bytes, u64 vertex_data,
         u32 vertices, u64 indices, u32 count, bool frame) {
    const u32 stride = draw.stride * 4;
    const u32 axis = g_fit[0] < 1.0f ? 0 : 1;
    const float fit = g_fit[axis];
    const bool held = texture == Scene::ScreenTextureHeld;
    const bool flat = Flat(m);
    bool covers = false;
    bool wide = false;
    float page = 0.0f;
    std::array<float, 2> low{};
    std::array<float, 2> high{};
    if (flat && (frame || count == QuadIndices || g_title >= Title::Page)) {
        const auto corner = [&](u32 i) {
            return Place(m, vertex_data + u64{VertexAt(draw, indices, i)} * stride);
        };
        low = high = corner(0);
        for (u32 i = 1; i < count; i++) {
            const auto at = corner(i);
            low = {std::min(low[0], at[0]), std::min(low[1], at[1])};
            high = {std::max(high[0], at[0]), std::max(high[1], at[1])};
        }
        wide = low[0] < -WidePicture && high[0] > WidePicture;
        covers = frame && low[axis] <= -EdgeReach && high[axis] >= EdgeReach;
        if (frame && texture != 0 && !held && low[1 - axis] < 0.5f && high[1 - axis] > -0.5f) {
            const std::array middle{(low[0] + high[0]) / 2, (low[1] + high[1]) / 2};
            const auto side = [&](const auto& from, const auto& to) {
                return (to[0] - from[0]) * (middle[1] - from[1]) -
                       (to[1] - from[1]) * (middle[0] - from[0]);
            };
            // By the page's own scale: while it zooms in, its panels are wider than the screen too.
            const float zoom = HalfLayer[axis] * std::hypot(m[axis], m[4 + axis]) / m[15];
            covers = high[axis] - low[axis] >= 2 * EdgeReach * std::max(1.0f, zoom);
            const u32 step = (draw.programs & Scene::ScreenStrip) != 0 ? 1 : 3;
            for (u32 i = 0; covers && i + 2 < count; i += step) {
                const std::array at{corner(i), corner(i + 1), corner(i + 2)};
                const auto [least, most] =
                    std::minmax({side(at[0], at[1]), side(at[1], at[2]), side(at[2], at[0])});
                covers = least < -1e-6f && most > 1e-6f;
            }
            page = covers ? zoom : 0.0f;
            if (covers && (low[axis] >= 1.0f || high[axis] <= -1.0f)) {
                g_header->screen_inside = 1;
                covers = false;
            }
        }
        if (wide && !frame) {
            g_title = Title::Art;
        } else if (covers && page != 0.0f) {
            // The art reaches the edge of the page's frame or the screen's: the last page's counts.
            const float reach = std::min(HalfFrame * page, 1.0f / fit);
            const float growth = std::max(1.0f, reach / HalfArt[axis]);
            for (Art art : g_art) {
                for (u32 row = 0; row < 4; row++) {
                    art.rows[row * 4] *= growth;
                    art.rows[row * 4 + 1] *= growth;
                }
                Write(art.constants, art.rows.data(), sizeof(art.rows));
            }
            g_title = g_title == Title::Art && axis == 0 ? Title::Page : Title::No;
        } else if (covers && g_title != Title::Page) {
            g_title = Title::No;
        }
    }
    if (covers) {
        for (u32 v = 0; v < vertices; v++) {
            const auto [x, y] = Place(m, vertex_data + u64{v} * stride);
            std::array at{x, y, 0.0f};
            const float in = at[axis] < 0.0f ? at[axis] - low[axis] : high[axis] - at[axis];
            const bool outer = in <= OuterCorners;
            const float pull = (std::abs(at[axis]) - EdgePull) / (EdgeReach - EdgePull);
            at[axis] *= outer ? std::lerp(fit, 1.0f, std::clamp(pull, 0.0f, 1.0f)) : fit;
            Write(draw.vertices + v * draw.stride, at.data(), sizeof(at));
        }
        // Its corners at the edges stay where m puts them.
        Placing placed = m;
        std::fill_n(placed.begin(), 16, 0.0f);
        placed[0] = placed[5] = placed[10] = placed[15] = 1.0f;
        Write(draw.vertex_constants, placed.data(), bytes);
    } else {
        for (u32 row = 0; row < 4; row++) {
            m[row * 4 + axis] *= fit;
        }
        const float waits = g_title == Title::Buttons ? IconWaits : ButtonsWait;
        if (g_title == Title::Art && flat) {
            std::copy_n(m.begin(), 16, g_art.emplace_back(draw.vertex_constants).rows.begin());
        } else if (g_title >= Title::Page && low[0] + high[0] < 2 * waits) {
            g_title = Title::Buttons;
            std::fill_n(m.begin(), 15, 0.0f);
        }
        if (held) {
            // Constants 20 to 25 turn, move and scale the texture coordinates (screen.vert).
            const float u = axis == 0 ? fit : 1.0f;
            const float v = axis == 1 ? fit : 1.0f;
            m[20] *= u;
            m[21] *= u;
            m[22] = (m[22] - 0.5f) * u + 0.5f;
            m[23] *= u;
            m[24] = (m[24] - 0.5f) * v + 0.5f;
            m[25] *= v / u;
        }
        Write(draw.vertex_constants, m.data(), bytes);
    }
    return flat && !covers && !wide;
}

// Writes a draw into the slot, if there is room.
void AddDraw(const Scene::ScreenDraw& draw, const Scene::ScreenCall& call) {
    Scene::Header& header = *g_header;
    if (header.screen_draws == header.layout.size.screen_draws) {
        header.full |= Scene::FullScreenDraws;
        return;
    }
    const u32 n = header.screen_draws++;
    std::memcpy(g_slot + header.layout.screen_draws + n * sizeof(draw), &draw, sizeof(draw));
    SceneRing::NewLists().screen_calls.push_back(call);
}

// Draws a box of the page's.
void DrawRectangle(const Box& shown) {
    const auto& [box, colour, texture, part, art, under] = shown;
    Scene::Header& header = *g_header;
    constexpr u32 Corners = 4;
    // A position and a colour each, as ComicDemo2DColor_vso reads them, and texture coordinates.
    std::array<std::array<float, 9>, Corners> vertices;
    if (header.screen_draws == header.layout.size.screen_draws ||
        header.screen_words + sizeof(vertices) / 4 > header.layout.size.screen_words) {
        return;
    }
    for (u32 i = 0; i < Corners; i++) {
        const float x = box[(i & 1) * 2];
        const float y = box[(i >> 1) * 2 + 1];
        vertices[i] = {(x / 480.0f - 1.0f) * g_fit[0],
                       (1.0f - y / 270.0f) * g_fit[1],
                       0.0f,
                       colour[0],
                       colour[1],
                       colour[2],
                       colour[3],
                       part[(i & 1) * 2],
                       part[(i >> 1) * 2 + 1]};
    }
    constexpr u32 ColourAt = 3;
    constexpr u32 PartAt = 7;
    // BlendControls' One, 1 - SrcAlpha that keeps the target's alpha.
    constexpr u8 BlendOver = 1;
    const u32 pixel = texture == 0 ? Scene::ScreenPixelColour
                      : art        ? Scene::ScreenPixelMap1
                                   : Scene::ScreenPixelTexture;
    const Scene::ScreenDraw draw{
        .programs = Scene::ScreenVertex2DColor | Scene::ScreenStrip,
        .vertices = Append(reinterpret_cast<u64>(vertices.data()), sizeof(vertices)),
        .stride = sizeof(vertices[0]) / 4,
        .attributes = (PartAt << 8) | (ColourAt << 16),
    };
    const Scene::ScreenCall call{
        .count = 3 * (Corners - 2),
        .target = Scene::ScreenTargetBack,
        .blend = art || colour[3] < 1.0f ? BlendOver : u8{Scene::ScreenBlendNone},
        .scrolled = !under,
        .program = pixel,
        .texture = texture,
        .sampler = Scene::ScreenSamplerClamp,
        // The strength of ComicDemoMap1Bicubic_fso's picture is the fifth of its constants.
        .constants = {0.0f, 0.0f, 0.0f, 0.0f, 1.0f},
    };
    AddDraw(draw, call);
}

// Draws triangles, three corners each, on the game's screen of 960 x 540, over all of it.
void DrawTriangles(const std::vector<Point>& points) {
    Scene::Header& header = *g_header;
    std::vector<std::array<float, 7>> vertices;
    vertices.reserve(points.size());
    for (const auto& [at, colour] : points) {
        vertices.push_back({(at[0] / 480.0f - 1.0f) * g_fit[0], (1.0f - at[1] / 270.0f) * g_fit[1],
                            0.0f, colour[0], colour[1], colour[2], colour[3]});
    }
    const u64 bytes = vertices.size() * sizeof(vertices[0]);
    if (vertices.empty() || header.screen_draws == header.layout.size.screen_draws ||
        header.screen_words + bytes / 4 > header.layout.size.screen_words) {
        return;
    }
    // BlendControls' SrcAlpha, 1 - SrcAlpha, which leaves the target's alpha to its own factors.
    constexpr u8 BlendAlpha = 13;
    static_assert(BlendControls[BlendAlpha] == 0x61000504);
    constexpr u32 ColourAt = 3;
    AddDraw(
        {
            .programs = Scene::ScreenVertex2DColor,
            .vertices = Append(reinterpret_cast<u64>(vertices.data()), bytes),
            .stride = sizeof(vertices[0]) / 4,
            .attributes = (NoAttribute << 8) | (ColourAt << 16),
        },
        {
            .count = static_cast<u32>(vertices.size()),
            .target = Scene::ScreenTargetBack,
            .blend = BlendAlpha,
            .program = Scene::ScreenPixelColour,
        });
}

// Draws the page's boxes and the texts on them.
void DrawPage() {
    g_page_drawn = true;
    for (const Box& box : g_page.boxes) {
        if (!box.under) {
            DrawRectangle(box);
        }
    }
    for (const auto& [draw, call] : g_page_texts) {
        AddDraw(draw, call);
    }
}

enum class Part {
    Other,
    // Moves with the page.
    Scrolled,
    // One of the port's own texts.
    Text,
};

// Moves the constants of a draw of the menu's page, which holds more than fits its rows. The
// page's border and what lies behind it span the screen and stay; the header starts with the
// line beside the tab's name.
Part Scroll(std::array<u8, MaxBlockBytes>& constants, u64 vertex_data, u32 vertices, u32 stride) {
    std::array<float, 16> m;
    std::memcpy(m.data(), constants.data(), sizeof(m));
    std::array<float, 2> low{INFINITY, INFINITY};
    std::array<float, 2> high{-INFINITY, -INFINITY};
    for (u32 v = 0; v < vertices; v++) {
        const auto at = Read<std::array<float, 3>>(vertex_data + u64{v} * stride);
        const float w = at[0] * m[3] + at[1] * m[7] + at[2] * m[11] + m[15];
        for (u32 axis = 0; axis < 2; axis++) {
            const float to =
                (at[0] * m[axis] + at[1] * m[4 + axis] + at[2] * m[8 + axis] + m[12 + axis]) / w;
            low[axis] = std::min(low[axis], to);
            high[axis] = std::max(high[axis], to);
        }
    }
    const float left = (low[0] + 1.0f) * 480.0f;
    const float right = (high[0] + 1.0f) * 480.0f;
    const float top = (1.0f - high[1]) * 270.0f;
    const float bottom = (1.0f - low[1]) * 270.0f;
    const auto move = [&](float x, float y) {
        for (u32 row = 0; row < 4; row++) {
            m[row * 4] += x / 480.0f * m[row * 4 + 3];
            m[row * 4 + 1] += y / 270.0f * m[row * 4 + 3];
        }
        std::memcpy(constants.data(), m.data(), sizeof(m));
    };
    if (right < -OwnTextShift / 2) {
        move(OwnTextShift, 0.0f);
        return Part::Text;
    }
    if (g_page.menu == Menu::VitaOptions) {
        constexpr float NameBottom = 80.0f;
        // The band of a question lies over the page, with all that follows it.
        if (!g_page_drawn && left <= 1.0f && right >= 959.0f && top >= NameBottom &&
            bottom - top < 150.0f) {
            DrawPage();
        }
        if (g_page_drawn) {
            return Part::Other;
        }
        // The name, and the panels at the bottom left with the bubbles on them.
        constexpr float SlidersLeft = 470.0f;
        constexpr float SwitchesBottom = 290.0f;
        if (bottom <= NameBottom || (left < SlidersLeft && bottom > SwitchesBottom)) {
            return Part::Other;
        }
        for (Box& box : g_page.boxes) {
            if (box.under) {
                DrawRectangle(box);
            }
        }
        std::erase_if(g_page.boxes, [](const Box& box) { return box.under; });
        // The last slider reaches a little past the page's end.
        constexpr float Past = 1.03f;
        move(0.0f, g_page.scroll * Past);
        return Part::Scrolled;
    }
    constexpr std::array<float, 2> HeaderLine{45.0f, 92.0f};
    if (!g_page_drawn && top >= HeaderLine[0] && bottom <= HeaderLine[1] && right - left > 100.0f) {
        DrawPage();
    }
    if (g_page_drawn || (left <= 0.0f && right >= 960.0f)) {
        return Part::Other;
    }
    move(0.0f, g_page.scroll);
    return Part::Scrolled;
}

// The buttons in the draw's texture.
std::vector<Buttons::Mark> g_marks;

// A draw whose corners the CPU wants, as the slot has it, with the game's data.
struct Shape {
    const Scene::ScreenDraw& draw;
    const Placing& placing;
    u64 vertices;
    u64 indices;
    u32 count;
    u64 skin;
    u64 bones;
    u32 bone_count;
};

// Where screen.vert puts a vertex, on the game's screen of 960 x 540, or nothing behind the eye.
std::optional<std::array<float, 2>> OnScreen(const Shape& shape, u32 v) {
    const Placing& m = shape.placing;
    auto p = Read<std::array<float, 3>>(shape.vertices + u64{v} * shape.draw.stride * 4 +
                                        (shape.draw.attributes & 0xff) * 4);
    if (shape.bone_count != 0) {
        const u64 at = shape.skin + u64{v} * SkinBytes;
        const auto bones = Read<std::array<u8, 4>>(at);
        const auto weights = Read<std::array<float, 4>>(at + 4);
        std::array<float, 3> moved{};
        for (u32 i = 0; i < 4; i++) {
            const u32 bone = std::min<u32>(bones[i], shape.bone_count - 1);
            const auto rows =
                Read<std::array<float, 4 * BoneRows>>(shape.bones + u64{bone} * BoneRows * 16);
            for (u32 axis = 0; axis < 3; axis++) {
                moved[axis] += weights[i] * (p[0] * rows[axis] + p[1] * rows[4 + axis] +
                                             p[2] * rows[8 + axis] + rows[12 + axis]);
            }
        }
        p = moved;
    }
    const auto on = [&](u32 axis) {
        return p[0] * m[axis] + p[1] * m[4 + axis] + p[2] * m[8 + axis] + m[12 + axis];
    };
    const float w = on(3);
    if (w <= 0.0f) {
        return std::nullopt;
    }
    return std::array{480.0f + 480.0f * on(0) / (w * g_fit[0]),
                      270.0f - 270.0f * on(1) / (w * g_fit[1])};
}

// Tells where the triangles of a draw with buttons lie on the screen.
void ShowButtons(const Shape& shape, u32 vertex) {
    const Placing& m = shape.placing;
    const u32 texture_word = (shape.draw.attributes >> 8) & 0xff;
    if (texture_word == NoAttribute) {
        return;
    }
    const bool turned =
        vertex == Scene::ScreenVertex3DMap1Color || vertex == Scene::ScreenVertex3DMap1ColorSkin;
    std::vector<Buttons::Corner> corners;
    const u32 step = (shape.draw.programs & Scene::ScreenStrip) != 0 ? 1 : 3;
    for (u32 first = 0; first + 2 < shape.count; first += step) {
        for (u32 i = first; i < first + 3; i++) {
            const u32 v = VertexAt(shape.draw, shape.indices, i);
            const auto on_screen = OnScreen(shape, v);
            if (!on_screen) {
                corners.resize(corners.size() - (i - first));
                break;
            }
            auto [s, t] = Read<std::array<float, 2>>(
                shape.vertices + u64{v} * shape.draw.stride * 4 + texture_word * 4);
            if (turned) {
                const std::array from_middle{s - 0.5f, t - 0.5f};
                s = m[22] + m[20] * from_middle[0] + m[21] * from_middle[1];
                t = m[24] + m[25] * (m[23] + m[20] * from_middle[1] - m[21] * from_middle[0]);
            }
            corners.push_back({{s, t}, *on_screen});
        }
    }
    Buttons::Show(g_marks, corners);
}

// Tells where a draw lies on the screen, which a button may stand on.
void ShowPanel(const Shape& shape) {
    // The panels are simple shapes.
    constexpr u32 MostCorners = 600;
    if (shape.count > MostCorners) {
        return;
    }
    constexpr float Far = std::numeric_limits<float>::max();
    std::array area{Far, Far, -Far, -Far};
    for (u32 i = 0; i < shape.count; i++) {
        const auto at = OnScreen(shape, VertexAt(shape.draw, shape.indices, i));
        if (!at) {
            return;
        }
        area = {std::min(area[0], (*at)[0]), std::min(area[1], (*at)[1]),
                std::max(area[2], (*at)[0]), std::max(area[3], (*at)[1])};
    }
    Buttons::ShowPanel(area);
}

// Writes the draw the device is making into the slot, or says why it is left out.
Lost Capture(u64 device, bool indexed, u32 primitive, u32 first, u32 count) {
    Scene::Header& header = *g_header;
    if (header.screen_draws == header.layout.size.screen_draws) {
        header.full |= Scene::FullScreenDraws;
        return LostRoom;
    }
    const u64 vertex_program = Read<u64>(device + DeviceVertexProgram);
    const u64 pixel_program = Read<u64>(device + DevicePixelProgram);
    const u32 vertex = Resolve(vertex_program, true);
    const u32 pixel = Resolve(pixel_program, false);
    if (vertex == Unknown || pixel == Unknown) {
        return LostProgram;
    }
    const u32 kind = pixel & 0xf;

    // The back buffer, or the comic's mask, the 8-bit target ComicDemoMask_fso draws into.
    if (Read<u64>(device + DeviceColourTarget) == 0) {
        return LostTarget;
    }
    const u32 base = Read<u32>(device + DeviceColourRegisters);
    const u32 format =
        (Read<u32>(device + DeviceColourRegisters + ColourInfo) >> FormatShift) & FormatMask;
    u32 target = Scene::ScreenTargetBack;
    if (base != g_back_buffer) {
        if (format == Colour8 && kind == Scene::ScreenPixelMask) {
            target = Scene::ScreenTargetMask;
            g_mask = u64{base} << 8;
        } else {
            return LostTarget;
        }
    } else if (kind == Scene::ScreenPixelMask) {
        return LostTarget;
    }

    const u32 control = BlendControl(device);
    u32 blend = Scene::ScreenBlendNone;
    if ((control & BlendEnable) != 0) {
        const auto found = std::ranges::find(BlendControls, control);
        if (found == BlendControls.end() || target != Scene::ScreenTargetBack) {
            return LostBlend;
        }
        blend = static_cast<u32>(found - BlendControls.begin());
    }

    const u32 type = primitive & PrimitiveMask;
    if ((type != TriangleList && type != TriangleStrip) || count < 3) {
        return LostPrimitive;
    }
    const bool strip = type == TriangleStrip;

    // The vertices: one stride for every attribute, each at its offset in the vertex.
    const u64 binding = Read<u64>(device + DeviceVertexBinding);
    if (binding == 0) {
        return LostVertices;
    }
    const VertexProgram& program = VertexPrograms[vertex];
    const Stream position = ReadStream(binding + BindingSharps + 16ull * program.slots[0]);
    const u32 stride = position.stride;
    if (stride == 0 || stride % 4 != 0 || position.base % 4 != 0) {
        return LostVertices;
    }
    u32 attributes = 0;
    for (u32 a = 0; a < program.slots.size(); a++) {
        u32 word = NoAttribute;
        if (program.slots[a] != NoSlot) {
            const Stream s = ReadStream(binding + BindingSharps + 16ull * program.slots[a]);
            const u64 offset = s.base - position.base;
            if (s.base < position.base || s.stride != stride || offset % 4 != 0 ||
                offset + AttributeBytes[a] > stride || s.data_format != AttributeFormats[a] ||
                s.number_format != FloatNumbers) {
                return LostVertices;
            }
            word = static_cast<u32>(offset / 4);
        }
        attributes |= word << (8 * a);
    }
    u64 indices = 0;
    u32 index_bytes = 0;
    u32 vertices = count;
    u64 vertex_data = position.base + u64{first} * stride;
    if (indexed) {
        const u64 buffer = Read<u64>(device + DeviceIndexBuffer);
        const u64 record = buffer != 0 ? Read<u64>(buffer) : 0;
        if (record == 0) {
            return LostVertices;
        }
        index_bytes = Read<u32>(buffer + IndexBufferWide) != 0 ? 4 : 2;
        const u64 address = Read<u64>(record);
        if (address == 0 ||
            (u64{first} + count) * index_bytes > Read<u32>(record + IndexRecordBytes)) {
            return LostVertices;
        }
        indices = address + u64{first} * index_bytes;
        u32 highest = 0;
        for (u32 i = 0; i < count; i++) {
            highest = std::max(highest, index_bytes == 4 ? Read<u32>(indices + i * 4ull)
                                                         : u32{Read<u16>(indices + i * 2ull)});
        }
        vertices = highest + 1;
        vertex_data = position.base;
        if (vertices > position.records) {
            return LostVertices;
        }
    } else if (u64{first} + count > position.records) {
        return LostVertices;
    }

    // A skinned draw's bone indices and weights, and its bones.
    const bool skinned = vertex == Scene::ScreenVertex3DMap1ColorSkin;
    u64 skin_data = 0;
    u64 bone_data = 0;
    u32 bones = 0;
    if (skinned) {
        const Stream skin = ReadStream(device + DeviceVertexSharps + 16ull * SkinSlot);
        const Stream weight = ReadStream(device + DeviceVertexSharps + 16ull * WeightSlot);
        const Stream bone = ReadStream(device + DeviceVertexBuffers + 16ull * BoneBuffer);
        bones = bone.records / BoneRows;
        if (skin.stride != SkinBytes || skin.data_format != Bytes4 ||
            skin.number_format != UintNumbers || weight.base != skin.base + 4 ||
            weight.stride != SkinBytes || weight.data_format != Float4 ||
            weight.number_format != FloatNumbers ||
            (indexed ? vertices : first + count) > skin.records ||
            (Read<u32>(device + DeviceVertexBufferMask) & (1u << BoneBuffer)) == 0 ||
            bone.stride != 16 || bone.data_format != Float4 || bones == 0 || bones > MaxBones) {
            return LostVertices;
        }
        skin_data = indexed ? skin.base : skin.base + u64{first} * SkinBytes;
        bone_data = bone.base;
    }
    Block vertex_block = ReadBlock(vertex_program);
    const Block pixel_block = ReadBlock(pixel_program);
    if (vertex_block.bytes > MaxBlockBytes || pixel_block.bytes > MaxBlockBytes ||
        (vertex_block.bytes != 0 && vertex_block.data == 0) ||
        (pixel_block.bytes != 0 && pixel_block.data == 0)) {
        return LostConstants;
    }

    // The texture the program samples: the game's, or a movie's planes; the mask a Masked program
    // reads.
    u32 texture = 0;
    u32 sampler = 0;
    u32 luma = 0;
    u32 crop = 0;
    u32 queued = 0;
    g_marks.clear();
    if (kind == Scene::ScreenPixelTexture || kind == Scene::ScreenPixelTextureGamma ||
        kind == Scene::ScreenPixelMap1 || kind == Scene::ScreenPixelText) {
        const u64 object = Read<u64>(device + DeviceTextures);
        if (object == 0) {
            return LostTexture;
        }
        if (object == g_module_base + FrameTexture - ImageBase) {
            texture = Scene::ScreenTextureHeld;
        } else {
            texture = FindTexture(object);
        }
        if (texture == 0) {
            const Textures::MoviePlanes movie = Textures::FindMovie(object);
            texture = movie.chroma;
            luma = movie.luma;
            crop = movie.crop;
            queued = movie.queued ? luma : 0;
        }
        if (texture == 0) {
            texture = queued = Textures::FindQueued(object);
        }
        if (texture == 0) {
            return LostTexture;
        }
        if (Buttons::Wanted()) {
            Buttons::Find(object, g_marks);
        }
        const auto words = Read<std::array<u32, 3>>(device + DeviceSamplers);
        sampler =
            ((words[0] & SamplerClampX) != 0 ? Scene::ScreenSamplerClamp : 0u) |
            (((words[2] >> SamplerMagShift) & SamplerFilterMask) == 0 ? Scene::ScreenSamplerPoint
                                                                      : 0u);
    }
    // The comic binds its mask in slot 1 for every Masked program, with or without a texture in 0.
    if ((pixel & Masked) != 0 && (g_mask == 0 || SharpAddress(device, 1) != g_mask)) {
        return LostTexture;
    }

    Part part = Part::Other;
    std::array<u8, MaxBlockBytes> moved;
    if (g_page.scroll != 0.0f && vertex >= Scene::ScreenVertex3DMap1Color && !skinned &&
        vertex_block.bytes >= 64) {
        std::memcpy(moved.data(), reinterpret_cast<const void*>(vertex_block.data),
                    vertex_block.bytes);
        part = Scroll(moved, vertex_data, vertices, stride);
        vertex_block.data = reinterpret_cast<u64>(moved.data());
        if (header.screen_draws == header.layout.size.screen_draws) {
            header.full |= Scene::FullScreenDraws;
            return LostRoom;
        }
    }

    const u64 skin_bytes = skinned ? u64{vertices} * SkinBytes : 0;
    const u64 bone_bytes = u64{bones} * BoneRows * 16;
    const u64 words = u64{Words(u64{count} * index_bytes)} + Words(u64{vertices} * stride) +
                      Words(vertex_block.bytes) + Words(pixel_block.bytes) + Words(skin_bytes) +
                      Words(bone_bytes);
    if (header.screen_words + words > header.layout.size.screen_words) {
        header.full |= Scene::FullScreenWords;
        return LostRoom;
    }
    const u32 index_word = indexed ? Append(indices, u64{count} * index_bytes) : 0;
    const u32 vertex_word = Append(vertex_data, u64{vertices} * stride);
    const u32 vertex_constants = Append(vertex_block.data, vertex_block.bytes);
    const u32 colmat = (pixel & Colmat) != 0 ? Append(pixel_block.data, pixel_block.bytes) : 0;
    const u32 skin_word = skinned ? Append(skin_data, skin_bytes) : 0;
    const u32 bone_word = skinned ? Append(bone_data, bone_bytes) : 0;

    const Scene::ScreenDraw draw{
        .programs = vertex | (strip ? Scene::ScreenStrip : 0u) |
                    (indexed ? Scene::ScreenIndexed : 0u) |
                    (index_bytes == 4 ? Scene::ScreenIndex32 : 0u),
        .vertices = vertex_word,
        .stride = stride / 4,
        .attributes = attributes,
        .indices = index_word,
        .vertex_constants = vertex_constants,
        .skin = skin_word,
        .bones = bone_word | (bones << Scene::ScreenBoneCountShift),
    };
    std::array<float, Scene::ScreenConstants> constants{};
    std::memcpy(constants.data(), reinterpret_cast<const void*>(pixel_block.data),
                std::min<u64>(pixel_block.bytes, sizeof(constants)));
    Placing placing{};
    placing[0] = placing[5] = placing[10] = placing[15] = 1.0f;
    if (vertex >= Scene::ScreenVertex3DMap1Color) {
        std::memcpy(placing.data(), reinterpret_cast<const void*>(vertex_block.data),
                    std::min<u64>(vertex_block.bytes, sizeof(placing)));
    }
    bool inside = false;
    if (g_fit[0] * g_fit[1] < 1.0f && vertex >= Scene::ScreenVertex3DMap1Color) {
        inside = Fit(draw, texture, placing, std::min<u64>(vertex_block.bytes, sizeof(placing)),
                     vertex_data, vertices, indices, count,
                     bones == 0 && (texture == 0 || texture == Scene::ScreenTextureHeld ||
                                    (count > QuadIndices && kind != Scene::ScreenPixelText)));
        if ((pixel & Scissor) != 0) {
            // The rectangle's corner and size in the game's pixels; its sides at an edge stay.
            float* const box = constants.data() + ScissorConstants / 4;
            for (u32 axis = 0; axis < 2; axis++) {
                const float size = header.screen_size[axis];
                const auto fit = [&](float at) {
                    return at <= 0.0f || at >= size
                               ? at
                               : (at / size - 0.5f) * g_fit[axis] * size + size / 2;
                };
                const float end = fit(box[axis] + box[axis + 2]);
                box[axis] = fit(box[axis]);
                box[axis + 2] = end - box[axis];
            }
        }
    }
    const Scene::ScreenCall call{
        .count = strip ? 3 * (count - 2) : count,
        .target = static_cast<u8>(target),
        .blend = static_cast<u8>(blend),
        .inside = inside,
        .scrolled = part != Part::Other && !g_page.boxes.empty(),
        .covers = blend == Scene::ScreenBlendNone && (pixel & (Masked | Scissor)) == 0 && !inside &&
                  part == Part::Other && !skinned &&
                  CoversScreen(draw, placing, vertex_data, indices, count),
        .queued = queued,
        .program = pixel,
        .texture = texture,
        .sampler = sampler,
        .luma = luma,
        .crop = crop,
        .colmat = colmat,
        .constants = constants,
    };
    header.screen_held |= texture == Scene::ScreenTextureHeld;
    if (queued != 0) {
        std::vector<u32>& textures = SceneRing::NewLists().queued_textures;
        textures.insert(textures.end(), {texture, luma});
    }
    if (part == Part::Text && !g_page_drawn) {
        g_page_texts.emplace_back(draw, call);
    } else if (!FadedOut(vertex, pixel, blend, vertex_block, constants)) {
        AddDraw(draw, call);
        const Shape shape{draw, placing, vertex_data, indices, count, skin_data, bone_data, bones};
        if (!g_marks.empty()) {
            ShowButtons(shape, vertex);
        }
        if (Buttons::WantsPanels()) {
            ShowPanel(shape);
        }
    }
    return Kept;
}

// Takes the frame the movie player draws into its target, whether the pass is captured or not: it
// draws each frame once, and a comic's waiting panel only its movie's first.
void TakeMovieFrame(u64 device, u32 first) {
    const u64 binding = Read<u64>(device + DeviceVertexBinding);
    const u64 chroma = Read<u64>(device + DeviceTextures);
    const u64 luma = Read<u64>(device + DeviceTextures + 8);
    if (binding == 0 || chroma == 0 || luma == 0) {
        return;
    }
    // The strip's first two vertices lie at the frame's left and right edges.
    const Stream at = ReadStream(binding + BindingSharps + 16ull * MovieCoordinates);
    if (at.base == 0 || at.stride == 0 || u64{first} + 1 >= at.records) {
        return;
    }
    const auto edge = [&at, first](u32 vertex) {
        const float u = Read<float>(at.base + (u64{first} + vertex) * at.stride);
        return static_cast<u32>(std::lround(std::clamp(u, 0.0f, 1.0f) * 65535.0f));
    };
    Textures::TakeMovieFrame(chroma, luma, chroma + MoviePicture, edge(0) | (edge(1) << 16));
}

void PS4_SYSV_ABI OnDraw(u32 id, const Hooks::Registers* registers, u64) {
    const u64 device = registers->rdi;
    const bool movie =
        Read<u64>(device + DevicePixelProgram) == g_module_base + MovieProgram - ImageBase;
    if (!movie && !g_active) {
        return;
    }
    // As the wrapper, which draws nothing then.
    if (Read<u64>(device + DeviceNoDraw) != 0 || Read<u64>(device + DeviceVertexProgram) == 0) {
        return;
    }
    if (movie) {
        TakeMovieFrame(device, static_cast<u32>(registers->rdx));
        return;
    }
    const Lost lost = Capture(device, id == 1, static_cast<u32>(registers->rsi),
                              static_cast<u32>(registers->rdx), static_cast<u32>(registers->rcx));
    if (lost != Kept) {
        g_lost[lost]++;
        g_header->lost_screen_draws++;
    }
}

void Report() {
    LOG_INFO(Render_Vulkan,
             "GRRport: 2D pass: peaks {} draws (room for {}) and {} words of data (room for {}); "
             "draws left out over the last {} passes: {} of other programs, {} into other "
             "targets, {} of other primitives, {} with other blends, {} with other vertices or "
             "indices, {} with constants past {} bytes, {} without a resident texture or the "
             "mask, {} without room, {} not drawn as their texture's upload waited",
             g_peak_draws, g_header->layout.size.screen_draws, g_peak_words,
             g_header->layout.size.screen_words, ReportPasses, g_lost[LostProgram],
             g_lost[LostTarget], g_lost[LostPrimitive], g_lost[LostBlend], g_lost[LostVertices],
             g_lost[LostConstants], MaxBlockBytes, g_lost[LostTexture], g_lost[LostRoom],
             g_waiting.exchange(0));
    g_lost = {};
}

// Render thread only.
const Device* g_device = nullptr;
Memory* g_memory = nullptr;
Image g_mask_target;
bool g_mask_cleared = false;
std::array<vk::RenderPass, 2> g_load_passes;
vk::RenderPass g_mask_pass;
std::array<vk::RenderPass, 2> g_window_passes;
vk::Framebuffer g_mask_framebuffer;
vk::Sampler g_mask_sampler;
vk::Extent2D g_held_extent;
std::array<vk::Sampler, 4> g_samplers{};
vk::DescriptorSetLayout g_set_layout;
vk::DescriptorPool g_pool;
vk::DescriptorSet g_set;
vk::PipelineLayout g_layout;
// The pipelines that do every program's draws, by their blend.
std::array<vk::Pipeline, Scene::ScreenBlends> g_back_pipelines{};
// The same over a scene in an HDR window.
std::array<vk::Pipeline, Scene::ScreenBlends> g_scene_pipelines{};
vk::Pipeline g_mask_pipeline;
vk::ShaderModule g_vertex;
vk::ShaderModule g_fragment;
// The pipelines of one program, source and blend each, which run far fewer instructions a pixel.
// Another thread makes one when a draw first needs it, null until then.
std::unordered_map<u32, std::atomic<VkPipeline>> g_own_pipelines;
bool g_making = false;

// screen.frag's push constants: 1 / the target's size and the game's pixels per target pixel, how
// far beside a pixel Map1 reads, and what the draw's ScreenCall holds.
struct PushConstants {
    std::array<float, 4> pixel;
    std::array<float, 2> spread;
    u32 program;
    u32 texture;
    u32 sampler;
    u32 luma;
    u32 crop;
    u32 colmat;
    std::array<float, Scene::ScreenConstants> constants;
};
// What every device takes.
static_assert(sizeof(PushConstants) == 128);

// screen.frag's specialization constants: a program, its source, and which pixels the blend leaves.
struct OwnProgram {
    u32 program;
    u32 source;
    u32 leaves;
};
constexpr u32 SourceTexture = 0;
constexpr u32 SourceMovie = 1;
constexpr u32 SourceHeld = 2;

// A pass that draws over a target and keeps it, unless its layout before is undefined, after the
// earlier passes' writes and reads of the 2D targets, before the later ones'.
vk::RenderPass CreatePass(vk::Format format,
                          vk::ImageLayout before = vk::ImageLayout::eShaderReadOnlyOptimal,
                          vk::ImageLayout after = vk::ImageLayout::eShaderReadOnlyOptimal) {
    const auto& dl = g_device->dispatch;
    const vk::AttachmentDescription attachment{
        .format = format,
        .samples = vk::SampleCountFlagBits::e1,
        .loadOp = before == vk::ImageLayout::eUndefined ? vk::AttachmentLoadOp::eDontCare
                                                        : vk::AttachmentLoadOp::eLoad,
        .storeOp = vk::AttachmentStoreOp::eStore,
        .stencilLoadOp = vk::AttachmentLoadOp::eDontCare,
        .stencilStoreOp = vk::AttachmentStoreOp::eDontCare,
        .initialLayout = before,
        .finalLayout = after,
    };
    const vk::AttachmentReference reference{
        .attachment = 0,
        .layout = vk::ImageLayout::eColorAttachmentOptimal,
    };
    const vk::SubpassDescription subpass{
        .pipelineBindPoint = vk::PipelineBindPoint::eGraphics,
        .colorAttachmentCount = 1,
        .pColorAttachments = &reference,
    };
    const auto stages = vk::PipelineStageFlagBits::eColorAttachmentOutput |
                        vk::PipelineStageFlagBits::eFragmentShader;
    const auto accesses = vk::AccessFlagBits::eColorAttachmentRead |
                          vk::AccessFlagBits::eColorAttachmentWrite |
                          vk::AccessFlagBits::eShaderRead;
    const std::array dependencies{
        vk::SubpassDependency{
            .srcSubpass = VK_SUBPASS_EXTERNAL,
            .dstSubpass = 0,
            .srcStageMask = stages,
            .dstStageMask = stages,
            .srcAccessMask = vk::AccessFlagBits::eColorAttachmentWrite,
            .dstAccessMask = accesses,
        },
        vk::SubpassDependency{
            .srcSubpass = 0,
            .dstSubpass = VK_SUBPASS_EXTERNAL,
            .srcStageMask = vk::PipelineStageFlagBits::eColorAttachmentOutput,
            .dstStageMask = stages,
            .srcAccessMask = vk::AccessFlagBits::eColorAttachmentWrite,
            .dstAccessMask = accesses,
        },
    };
    return g_device->device
        .createRenderPass(
            {
                .attachmentCount = 1,
                .pAttachments = &attachment,
                .subpassCount = 1,
                .pSubpasses = &subpass,
                .dependencyCount = static_cast<u32>(dependencies.size()),
                .pDependencies = dependencies.data(),
            },
            nullptr, dl)
        .value;
}

vk::Sampler CreateSampler(vk::Filter filter, vk::SamplerAddressMode address) {
    // The base level alone, as the game's S#s (MIP_FILTER none).
    return g_device->device
        .createSampler(
            {
                .magFilter = filter,
                .minFilter = filter,
                .mipmapMode = vk::SamplerMipmapMode::eNearest,
                .addressModeU = address,
                .addressModeV = address,
                .addressModeW = address,
                .maxLod = 0.0f,
            },
            nullptr, g_device->dispatch)
        .value;
}

bool CreateSet() {
    const auto& d = *g_device;
    const auto& dl = d.dispatch;
    const auto both = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment;
    const std::array bindings{
        vk::DescriptorSetLayoutBinding{0, vk::DescriptorType::eStorageBufferDynamic, 1, both},
        vk::DescriptorSetLayoutBinding{1, vk::DescriptorType::eStorageBufferDynamic, 1, both},
        vk::DescriptorSetLayoutBinding{2, vk::DescriptorType::eCombinedImageSampler, 1,
                                       vk::ShaderStageFlagBits::eFragment},
        vk::DescriptorSetLayoutBinding{3, vk::DescriptorType::eSampler, 4,
                                       vk::ShaderStageFlagBits::eFragment},
        vk::DescriptorSetLayoutBinding{8, vk::DescriptorType::eCombinedImageSampler, 1,
                                       vk::ShaderStageFlagBits::eFragment},
    };
    std::array<vk::DescriptorBindingFlags, bindings.size()> flags{};
    flags[3] = SamplerArrayFlags(d);
    const vk::DescriptorSetLayoutBindingFlagsCreateInfo flags_info{
        .bindingCount = static_cast<u32>(flags.size()),
        .pBindingFlags = flags.data(),
    };
    g_set_layout = d.device
                       .createDescriptorSetLayout(
                           {
                               .pNext = &flags_info,
                               .bindingCount = static_cast<u32>(bindings.size()),
                               .pBindings = bindings.data(),
                           },
                           nullptr, dl)
                       .value;
    const std::array sizes{
        vk::DescriptorPoolSize{vk::DescriptorType::eStorageBufferDynamic, 2},
        vk::DescriptorPoolSize{vk::DescriptorType::eCombinedImageSampler, 2},
        vk::DescriptorPoolSize{vk::DescriptorType::eSampler, 4},
    };
    g_pool = d.device
                 .createDescriptorPool({.maxSets = 1,
                                        .poolSizeCount = static_cast<u32>(sizes.size()),
                                        .pPoolSizes = sizes.data()},
                                       nullptr, dl)
                 .value;
    if (!g_set_layout || !g_pool) {
        return false;
    }
    const auto [result, sets] = d.device.allocateDescriptorSets(
        {.descriptorPool = g_pool, .descriptorSetCount = 1, .pSetLayouts = &g_set_layout}, dl);
    if (result != vk::Result::eSuccess) {
        return false;
    }
    g_set = sets[0];
    std::array<vk::DescriptorImageInfo, 4> samplers;
    for (u32 i = 0; i < samplers.size(); i++) {
        samplers[i] = {.sampler = g_samplers[i]};
    }
    const vk::WriteDescriptorSet write{.dstSet = g_set,
                                       .dstBinding = 3,
                                       .descriptorCount = static_cast<u32>(samplers.size()),
                                       .descriptorType = vk::DescriptorType::eSampler,
                                       .pImageInfo = samplers.data()};
    d.device.updateDescriptorSets(write, {}, dl);
    return true;
}

vk::PipelineColorBlendAttachmentState BlendState(u32 blend) {
    // Without the bit for a separate alpha blend the colour's factors serve the alpha too.
    const u32 control = BlendControls[blend];
    const u32 alpha = (control & SeparateAlpha) != 0 ? control >> 16 : control;
    constexpr u32 FactorMask = 0x1f;
    return {
        .blendEnable = blend != Scene::ScreenBlendNone,
        .srcColorBlendFactor = BlendFactor(control & FactorMask),
        .dstColorBlendFactor = BlendFactor((control >> 8) & FactorMask),
        .colorBlendOp = vk::BlendOp::eAdd,
        .srcAlphaBlendFactor = BlendFactor(alpha & FactorMask),
        .dstAlphaBlendFactor = BlendFactor((alpha >> 8) & FactorMask),
        .alphaBlendOp = vk::BlendOp::eAdd,
        // The window's image keeps its alpha of 1, which programs that record it may read.
        .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                          vk::ColorComponentFlagBits::eB,
    };
}

// A draw's blend over a scene in an HDR window. The target's alpha, which none of the game's blends
// reads, holds the share of the scene the draws leave: none under an opaque draw. A draw that
// multiplies the scene keeps the share, as the colour it leaves caps what the present brightens.
vk::PipelineColorBlendAttachmentState SceneBlendState(u32 blend) {
    vk::PipelineColorBlendAttachmentState state = BlendState(blend);
    state.colorWriteMask |= vk::ColorComponentFlagBits::eA;
    if (!state.blendEnable) {
        state.blendEnable = true;
        state.srcColorBlendFactor = vk::BlendFactor::eOne;
        state.dstColorBlendFactor = vk::BlendFactor::eZero;
    }
    state.srcAlphaBlendFactor = vk::BlendFactor::eZero;
    state.dstAlphaBlendFactor = state.dstColorBlendFactor == vk::BlendFactor::eSrcColor
                                    ? vk::BlendFactor::eOne
                                    : state.dstColorBlendFactor;
    return state;
}

vk::Pipeline CreatePipeline(vk::ShaderModule vertex, vk::ShaderModule fragment,
                            const vk::PipelineColorBlendAttachmentState& attachment,
                            vk::RenderPass pass, const OwnProgram* own = nullptr) {
    const auto& dl = g_device->dispatch;
    static constexpr std::array entries{
        vk::SpecializationMapEntry{0, offsetof(OwnProgram, program), sizeof(u32)},
        vk::SpecializationMapEntry{1, offsetof(OwnProgram, source), sizeof(u32)},
        vk::SpecializationMapEntry{2, offsetof(OwnProgram, leaves), sizeof(u32)},
    };
    const vk::SpecializationInfo fixed{.mapEntryCount = static_cast<u32>(entries.size()),
                                       .pMapEntries = entries.data(),
                                       .dataSize = sizeof(OwnProgram),
                                       .pData = own};
    const std::array stages{
        vk::PipelineShaderStageCreateInfo{
            .stage = vk::ShaderStageFlagBits::eVertex, .module = vertex, .pName = "main"},
        vk::PipelineShaderStageCreateInfo{.stage = vk::ShaderStageFlagBits::eFragment,
                                          .module = fragment,
                                          .pName = "main",
                                          .pSpecializationInfo = own != nullptr ? &fixed : nullptr},
    };
    const vk::PipelineVertexInputStateCreateInfo vertex_input{};
    const vk::PipelineInputAssemblyStateCreateInfo assembly{
        .topology = vk::PrimitiveTopology::eTriangleList};
    const vk::PipelineViewportStateCreateInfo viewport{.viewportCount = 1, .scissorCount = 1};
    const vk::PipelineRasterizationStateCreateInfo raster{
        .polygonMode = vk::PolygonMode::eFill,
        .cullMode = vk::CullModeFlagBits::eNone,
        .lineWidth = 1.0f,
    };
    const vk::PipelineMultisampleStateCreateInfo multisample{.rasterizationSamples =
                                                                 vk::SampleCountFlagBits::e1};
    const vk::PipelineDepthStencilStateCreateInfo depth{};
    const vk::PipelineColorBlendStateCreateInfo blend_state{.attachmentCount = 1,
                                                            .pAttachments = &attachment};
    const std::array dynamic{vk::DynamicState::eViewport, vk::DynamicState::eScissor};
    const vk::PipelineDynamicStateCreateInfo dynamic_state{
        .dynamicStateCount = static_cast<u32>(dynamic.size()), .pDynamicStates = dynamic.data()};
    const BuildNote note{vertex, fragment};
    const auto [result, pipeline] =
        g_device->device.createGraphicsPipeline(g_device->pipeline_cache,
                                                {
                                                    .stageCount = static_cast<u32>(stages.size()),
                                                    .pStages = stages.data(),
                                                    .pVertexInputState = &vertex_input,
                                                    .pInputAssemblyState = &assembly,
                                                    .pViewportState = &viewport,
                                                    .pRasterizationState = &raster,
                                                    .pMultisampleState = &multisample,
                                                    .pDepthStencilState = &depth,
                                                    .pColorBlendState = &blend_state,
                                                    .pDynamicState = &dynamic_state,
                                                    .layout = g_layout,
                                                    .renderPass = pass,
                                                },
                                                nullptr, dl);
    if (result != vk::Result::eSuccess) {
        LogNoPipeline(result);
        return {};
    }
    return pipeline;
}

// The pipeline of a draw into the screen's target.
vk::Pipeline BackPipeline(const Scene::ScreenCall& call, bool over_scene) {
    const u32 blend = std::min<u32>(call.blend, Scene::ScreenBlends - 1);
    const vk::Pipeline general = (over_scene ? g_scene_pipelines : g_back_pipelines)[blend];
    // Not on Intel's Windows driver: an Ice Lake GPU froze in a build that first made pipelines
    // while it drew frames.
    if (g_device->driver_id == vk::DriverId::eIntelProprietaryWindows) {
        return general;
    }
    const OwnProgram own{
        .program = call.program,
        .source = call.luma != 0                             ? SourceMovie
                  : call.texture == Scene::ScreenTextureHeld ? SourceHeld
                                                             : SourceTexture,
        .leaves = Leaves(blend),
    };
    const auto [made, added] = g_own_pipelines.try_emplace(own.program | (own.source << 8) |
                                                           (blend << 16) | (u32{over_scene} << 24));
    std::atomic<VkPipeline>& pipeline = made->second;
    if (added) {
        LOG_INFO(Render_Vulkan,
                 "GRRport: 2D program {:#x} drawn first: source {}, blend {}, sampler {}, "
                 "texture {}",
                 own.program, own.source, blend, call.sampler, call.texture);
        g_making = true;
        Pipelines::Later([&pipeline, own, blend, over_scene] {
            pipeline = CreatePipeline(g_vertex, g_fragment,
                                      over_scene ? SceneBlendState(blend) : BlendState(blend),
                                      g_load_passes[0], &own);
        });
    }
    if (const VkPipeline ready = pipeline; ready != nullptr) {
        return ready;
    }
    return general;
}

// How far from a pixel Map1's two samples lie, in texture coordinates: with 1 / sqrt(6) texels they
// spread the texture as far as the cubic B-spline.
std::array<float, 2> Spread(const Scene::ScreenCall& call) {
    vk::Extent2D size = g_held_extent;
    if (call.texture != Scene::ScreenTextureHeld) {
        size = Textures::Extent(call.luma != 0 ? call.luma : call.texture);
    }
    const float part =
        call.luma != 0 ? ((call.crop >> 16) - (call.crop & 0xffff)) / 65535.0f : 1.0f;
    constexpr float Texels = 0.408248f;
    return {Texels / std::max(size.width * part, 1.0f), Texels / std::max(size.height, 1u)};
}

// The mask's first clear, which leaves it in the shader-read layout the passes expect.
void ClearMask(vk::CommandBuffer cmd) {
    const auto& dl = g_device->dispatch;
    const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
    vk::ImageMemoryBarrier barrier{
        .dstAccessMask = vk::AccessFlagBits::eTransferWrite,
        .oldLayout = vk::ImageLayout::eUndefined,
        .newLayout = vk::ImageLayout::eTransferDstOptimal,
        .image = g_mask_target.image,
        .subresourceRange = range,
    };
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTopOfPipe, vk::PipelineStageFlagBits::eTransfer,
                        {}, {}, {}, barrier, dl);
    cmd.clearColorImage(g_mask_target.image, vk::ImageLayout::eTransferDstOptimal,
                        vk::ClearColorValue{std::array<float, 4>{}}, range, dl);
    barrier.srcAccessMask = vk::AccessFlagBits::eTransferWrite;
    barrier.dstAccessMask =
        vk::AccessFlagBits::eShaderRead | vk::AccessFlagBits::eColorAttachmentWrite;
    barrier.oldLayout = vk::ImageLayout::eTransferDstOptimal;
    barrier.newLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer,
                        vk::PipelineStageFlagBits::eFragmentShader |
                            vk::PipelineStageFlagBits::eColorAttachmentOutput,
                        {}, {}, {}, barrier, dl);
}

} // namespace

vk::BlendFactor BlendFactor(u32 factor) {
    constexpr std::array factors{
        vk::BlendFactor::eZero,     vk::BlendFactor::eOne,
        vk::BlendFactor::eSrcColor, vk::BlendFactor::eOneMinusSrcColor,
        vk::BlendFactor::eSrcAlpha, vk::BlendFactor::eOneMinusSrcAlpha,
        vk::BlendFactor::eDstAlpha, vk::BlendFactor::eOneMinusDstAlpha,
        vk::BlendFactor::eDstColor, vk::BlendFactor::eOneMinusDstColor,
    };
    return factors[factor];
}

u32 BlendControl(u64 device) {
    const bool separate =
        Read<u32>(device + DeviceColourBlend) != Read<u32>(device + DeviceAlphaBlend);
    return (Read<u32>(device + DeviceBlend) & ~SeparateAlpha) | (separate ? SeparateAlpha : 0);
}

bool Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    g_module_base = module_base;
    const auto ok = [](Hooks::Result r) {
        return r == Hooks::Result::Hooked || r == Hooks::Result::Chained;
    };
    if (!ok(Hooks::ObserveEntry(module_base, Draw, c, capacity, &OnDraw, 0)) ||
        !ok(Hooks::ObserveEntry(module_base, DrawIndexed, c, capacity, &OnDraw, 1))) {
        LOG_ERROR(Render_Vulkan, "GRRport: the device wrapper's draws are not the expected code");
        return false;
    }
    if (!ok(Hooks::Return(module_base, MovieFlipWait))) {
        LOG_ERROR(Render_Vulkan, "GRRport: the movie player's flip wait is not the expected code");
    }
    using namespace Xbyak::util;
    g_target_scale = reinterpret_cast<float*>(const_cast<u8*>(c.getCurr()));
    constexpr std::array<float, 4> Same{1.0f, 1.0f, 1.0f, 1.0f};
    c.db(reinterpret_cast<const u8*>(Same.data()), sizeof(Same));
    const u8* const stub = c.getCurr();
    const auto at = [module_base](u64 address) {
        return reinterpret_cast<const void*>(module_base + address - ImageBase);
    };
    c.call(at(SceneCamera));
    for (int row = 0; row < 4; row++) {
        c.vmulps(Xbyak::Xmm(row), Xbyak::Xmm(row), ptr[rip + g_target_scale]);
        c.vmovups(ptr[rax + row * 16], Xbyak::Xmm(row));
    }
    c.jmp(at(TargetCamera.address + TargetCamera.size), Xbyak::CodeGenerator::T_NEAR);
    if (!ok(Hooks::Replace(module_base, TargetCamera, c, capacity, stub))) {
        LOG_ERROR(Render_Vulkan, "GRRport: the rings at targets are not the expected code");
    }
    const u8* const pixel = c.getCurr();
    c.vmulss(xmm1, xmm1, ptr[rip + g_target_scale]);
    c.vdivss(xmm1, xmm1, ptr[rip + (g_target_scale + 1)]);
    c.vmulss(xmm1, xmm1, xmm2);
    c.vaddss(xmm1, xmm1, xmm2);
    c.jmp(at(TargetPixel.address + TargetPixel.size), Xbyak::CodeGenerator::T_NEAR);
    if (!ok(Hooks::Replace(module_base, TargetPixel, c, capacity, pixel))) {
        LOG_ERROR(Render_Vulkan, "GRRport: the search for targets is not the expected code");
    }
    if (!ok(Hooks::ObserveReturn(module_base, DemoEffects, c, capacity, &OnDemoEffects, 0))) {
        LOG_ERROR(Render_Vulkan, "GRRport: the cutscenes' effects are not the expected code");
    }
    for (const LimitLoad& load : LimitLoads) {
        const u64 distance = module_base + load.distance - ImageBase;
        if (Read<u32>(distance) == load.expected) {
            std::memcpy(reinterpret_cast<void*>(distance), &load.moved, sizeof(load.moved));
            Core::Recompiled::Rewritten(distance, sizeof(load.moved));
        }
    }
    return true;
}

void ShowBoxes(float scroll, std::vector<Box> boxes, Menu menu) {
    constexpr u32 Passes = 3;
    std::scoped_lock lock{g_page_mutex};
    g_next_page = {scroll, std::move(boxes), menu, Passes};
}

std::array<float, 2> FromWindow(float x, float y) {
    const u32 shape = g_shape.load(std::memory_order_relaxed);
    const Window::Size window = Window::PixelSize();
    if (shape == 0 || window.width == 0 || window.height == 0) {
        return {};
    }
    // As the renderer fits the picture into the window (FitPicture), and Begin its layer into that.
    const float aspect = static_cast<float>(shape >> 16) / static_cast<float>(shape & 0xffff);
    const float width = static_cast<float>(window.width);
    const float height = static_cast<float>(window.height);
    const float wider = width / (height * aspect);
    const float shown_width = wider > 1.01f ? height * aspect : width;
    const float shown_height = wider < 1.0f / 1.01f ? width / aspect : height;
    const float layer = std::min(shown_width / LayoutAspect, shown_height);
    const float wide = aspect / LayoutAspect;
    const bool fits = std::abs(wide - 1.0f) >= 0.01f;
    const float layer_width = fits ? layer * LayoutAspect : shown_width;
    const float layer_height = fits ? layer : shown_height;
    return {((x - width / 2) / layer_width + 0.5f) * 960.0f,
            ((y - height / 2) / layer_height + 0.5f) * 540.0f};
}

void Begin(u8* slot, Scene::Header& header) {
    const u64 graphics = Read<u64>(g_module_base + Graphics - ImageBase);
    if (graphics == 0) {
        return;
    }
    const u32 index = Read<u32>(graphics + BackBufferIndex);
    const u64 colour = graphics + BackBuffers + u64{index} * BackBufferBytes + TargetColour;
    g_back_buffer = Read<u32>(colour);
    header.screen_size = Read<std::array<u16, 2>>(colour + ColourSize);
    g_shape.store((u32{header.screen_size[0]} << 16) | header.screen_size[1],
                  std::memory_order_relaxed);
    const float wide = header.screen_size[0] / (header.screen_size[1] * LayoutAspect);
    // The patches' 16:9 sizes come in whole steps of 8 pixels.
    SetFit(std::abs(wide - 1.0f) < 0.01f
               ? std::array{1.0f, 1.0f}
               : std::array{std::min(1.0f / wide, 1.0f), std::min(wide, 1.0f)});
    g_slot = slot;
    g_header = &header;
    g_title = Title::No;
    g_art.clear();
    g_active = true;
    g_passes++;
    g_page_drawn = false;
    g_page_texts.clear();
    std::scoped_lock lock{g_page_mutex};
    if (g_next_page.passes != 0) {
        g_next_page.passes--;
        g_page = g_next_page;
    } else {
        g_page = {};
    }
}

void End() {
    if (!g_active) {
        return;
    }
    if (!g_page_drawn) {
        DrawPage();
    }
    DrawTriangles(MenuMouse::Cursor());
    Buttons::EndLayer();
    g_active = false;
    g_peak_draws = std::max(g_peak_draws, g_header->screen_draws);
    g_peak_words = std::max(g_peak_words, g_header->screen_words);
    if (g_passes % ReportPasses == 0) {
        Report();
    }
}

void Rebind(vk::Buffer ring, const Scene::Layout& layout) {
    const vk::DescriptorBufferInfo draws{ring, 0,
                                         layout.size.screen_draws * sizeof(Scene::ScreenDraw)};
    const vk::DescriptorBufferInfo data{ring, 0, layout.size.screen_words * 4ull};
    const std::array writes{
        vk::WriteDescriptorSet{.dstSet = g_set,
                               .dstBinding = 0,
                               .descriptorCount = 1,
                               .descriptorType = vk::DescriptorType::eStorageBufferDynamic,
                               .pBufferInfo = &draws},
        vk::WriteDescriptorSet{.dstSet = g_set,
                               .dstBinding = 1,
                               .descriptorCount = 1,
                               .descriptorType = vk::DescriptorType::eStorageBufferDynamic,
                               .pBufferInfo = &data},
    };
    g_device->device.updateDescriptorSets(writes, {}, g_device->dispatch);
}

bool Create(const Device& device, Memory& memory, bool hdr) {
    g_device = &device;
    g_memory = &memory;
    const auto& dl = device.dispatch;
    g_load_passes = {CreatePass(vk::Format::eR8G8B8A8Srgb),
                     CreatePass(vk::Format::eR8G8B8A8Srgb, vk::ImageLayout::eUndefined)};
    g_mask_pass = CreatePass(vk::Format::eR8Unorm);
    constexpr auto Attachment = vk::ImageLayout::eColorAttachmentOptimal;
    g_window_passes = {
        CreatePass(vk::Format::eR8G8B8A8Srgb, Attachment, Attachment),
        CreatePass(vk::Format::eR8G8B8A8Srgb, vk::ImageLayout::eUndefined, Attachment)};
    // The game reads the mask by point (S# XY filters 0) and clamps it.
    g_mask_sampler = CreateSampler(vk::Filter::eNearest, vk::SamplerAddressMode::eClampToEdge);
    // By Scene::ScreenSampler bits: repeated or clamped, filtered or by point.
    g_samplers = {
        CreateSampler(vk::Filter::eLinear, vk::SamplerAddressMode::eRepeat),
        CreateSampler(vk::Filter::eLinear, vk::SamplerAddressMode::eClampToEdge),
        CreateSampler(vk::Filter::eNearest, vk::SamplerAddressMode::eRepeat),
        g_mask_sampler,
    };
    if (!g_load_passes[0] || !g_load_passes[1] || !g_mask_pass || !g_window_passes[0] ||
        !g_window_passes[1] || !g_mask_sampler || !g_samplers[0] || !g_samplers[1] ||
        !g_samplers[2] || !CreateSet()) {
        return false;
    }
    const std::array set_layouts{Textures::SetLayout(), g_set_layout};
    const vk::PushConstantRange range{
        .stageFlags = vk::ShaderStageFlagBits::eFragment,
        .size = sizeof(PushConstants),
    };
    g_layout = device.device
                   .createPipelineLayout({.setLayoutCount = static_cast<u32>(set_layouts.size()),
                                          .pSetLayouts = set_layouts.data(),
                                          .pushConstantRangeCount = 1,
                                          .pPushConstantRanges = &range},
                                         nullptr, dl)
                   .value;
    if (!g_layout) {
        return false;
    }
    g_vertex = CreateModule(*g_device, GRR_SCREEN_VERT);
    g_fragment = CreateModule(*g_device, GRR_SCREEN_FRAG);
    const vk::ShaderModule mask = CreateModule(*g_device, GRR_SCREEN_MASK_FRAG);
    bool built = g_vertex && g_fragment && mask;
    for (u32 blend = 0; built && blend < Scene::ScreenBlends; blend++) {
        g_back_pipelines[blend] =
            CreatePipeline(g_vertex, g_fragment, BlendState(blend), g_load_passes[0]);
        built = static_cast<bool>(g_back_pipelines[blend]);
        if (built && hdr) {
            g_scene_pipelines[blend] =
                CreatePipeline(g_vertex, g_fragment, SceneBlendState(blend), g_load_passes[0]);
            built = static_cast<bool>(g_scene_pipelines[blend]);
        }
    }
    if (built) {
        g_mask_pipeline =
            CreatePipeline(g_vertex, mask, BlendState(Scene::ScreenBlendNone), g_mask_pass);
        built = static_cast<bool>(g_mask_pipeline);
    }
    device.device.destroyShaderModule(mask, nullptr, dl);
    if (!built) {
        LOG_ERROR(Render_Vulkan, "GRRport: no pipelines for the 2D pass");
    }
    return built;
}

vk::RenderPass LoadPass() {
    return g_load_passes[0];
}

vk::RenderPass WindowPass(bool first) {
    return g_window_passes[first];
}

bool CreateMask(vk::Extent2D extent) {
    const auto& dl = g_device->dispatch;
    g_device->device.destroyFramebuffer(g_mask_framebuffer, nullptr, dl);
    g_mask_framebuffer = nullptr;
    g_memory->Destroy(g_mask_target);
    // As the game's (FUN_005b61e0): half the back buffer, its height rounded up to 32 lines.
    g_mask_target = g_memory->CreateImage(
        vk::Format::eR8Unorm, {extent.width / 2, (extent.height / 2 + 31) / 32 * 32},
        vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled |
            vk::ImageUsageFlagBits::eTransferDst,
        vk::ImageAspectFlagBits::eColor);
    if (!g_mask_target.image) {
        return false;
    }
    g_mask_cleared = false;
    g_mask_framebuffer = g_device->device
                             .createFramebuffer(
                                 {
                                     .renderPass = g_mask_pass,
                                     .attachmentCount = 1,
                                     .pAttachments = &g_mask_target.view,
                                     .width = g_mask_target.extent.width,
                                     .height = g_mask_target.extent.height,
                                     .layers = 1,
                                 },
                                 nullptr, dl)
                             .value;
    const vk::DescriptorImageInfo mask{
        .sampler = g_mask_sampler,
        .imageView = g_mask_target.view,
        .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
    };
    g_device->device.updateDescriptorSets(
        vk::WriteDescriptorSet{.dstSet = g_set,
                               .dstBinding = 2,
                               .descriptorCount = 1,
                               .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                               .pImageInfo = &mask},
        {}, dl);
    return static_cast<bool>(g_mask_framebuffer);
}

void SetHeldFrame(vk::ImageView view, vk::Extent2D extent) {
    g_held_extent = extent;
    // As the game's sampler for it: a panel's cubic filter wraps past the frame's rim.
    const vk::DescriptorImageInfo held{
        .sampler = g_samplers[0],
        .imageView = view,
        .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
    };
    g_device->device.updateDescriptorSets(
        vk::WriteDescriptorSet{.dstSet = g_set,
                               .dstBinding = 8,
                               .descriptorCount = 1,
                               .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                               .pImageInfo = &held},
        {}, g_device->dispatch);
}

u32 Cover(const SceneRing::Packet& packet) {
    const auto& calls = SceneRing::ListsOf(packet.slot).screen_calls;
    for (u32 i = packet.header->screen_draws; i > 0; i--) {
        const Scene::ScreenCall& call = calls[i - 1];
        if (call.covers && call.target == Scene::ScreenTargetBack &&
            (call.queued == 0 || Textures::Uploaded(call.queued))) {
            return i;
        }
    }
    return 0;
}

bool CanRepeat(const SceneRing::Packet& packet) {
    const auto& calls = SceneRing::ListsOf(packet.slot).screen_calls;
    const auto writes = [](const Scene::ScreenCall& call) {
        return call.target == Scene::ScreenTargetMask;
    };
    const auto first = std::ranges::find_if(calls, [&](const Scene::ScreenCall& call) {
        return writes(call) || (call.program & Masked) != 0;
    });
    return first == calls.end() || (writes(*first) && first->covers) ||
           std::ranges::none_of(calls, writes);
}

void Record(vk::CommandBuffer cmd, const SceneRing::Packet& packet, bool window,
            vk::Framebuffer framebuffer, vk::Extent2D extent, bool over_scene, u32 cover) {
    const Scene::Header& header = *packet.header;
    const auto& dl = g_device->dispatch;
    if (!g_mask_cleared) {
        ClearMask(cmd);
        g_mask_cleared = true;
    }
    if (header.screen_draws == 0) {
        return;
    }
    if (g_making && Pipelines::Done()) {
        Pipelines::Wait();
        g_making = false;
    }
    const std::array sets{Textures::Set(), g_set};
    const std::array dynamic{static_cast<u32>(packet.offset + header.layout.screen_draws),
                             static_cast<u32>(packet.offset + header.layout.screen_data)};
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, g_layout, 0, sets, dynamic, dl);
    PushConstants constants{.pixel = {1.0f / extent.width, 1.0f / extent.height,
                                      static_cast<float>(header.screen_size[0]) / extent.width,
                                      static_cast<float>(header.screen_size[1]) / extent.height}};
    const auto& calls = SceneRing::ListsOf(packet.slot).screen_calls;
    const auto hidden = [&](u32 i) {
        return i + 1 < cover && calls[i].target == Scene::ScreenTargetBack;
    };
    const auto& passes = window ? g_window_passes : g_load_passes;
    bool first = cover != 0;
    for (u32 i = 0; i < header.screen_draws;) {
        if (hidden(i)) {
            i++;
            continue;
        }
        // A run of draws into one target: the screen's target or the mask.
        const u32 target = calls[i].target;
        const bool back = target == Scene::ScreenTargetBack;
        const vk::Extent2D size = back ? extent : g_mask_target.extent;
        cmd.beginRenderPass(
            {
                .renderPass = back ? passes[std::exchange(first, false)] : g_mask_pass,
                .framebuffer = back ? framebuffer : g_mask_framebuffer,
                .renderArea = {.extent = size},
            },
            vk::SubpassContents::eInline, dl);
        const vk::Extent2D middle{std::min(size.width, size.height * 16 / 9),
                                  std::min(size.height, size.width * 9 / 16)};
        const std::array areas{
            vk::Rect2D{.extent = size},
            vk::Rect2D{{static_cast<s32>((size.width - middle.width) / 2),
                        static_cast<s32>((size.height - middle.height) / 2)},
                       middle},
            vk::Rect2D{{0, static_cast<s32>((size.height - middle.height) / 2 +
                                            middle.height * PageRows[0] / 540.0f)},
                       {size.width,
                        static_cast<u32>(middle.height * (PageRows[1] - PageRows[0]) / 540.0f)}},
        };
        u32 area = 0;
        cmd.setScissor(0, areas[0], dl);
        // A negative height puts clip space's +y at the top.
        const vk::Viewport viewport{
            .y = static_cast<float>(size.height),
            .width = static_cast<float>(size.width),
            .height = -static_cast<float>(size.height),
            .maxDepth = 1.0f,
        };
        cmd.setViewport(0, viewport, dl);
        vk::Pipeline bound;
        for (; i < header.screen_draws && calls[i].target == target && !hidden(i); i++) {
            const Scene::ScreenCall& call = calls[i];
            if (call.queued != 0 && !Textures::Uploaded(call.queued)) {
                g_waiting++;
                continue;
            }
            const vk::Pipeline pipeline = back ? BackPipeline(call, over_scene) : g_mask_pipeline;
            if (pipeline != bound) {
                cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline, dl);
                bound = pipeline;
            }
            const u32 shown = call.scrolled ? 2u : u32{call.inside} & header.screen_inside;
            if (shown != area) {
                area = shown;
                cmd.setScissor(0, areas[area], dl);
            }
            if (call.program % 16 == Scene::ScreenPixelMap1) {
                constants.spread = Spread(call);
            }
            constants.program = call.program;
            constants.texture = call.texture;
            constants.sampler = call.sampler;
            constants.luma = call.luma;
            constants.crop = call.crop;
            constants.colmat = call.colmat;
            constants.constants = call.constants;
            cmd.pushConstants(g_layout, vk::ShaderStageFlagBits::eFragment, 0, sizeof(constants),
                              &constants, dl);
            cmd.draw(call.count, 1, 0, i, dl);
        }
        cmd.endRenderPass(dl);
    }
}

} // namespace GrrPort::Grr::Screen
