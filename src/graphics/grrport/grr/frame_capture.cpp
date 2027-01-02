// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <functional>
#include <numeric>
#include <span>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>
#include <fmt/format.h>

#include "common/logging/log.h"
#include "common/thread.h"
#include "common/x86_vectors.h"
#include "graphics/grrport/grr/exposure.h"
#include "graphics/grrport/grr/field_of_view.h"
#include "graphics/grrport/grr/frame_capture.h"
#include "graphics/grrport/grr/game_work.h"
#include "graphics/grrport/grr/low_latency.h"
#include "graphics/grrport/grr/meshes.h"
#include "graphics/grrport/grr/motion.h"
#include "graphics/grrport/grr/particles.h"
#include "graphics/grrport/grr/renderer.h"
#include "graphics/grrport/grr/scene.h"
#include "graphics/grrport/grr/scene_ring.h"
#include "graphics/grrport/grr/screen.h"
#include "graphics/grrport/grr/textures.h"
#include "graphics/grrport/hooks.h"
#include "graphics/grrport/settings.h"

namespace GrrPort::Grr::FrameCapture {

namespace {

// Asks for bytes from address on.
void Fetch(u64 address, u32 bytes) {
    for (u64 line = address & ~63ull; line < address + bytes; line += 64) {
        __builtin_prefetch(reinterpret_cast<const void*>(line));
    }
}

// Whether value is one of a few, tested in place: the library's find is a call for each.
template <typename T, size_t N>
bool Holds(const std::array<T, N>& few, T value) {
    bool held = false;
    for (const T one : few) {
        held |= one == value;
    }
    return held;
}

// FUN_00428de0(result, renderer, frame packet) draws the 3D frame from the packet.
constexpr Hooks::Entry DrawFrame{0x428de0, 6, Hooks::FramePrologue};
// The render thread's frame (FUN_005f9180): the 3D frame (FUN_00428de0, through FUN_0041f0d0)
// when its flags hold 2, then the 2D pass (FUN_00467a20) when they hold 4, then the frame's end. A
// frame's scene is published at its end, with the 2D pass's draws.
constexpr Hooks::Entry RenderFrame{0x5f9180, 6, Hooks::FramePrologue};
constexpr Hooks::Entry ScreenPass{0x467a20, 6, Hooks::FramePrologue};

// The frame packet as FUN_0066cfc0 leaves it before the frame. The camera block's view-projection
// and eye; the render queue: its 8-byte keys {category << 24 | order, item offset / 16}, their
// count, the item memory and each category's count of keys; the two blocks of the frame's
// constant memory (FUN_0066c450); its number.
constexpr u64 ViewProj = 0x140;
constexpr u64 CameraPosition = 0x1c0;
constexpr u64 PacketFrame = 0x2c00;
constexpr u64 QueueCount = 0x2c0c;
constexpr u64 Items = 0x2c20;
constexpr u64 Keys = 0x2c28;
// The frame's pixel constants {constant block, offset, size}: the scene's light, and the point
// lights (FUN_0066a710 makes room for 0x420 bytes in the frame's constant memory, records of
// position and range, then colour, 32 bytes a light; FUN_0066f9a0 binds them for G_BG_Main_PL).
constexpr u64 LightConstants = 0x2cd0;
// The characters' shadow, which FUN_00675560 binds to the pixel programs' constant buffer 6 after
// the shadow pass and G_CH_Main_2's programs read: the frame's vertex constants {constant block,
// offset, size} hold, from row 8, the matrix from the world to the shadow's coordinates (its w
// the camera's depth; Reflection_gso first adds the eye, row 12, to the items' world relative to
// it); the frame packet the split of the
// cascades by that depth, each cascade's second matrix (texture coordinates: x and y scales and
// offsets at +0, +0x14, +0x30, +0x34).
constexpr u64 FrameVertexConstants = 0x2cb8;
constexpr u32 CharacterShadowRow = 8;
// Row 13 of the frame's vertex constants: every vertex program adds it, times the clip w, to the
// world position it takes through the shadow matrix (G_BG_Main_vso and the rest). The shadow
// pass's polygon offset scale (FUN_00674b30: this times 16, with the offset 1).
constexpr u32 ShadowOffsetRow = 13;
constexpr u64 CasterSlopeBias = 0x2a30;
constexpr u64 ShadowSplit = 0x8a0;
constexpr u64 CascadeTexture = 0x8f0;
// The shadow maps' texels a side in the order of Settings::Quality.
constexpr std::array<u32, 6> ShadowSizes{6144, 4096, Scene::ShadowSize, 1536, 512, 128};
constexpr u32 LowShadowSize = ShadowSizes[static_cast<u32>(Settings::Quality::Low)];
constexpr u64 PointLightConstants = 0x2d10;
constexpr u32 PointLightBytes = 0x420;
constexpr u32 PointLightRecordBytes = 32;
// The colour the scene is cleared to (FUN_00671600), in sRGB.
constexpr u64 ClearColour = 0x14;
// The composite's settings (FUN_00672380): the characters' tone factor and bloom scale, the bloom
// switch and colour, the contour switch, colour, alpha and strength, the tone curve's switch and
// value, the correction's switch, its gains and saturation, and the exposure curve's switch.
constexpr u64 CharacterTone = 0x360;
constexpr u64 CharacterBloom = 0x364;
constexpr u64 BloomOn = 0x3c0;
constexpr u64 BloomColour = 0x3c4;
constexpr u64 InkOn = 0x3d8;
constexpr u64 InkColour = 0x3dc;
constexpr u64 InkAlpha = 0x3e8;
constexpr u64 InkStrength = 0x3f4;
// The target set the frame's composite goes to instead of the window (FUN_00428de0), 0 for the
// window.
constexpr u64 CaptureTarget = 0x4c70;
constexpr u64 ToneOn = 0x3f8;
constexpr u64 Tone = 0x3fc;
constexpr u64 CorrectionOn = 0x400;
constexpr u64 CorrectionGains = 0x404;
constexpr u64 Saturation = 0x410;
constexpr u64 ExposureOn = 0x414;
// The sky pass's settings (FUN_006759f0): the camera's near and far planes, the sky's brightness,
// the fog switch, its colour, where it starts and ends, where the sky starts and ends showing
// through it, its curve, and where the ink contours start and end fading; whether the frame runs
// the pass (FUN_00428de0).
constexpr u64 CameraNear = 0x130;
constexpr u64 CameraFar = 0x134;
constexpr u64 SkyBrightness = 0x38c;
constexpr u64 FogOn = 0x39c;
constexpr u64 FogColour = 0x3a0;
constexpr u64 FogStart = 0x3ac;
constexpr u64 FogEnd = 0x3b0;
constexpr u64 FogCurve = 0x3b4;
constexpr u64 SkyStart = 0x3b8;
constexpr u64 SkyEnd = 0x3bc;
constexpr u64 InkFadeStart = 0x3ec;
constexpr u64 InkFadeEnd = 0x3f0;
constexpr u64 SkyOn = 0x4bf4;
// The anti-aliasing's switch (FUN_00650c90 runs FUN_00650cb0 when it is 2), a game global.
constexpr u64 PostAntiAliasing = 0x19e832c;
constexpr u32 PostAntiAliasingOn = 2;
// The bloom's blurs across and down (FUN_00670e20), a game global.
constexpr u64 BloomBlurs = 0x19e8344;
// SSAO's globals (FUN_00652800 and its passes): its switch and its camera-space depth's (bytes);
// the blur's passes across and down; the radius, the bias, Apply's strength and offset (floats);
// the blur's edge divisor (an integer); and the projection it inverts (frame packet +0xb0).
constexpr u64 SsaoOn = 0x19e8310;
constexpr u64 SsaoDepth = 0x19e8311;
constexpr u64 SsaoBlurs = 0x19e8314;
constexpr u64 SsaoRadius = 0x19e8318;
constexpr u64 SsaoBias = 0x19e831c;
constexpr u64 SsaoStrength = 0x19e8320;
constexpr u64 SsaoOffset = 0x19e8324;
constexpr u64 SsaoEdge = 0x19e8328;
constexpr u64 Projection = 0xb0;
// The depth of field's globals (FUN_00650080): its switch (a byte), its focus distance and range.
constexpr u64 DofOn = 0x19e8338;
constexpr u64 DofFocus = 0x19e833c;
constexpr u64 DofRange = 0x19e8340;
// The renderer's exposure factors, which the auto exposure pass sets, and its white.
constexpr u64 RendererExposure = 0xfd7c;
// The auto exposure object (FUN_006732b0), its result target's memory holder (FUN_00673170) and its
// count of the frames that take the measure as it is.
constexpr u64 AutoExposure = 0xab70;
constexpr u64 ExposureResult = 0x78;
constexpr u64 ExposureDirect = 0x720;
// The key the pass scales the mean by.
constexpr u64 PacketExposureKey = 0x428;
constexpr u64 RendererWhite = 0xb2a0;
constexpr u64 ConstantBlock = 0x2c48;
constexpr u64 OverflowBlock = 0x2c60;
constexpr u64 CategoryCounts = 0x4b58;
constexpr size_t Categories = 0x46;

// An item: its class's vtable, its instance count, its draw object (FUN_00669830), the skin's
// vertex binding of a skinned item, the descriptor {constant block, offset, size} of its bones
// (VS slot 2, FUN_00670730) and of its vertex constants.
constexpr u64 ItemVariant = 0xa;
constexpr u32 CharacterVariantBits = 0x1f;
constexpr u64 ItemInstances = 0x12;
constexpr u64 ItemDrawObject = 0x18;
constexpr u64 ItemSkin = 0x28;
constexpr u64 ItemBones = 0x30;
constexpr u64 ItemConstants = 0x48;
// A bone: 3 rows of 4 floats.
constexpr u32 BoneBytes = 48;
// The characters' vertex constants (G_CH_Main_2, categories 0x1c and 0x1d): 3 rows of a World
// relative to the camera, which lights them, then the World * ViewProj their geometry shader
// applies to the skinned position.
constexpr u64 CharacterWorldViewProj = 48;
// Palettes a frame copies once however many items draw with them.
constexpr u32 PaletteCache = 64;

// A draw object, as FUN_00670750 draws it: its mesh, how many times the draw repeats, and the
// index range: the base, the first index after it and the count.
constexpr u64 DrawMesh = 0x18;
constexpr u64 DrawRepeats = 0x2c;
constexpr u64 DrawIndexBase = 0x30;
constexpr u64 DrawFirstIndex = 0x90;
constexpr u64 DrawIndexCount = 0x94;

// The item classes whose draw (vtable +0x10, called by FUN_006765e0) passes the item to
// FUN_00670750, itself or in every case of a switch on the item's +0xa bits: their vtable and that
// draw, read from the executable's relocations, and the item field of the texture the draw binds to
// slot 1 (FUN_00413180), 0 when it binds none there.
struct MeshItemClass {
    u64 vtable;
    u64 draw;
    u64 texture;
};
constexpr std::array<MeshItemClass, 48> MeshItemClasses{{
    {0x1ac6d90, 0x12447f0, 0x78}, {0x1ac6df0, 0x1244c90, 0},    {0x1ac6e20, 0x1245340, 0x78},
    {0x1ac6e50, 0x1245bd0, 0x78}, {0x1ac6e80, 0x1245e10, 0x78}, {0x1ac6eb0, 0x1246560, 0x78},
    {0x1ac6ee0, 0x1246f50, 0x78}, {0x1ac6f10, 0x12480c0, 0x78}, {0x1ac6f40, 0x1249440, 0x78},
    {0x1ac6f70, 0x1249640, 0x78}, {0x1ac6fa0, 0x12499f0, 0x78}, {0x1ac6fd0, 0x1249f90, 0x78},
    {0x1ac7000, 0x124b600, 0x78}, {0x1ac7030, 0x124b890, 0x78}, {0x1ac7070, 0x124cdf0, 0x78},
    {0x1ac70a0, 0x124e540, 0xd0}, {0x1ac7100, 0x124e5b0, 0},    {0x1ac7130, 0x124e720, 0},
    {0x1ac7190, 0x124e790, 0x78}, {0x1ac71c0, 0x1250180, 0x78}, {0x1ac7220, 0x12505b0, 0x78},
    {0x1ac7250, 0x1252220, 0x78}, {0x1ac72e0, 0x1252550, 0x78}, {0x1ac7310, 0x1252c00, 0x78},
    {0x1ac7340, 0x1253440, 0x80}, {0x1ac7370, 0x1253630, 0x80}, {0x1ac73a0, 0x1253b20, 0x78},
    {0x1ac73d0, 0x12544b0, 0},    {0x1ac7400, 0x1254600, 0},    {0x1ac7430, 0x1254a50, 0x78},
    {0x1ac7460, 0x12553d0, 0x78}, {0x1ac7490, 0x12556e0, 0x78}, {0x1ac74f0, 0x12568d0, 0},
    {0x1ac7520, 0x1256c40, 0},    {0x1ac7550, 0x1256e10, 0},    {0x1ac75b0, 0x1256ee0, 0x78},
    {0x1ac75e0, 0x12570d0, 0x78}, {0x1ac7610, 0x12572c0, 0x78}, {0x1ac7640, 0x1257630, 0x78},
    {0x1ac7670, 0x1257d50, 0x78}, {0x1ac76a0, 0x1257e40, 0x78}, {0x1ac76d0, 0x12589a0, 0},
    {0x1ac7700, 0x1258d60, 0},    {0x1ac7730, 0x1258df0, 0},    {0x1ac7760, 0x1258e40, 0x80},
    {0x1ac7790, 0x1258f00, 0x80}, {0x1ac77c0, 0x1259370, 0x78}, {0x1adc4c0, 0x12cc270, 0},
}};
static_assert(std::ranges::is_sorted(MeshItemClasses, {}, &MeshItemClass::vtable));
// The classes of the contour shells (G_CH_Contour), drawn by FUN_0124e540, FUN_0124e5b0 and
// FUN_0124e720: when an item is drawn, FUN_0044f820, FUN_0044f5e0 or FUN_0044fa70 writes into its
// vertex constants the plane and the widths its vertex shader pushes the shell out by: the item's
// scale times the plane at +0x90, and times the widths at +0x7c and +0x80. Its pixel shader draws
// the colour of its pixel constants (+0x60) times their alpha; the first class's
// (G_CH_Contour_PT_fso) only where its texture's alpha reaches the first value of its second pixel
// constants (+0xb8). Their geometry programs (G_CH_Contour_gso, G_CH_Contour_PT_gso) split each
// triangle in four when vertex constant 25 is not 0, by the curve in constant 24 (Scene::Draw).
constexpr std::array<u64, 3> ContourClasses{0x1ac70a0, 0x1ac7100, 0x1ac7130};
constexpr u64 CutContourClass = 0x1ac70a0;
constexpr u64 ContourScale = 0x78;
constexpr u64 ContourWidths = 0x7c;
constexpr u64 ContourPlane = 0x90;
constexpr u64 ItemPixelConstants = 0x60;
constexpr u64 ContourCutConstants = 0xb8;
constexpr u64 ContourSplit = 24 * sizeof(float);
constexpr u32 ContourCategory = 0x1e;
// The pixel constants a frame copies for one item, at most: a constant buffer's 64 KB.
constexpr u32 MaxItemPixelRows = 64 * 1024 / 16;
// The character classes (categories 0x1c, 0x2e and 0x1d, G_CH_Main_2): their pixel shaders take
// their texture's colour without its alpha. Their draws (FUN_0124e790, FUN_01250180,
// FUN_012505b0) pick the programs by the item's +0xa bits: the point lights (PL); the reflection,
// whose second texture is the item's +0x88, mixed in (ReflectionM) or, when +0x90 is set, added
// (ReflectionA); Normal, whose normal map is the item's +0x80; Gradation, which reads the
// texture's alpha.
constexpr std::array<u64, 3> CharacterClasses{0x1ac7190, 0x1ac71c0, 0x1ac7220};
// The PT characters' class (category 0x2e, the G_CH_Main_2_*PT programs): cut where the texture's
// alpha times the fifth row's w falls under the first value of the second pixel constants (+0x98).
constexpr u64 CutCharacterClass = 0x1ac71c0;
constexpr u64 CharacterCutConstants = 0x98;
// Class 0x1ac7220's draw (FUN_012505b0) sets the stencil reference to the item's +0x94; the other
// characters keep the pass's 0x80 (FUN_00673c90).
constexpr u64 OwnStencilClass = 0x1ac7220;
constexpr u64 CharacterStencil = 0x94;
constexpr u8 PassStencil = 0x80;
// A character's vertex constants rows 12 and 13: the direction its geometry program
// (G_CH_Main_2_gso) slides the shadow's lookup point along, and the corner of the box it stops at.
constexpr u32 ShadowBoxRow = 12;
// The curve by which the characters' geometry programs (G_CH_Main_2_*gso) split each triangle in
// four, in their vertex constants, and after it the switch for it (Scene::Draw).
constexpr u64 CharacterSplit = 56 * sizeof(float);
// The queue's categories whose geometry programs split: the characters' and the enemies' cores
// (EnemyCoreCategory).
constexpr std::array<u32, 4> SplitCategories{0x1c, 0x1d, 0x2e, 0x35};
// The mesh classes the effect lists hold, drawn among the effects by their own draws: the blended
// characters (category 0x3a, FUN_01252220: G_CH_Main_2's programs without lights or reflection,
// the pixel one its Blend, which takes the item's alpha from the constants at +0x98), their
// contour shells (0x3c, FUN_0124e720) and the blended enemies (0x3b, FUN_012572c0). Each sets
// blend mode 0, which the list keeps after it.
struct ListClass {
    u64 vtable;
    u8 state;
};
constexpr u64 BlendedCharacterClass = 0x1ac7250;
constexpr std::array<ListClass, 4> ListClasses{{
    {0x1ac7130, Scene::ListContourState},
    {BlendedCharacterClass, Scene::ListCharacterState},
    {0x1ac7550, Scene::ListEnemyContourState},
    {0x1ac7610, Scene::ListEnemyState},
}};
constexpr u64 BlendedAlpha = 0x98;
constexpr u32 CharacterLights = 0x10;
constexpr u32 CharacterReflection = 4;
constexpr u32 CharacterNormal = 2;
constexpr u32 CharacterGradation = 8;
constexpr u64 CharacterNormalMap = 0x80;
constexpr u64 ReflectionTexture = 0x88;
constexpr u64 ReflectionAdds = 0x90;
constexpr std::array<u32, 8> ReflectionWords{28, 29, 32, 33, 40, 41, 45, 46};
// The glasses' Reflection variant (G_CH_Glasses_Reflection_*, FUN_0124cfc0): texture slot 2 from
// +0x80, its coordinates moved by the characters' words four dwords further on.
constexpr u32 GlassesReflection = 2;
constexpr u64 GlassesReflectionTexture = 0x80;
constexpr u32 GlassesReflectionShift = 4;
constexpr u64 VtableDraw = 0x10;
// The executable's addresses above are its load address plus this.
constexpr u64 ImageBase = 0x400000;

// The effect lists (FUN_0066a710 sets them up, FUN_00675fb0 adds an item to one): their room, how
// many items were added and their 12-byte entries {the item's offset in the item memory, an order
// byte, a group and a depth key at +6 and +8}, in the order the frame draws them
// (Scene::EffectLists).
constexpr std::array<u64, Scene::EffectLists> EffectListOffsets{0x4a30, 0x4a00, 0x4a10, 0x4a20};
constexpr std::array<u32, Scene::EffectLists> EffectCapacities{512, 512, 64, 8};
constexpr u32 EffectEntryBytes = 12;
// The effect material's class (G_EF_Main, FUN_01253b20): its blend mode and its programs' byte,
// whose bits 5 to 7 are its depth mode, and its textured pixel program's bit. Its vertex constants
// hold World * ViewProj, the texture coordinates' transform (rows 4, 5 and 7), the colour (row 8)
// and the eye in the mesh's space (row 9); its pixel constants the alpha reference, the fresnel's
// borders and the colour scale.
constexpr u64 EffectClass = 0x1ac73a0;
constexpr u64 EffectBlend = 0x80;
constexpr u64 EffectPrograms = 0x82;
constexpr u32 EffectTex = 2;
constexpr u32 EffectDepthShift = 5;
constexpr std::array<u32, 5> EffectVertexRows{4, 5, 7, 8, 9};
constexpr u32 EffectVertexBytes = 10 * 16;
// The deform effect's class (G_EF_Deform, FUN_01252c00, category 0x37; Scene::DrawDeform): its
// pixel program is G_EF_Main_AS_Tex_Fresnel_Blend0_fso's code. Its blend mode, its programs' byte
// (bit 0 Skin, the depth mode from bit 1), its deform map (the vertex program's texture) and its
// vertex constants, 15 rows.
constexpr u64 DeformClass = 0x1ac7310;
constexpr u64 DeformBlend = 0x88;
constexpr u64 DeformPrograms = 0x8a;
constexpr u32 DeformDepthShift = 1;
constexpr u64 DeformMap = 0x80;
constexpr u32 DeformPixelPrograms = EffectTex | 4 | 8;
constexpr std::array<u32, 9> DeformVertexRows{4, 5, 7, 12, 13, 8, 9, 11, 14};
constexpr u32 DeformVertexBytes = 15 * 16;
// The smoke effect's class (G_EF_Smoke, FUN_01254a50; the fly-in's JAPAN Studio logo and Kat's
// attacks, category 0x39): its blend mode, its programs (16 bits: the vertex program's bits 0 to 2,
// the pixel program's 1 to 4, Skin, Normal, Fresnel, AS and Line, as FUN_0045d830's program table
// keys them; the depth mode from bit 8), its draw's variant (+0xa, 2 binds the normal map +0x80 to
// slot 2, 1 a second vertex binding) and its normal map. A Normal program of a draw that binds none
// reads the map slot 2 kept, the last one a smoke draw bound (no other effect binds slot 2). Its
// vertex constants as in Scene::SmokeRows, its pixel constants 12 floats.
constexpr u64 SmokeClass = 0x1ac7430;
constexpr u64 SmokeBlend = 0x88;
constexpr u64 SmokePrograms = 0x8a;
constexpr u32 SmokeProgramBits = 0x1f;
constexpr u32 SmokeNormal = 2;
constexpr u32 SmokeDepthShift = 8;
constexpr u64 SmokeVariant = 0xa;
constexpr u32 SmokeSecondBinding = 1;
constexpr u32 SmokeNormalMapBound = 2;
constexpr u64 SmokeNormalMap = 0x80;
constexpr std::array<u32, 8> SmokeVertexRows{4, 5, 7, 13, 12, 8, 9, 11};
constexpr u32 SmokeEyeRow = 3 + 4;
constexpr u32 SmokeVertexBytes = 14 * 16;
constexpr u32 SmokePixelBytes = 12 * 4;

// Kat's veins (G_CH_Vein, category 0x18): the transparents pass draws them (FUN_012d6c00) in
// Scene::VeinEffectState where the stencil holds Kat's (item +0x84, 0x81). Their vertex
// constants: World * ViewProj, then the second texture coordinates' transform (rows 4 and 5);
// their pixel constants one row.
constexpr u32 VeinCategory = 0x18;
constexpr u64 VeinClass = 0x1ac72e0;
// The enemies' veins (category 0x38, class 0x1ac7640): FUN_012d6d90 draws them after Kat's when
// the frame packet's +0x4c38 is set, with G_EN_Vein's programs (byte for byte G_CH_Vein's), where
// the stencil holds 2 (the enemies enemy.frag marks with EnemyMask). Their draws carry their
// category in the flags' low bits, which a vein's programs leave free.
constexpr u32 EnemyVeinCategory = 0x38;
constexpr u64 EnemyVeinClass = 0x1ac7640;
constexpr u64 EnemyVeinsOn = 0x4c38;
constexpr std::array<u32, 2> VeinVertexRows{4, 5};
constexpr u32 VeinVertexBytes = 6 * 16;

// G_BG_Main's categories: the opaque pass draws 0x13 (FUN_00447970's programs; variant bit 8 the
// FixedShadow ones), 0x14 (FUN_00449b50: PL) and 0x15 (FUN_012d08f0: PT, bit 8 PT_PL), the
// transparents 0x34 (FUN_012d7650: Blend, bit 8 Blend_PL). An item's variant byte (the low byte
// of +0xa, the key's bits 16 to 23) picks the programs: 2 Normal, 4 Specular, 16 Dither. The
// Specular programs read the specular map in slot 2 (item +0x80), the Normal ones the normal map
// in slot 4 (+0x88), as their input slots name them.
constexpr std::array<u32, 4> MainCategories{0x13, 0x14, 0x15, 0x34};
constexpr u32 CutCategory = 0x15;
constexpr u32 BlendCategory = 0x34;
// The enemies' bodies (G_EN_Main; the opaque pass walks 0x24 and 0x26, FUN_012cfe10 and
// FUN_012d02c0, with the same programs). An item's vertex constants: World * ViewProj, the
// displacement map's coordinates' transform (rows 4, 5 and 7), the eye in the mesh's space and the
// displacement's scale (row 8), the normal's lean (word 37), the split's curve and switch (words
// 40 and 41: 0.6 times 0x19e82e8, and 1 while 0x19e82e4 is set, FUN_0045f600). Its pixel
// constants: the ramp's scale and the alpha. The ramp is its texture (+0x78), the displacement
// map the vertex stage's texture (+0x80).
// Their contour shells (G_EN_Contour; the opaque pass walks 0x3f, FUN_012cffa0; 0x40's are items
// of the effect lists): World * ViewProj in rows 4 to 7, the map's transform (rows 8, 9 and 11),
// the plane the vertex is pushed back to (row 12), the displacement's scale (word 0x35), the
// split's curve and switch (words 0x38 and 0x39). Their pixel constants: the colour. The
// displacement map is the vertex stage's texture (+0x78).
constexpr std::array<u32, 2> EnemyCategories{0x24, 0x26};
constexpr u32 EnemyContourCategory = 0x3f;
struct EnemyLayout {
    u64 vtable;
    u32 world_view_proj;
    std::array<u32, 4> rows;
    std::array<u32, 3> words;
    u64 displacement;
    u32 pixel_bytes;
    u32 flags;
};
constexpr std::array<EnemyLayout, 5> EnemyLayouts{{
    {0x1ac7520, 4, {8, 9, 11, 12}, {0x35, 0x38, 0x39}, 0x78, 16, Scene::DrawContour},
    {0x1ac7550, 4, {8, 9, 11, 12}, {0x35, 0x38, 0x39}, 0x78, 16, Scene::DrawContour},
    {0x1ac75b0, 0, {4, 5, 7, 8}, {37, 40, 41}, 0x80, 8, 0},
    {0x1ac75e0, 0, {4, 5, 7, 8}, {37, 40, 41}, 0x80, 8, 0},
    {0x1ac7610, 0, {4, 5, 7, 8}, {37, 40, 41}, 0x80, 8, Scene::DrawBlend},
}};
// The enemies' shadow casters (G_EN_Main_Shadow_vso, class 0x1ac74f0, category 0x25: the shadow
// pass draws them into every cascade, FUN_012d6750): World x the light's view-projection
// (LightViewProj) at their constants' start (FUN_012564c0), the cascade's crop then applied. Their
// displacement map, its coordinates' transform (rows 4, 5 and 7) and scale (row 8's w) are the
// bodies'.
constexpr u32 EnemyCasters = 0x25;
constexpr u64 EnemyCasterMap = 0x78;
// The pattern the Dither programs sample by the pixel (slot 6, FUN_00448a80 and the like).
constexpr u64 DitherPattern = 0x2ce8;
constexpr u32 MainCategory = 0x13;
constexpr u32 MainNormal = 2;
constexpr u32 MainSpecular = 4;
constexpr u64 MainSpecularMap = 0x80;
constexpr u64 MainNormalMap = 0x88;
// G_BG_Vblend (category 0x16, FUN_0044e330's programs): two textures mixed by the vertex's
// colour, the second (slot 4, item +0x80) at the second texture coordinates. Its variant byte: 2
// Specular (the map in slot 2, +0x88), 4 SubSpecular (slot 5, +0x90), 8 PL, 16 Dither.
constexpr u32 VblendCategory = 0x16;
constexpr u32 VblendSpecular = 2;
constexpr u32 VblendSubSpecular = 4;
constexpr u64 VblendSecond = 0x80;
constexpr u64 VblendSpecularMap = 0x88;
constexpr u64 VblendSubSpecularMap = 0x90;
// G_BG_Mblend (category 0x1a, FUN_0044c550's programs): the base texture mixed to a second (slot
// 5, item +0x80) by the green of a mask (slot 0, +0xa8) at the second texture coordinates. Its
// variant: 1 Skin, 2 Normal, 4 Specular (the maps in slots 4 and 7, +0x98 and +0xa0), 8 PL. The
// Normal programs are not ported: the game's 14 Mblend materials have no normal maps.
constexpr u32 MblendCategory = 0x1a;
constexpr u32 MblendVariantBits = 0xf;
constexpr u32 MblendSpecular = 4;
constexpr u64 MblendSecond = 0x80;
constexpr u64 MblendMask = 0xa8;
constexpr u64 MblendSpecularMap = 0x98;
constexpr u64 MblendSecondSpecularMap = 0xa0;

// The distortion items (G_EF_Distortion, FUN_01253630 and FUN_01253440): their pixel program
// shifts the scene's half-size copy by their distortion map, their class's texture. The frame
// draws category 0x21's before it copies the scene and 0x20's after (Scene::Header::distortions),
// each with the depth mode its variant byte holds above its skin bit (FUN_00458840).
// The refraction items (G_EF_Refraction, FUN_012544b0 and FUN_01254600): the scene's copy at the
// vertex's place on the screen, pushed by its normal. The frame draws category 0x22's after
// 0x20's (FUN_012cfaf0); 0x23's are items of the effect lists, their depth mode the byte at +0x78
// above its skin bit. The frame copies the scene when it holds any of the categories from 0x20 to
// 0x23, gravity stones (0x30) or distortion particles (their two lists' ends in the packet).
constexpr std::array<u32, 3> DistortionCategories{0x21, 0x20, 0x22};
constexpr u32 RefractionCategory = 0x23;
constexpr std::array<u32, 4> SceneCopyCategories{0x20, 0x21, 0x22, 0x23};
constexpr std::array<u64, 2> DistortionParticles{0x49b8, 0x49d8};
constexpr std::array<u64, 2> DistortionClasses{0x1ac7340, 0x1ac7370};
constexpr std::array<u32, 3> DistortionVertexRows{4, 5, 6};
constexpr u32 DistortionVertexBytes = 7 * 16;
constexpr std::array<u64, 2> RefractionClasses{0x1ac73d0, 0x1ac7400};
constexpr u64 RefractionListClass = 0x1ac7400;
constexpr u64 RefractionMode = 0x78;
constexpr std::array<u32, 4> RefractionVertexRows{4, 5, 6, 8};
constexpr u32 RefractionStrength = 0x24;
constexpr u32 RefractionVertexBytes = (RefractionStrength + 1) * 4;
// The gravity stones (G_BG_GStone, category 0x30, class 0x1ac6e50; FUN_006747f0 draws them after
// the opaque pass, with the scene's half-size copy the frame before made): their vertex constants
// hold World (rows 0 to 2, about the eye), the view's turn (rows 3 to 5) and World * ViewProj (rows
// 6 to 9); their textures the ramp (+0x78, slot 1) and the normal map (+0x80, slot 2). The blended
// stones (category 0x31, class 0x1ac6e80) have the same items; the transparents pass draws them
// after the blended background items (FUN_012d68e0), in the same blend.
constexpr u32 GStoneCategory = 0x30;
constexpr u32 GStoneBlendCategory = 0x31;
// The enemies' cores (G_EN_Core, category 0x35, class 0x1ac7460, FUN_012553d0): World and World *
// ViewProj as the background's, the texture (+0x78, slot 1) mixed over the ramp (+0x80, slot 2).
constexpr u32 EnemyCoreCategory = 0x35;
// The cores with alpha under 1 (G_EN_Core_Blend, category 0x36, class 0x1ac7490): the cores'
// inputs and their alpha (pixel constants slot 2, +0x90); the transparents pass draws them after
// the blended stones when the frame packet's +0x4c30 is set (FUN_012d6a70).
constexpr u32 EnemyCoreBlendCategory = 0x36;
constexpr u64 EnemyCoreAlpha = 0x90;
constexpr u64 EnemyCoresOn = 0x4c30;
// The characters' glasses (G_CH_Glasses, category 0x33, class 0x1ac7070): World and World *
// ViewProj or World * ViewProj alone, their texture +0x78 (FUN_0124ce40).
constexpr u32 GlassesCategory = 0x33;
constexpr u32 GlassesShadowBoxRow = 13;
constexpr u64 EnemyCoreRamp = 0x80;
// The curve of G_EN_Core_gso's split and, after it, the switch for it, in the vertex constants.
constexpr u64 EnemyCoreSplit = 36 * sizeof(float);
constexpr std::array<u64, 2> GStoneClasses{0x1ac6e50, 0x1ac6e80};
constexpr u32 GStoneViewRow = 3;
constexpr u32 GStoneWorldViewProjRow = 6;
constexpr u64 GStoneNormalMap = 0x80;
// The Lambert items (categories 0x05 and 0x06, GfxMaterialLambert_vso and its Skin): their
// setter (FUN_00461860) writes only their World * ViewProj, the second matrix, which is all their
// vertex programs read for the position.
constexpr std::array<u32, 2> LambertCategories{0x05, 0x06};
// The Z prepass category, whose items repeat opaque items of other categories (FUN_006537f0).
constexpr u32 PrepassCategory = 0x42;
// The categories no pass of the frame (FUN_00428de0) draws: no pass tests their keys, and their
// range's start in the queue (frame packet +0x4a40 + 4 c) is read only as the end of the category
// before's. 0x1f's items cover the whole sky at the title; 0x39's are the fly-in's Japan Studio
// logo, which the effect list after the composite draws (SmokeClass).
// 0x3a, 0x3b and 0x3c have no range at all: the blended characters, enemies and contours, items
// of the effect lists like 0x1f's.
constexpr std::array<u32, 15> UndrawnCategories{0x07, 0x17, 0x19, 0x1f, 0x23, 0x32, 0x37, 0x39,
                                                0x3a, 0x3b, 0x3c, 0x3e, 0x40, 0x43, 0x45};
// The background's stand-ins (G_BG_Dummy, drawn by FUN_012d3e20): their pixel shader writes
// how much they face the camera into every channel. The clouds
// (G_BG_Cloud, drawn by FUN_006769c0 after the sky when the frame packet's +0x4c68 is set),
// blended over the scene. The sky (G_BG_Sky): the bloom pass draws it into a target of its own
// (FUN_00670e20, its render target set +0x1030), which the sky pass lays behind the scene or
// blends in with the fog (FUN_006759f0).
constexpr u32 DummyCategory = 0x41;
// The occluders (G_BG_Occluder): FUN_00673c90 draws them before the opaque categories, the colour
// off (FUN_00413130(0)) and nothing culled, under the ZPrePass option (0x19e82c9, on in the
// shipped game). Their setter (FUN_0044d1e0) binds the mesh and the World * ViewProj alone,
// whatever the item's class. No FUN_0066a5c0 caller in GRR passes this category.
constexpr u32 OccluderCategory = 0x3d;
constexpr u32 CloudCategory = 0x44;
constexpr u64 CloudsOn = 0x4c68;
constexpr u32 SkyCategory = 0x27;
// Of the categories that AddCommand takes those whose programs look no shadow up (mesh.frag): the
// glow, the sky, the clouds, the stones, the shells, the stand-ins and the occluders.
constexpr std::array<u32, 7> UnshadowedCategories{
    0x28,          SkyCategory,     CloudCategory, GStoneCategory, ContourCategory,
    DummyCategory, OccluderCategory};
// The categories whose pass binds the item's texture at +0x78 to slot 1 itself, whatever the
// item's class: the sky (FUN_0044d850), the clouds (FUN_00442d40), and the opaque pass's loops
// over G_BG_Main (0x13 and 0x14: FUN_00447970, FUN_00449b50), G_BG_Vblend (0x16: FUN_0044e330),
// 0x1a (FUN_0044c550) and G_BG_Glow (0x28: FUN_00443d10).
constexpr std::array<u32, 7> PassTextureCategories{0x13, 0x14, 0x16, 0x1a, 0x27, 0x28, 0x44};
constexpr u64 PassTexture = 0x78;
// The sky's and the clouds' vertex programs (G_BG_Sky_vso, G_BG_Cloud_vso: one program) put clip z
// at the vertex constants' word 17 times w, a depth just short of the far plane (0.99993 to
// 0.99997 at the title), so the far plane never cuts them and the clouds lie behind the scene.
constexpr u64 FixedDepthConstant = 17 * sizeof(float);

// The frame packet's shadow pass (FUN_00674b30, run when +0x300 is set): its mode, 2 for four
// cascades, else one, the light's orthographic view-projection, and each cascade's crop, which
// scales and moves the light's clip space in x and y. The pass binds both to the casters.
constexpr u64 ShadowsOn = 0x300;
constexpr u64 ShadowMode = 0x430;
constexpr u64 LightViewProj = 0x500;
constexpr u64 CascadeCrop = 0x8b0;
constexpr u64 CascadeStride = 0x3a0;
// The categories the shadow pass draws into the cascades their item's mask names: a World per
// instance from the constants' start and the mask at +0x78 (1, 3 with a texture), skinned (2, 4)
// (the vertex programs at 0x22d0e50, 0x22d1538, 0x22d1c20, 0x22d2308), and vegetation
// (0x2c, FUN_01259150) with the mask at +0x84 and 0x60-byte instance records after a 0x40-byte
// header its draw (FUN_01259370) writes, World at +0x20 in a record; with +0x80 set its vertex
// program (FUN_004466c0) is G_BG_LeafShadow_Wind_vso, which bends it as the leaves' does. Its
// pixel program is always G_BG_LeafShadow_PT_fso (FUN_004466a0): cut where three times the
// texture's red falls under the first of its pixel constants.
constexpr u32 StaticCasters = 1;
constexpr u32 SkinnedCasters = 2;
constexpr u32 TexturedCasters = 3;
constexpr u32 TexturedSkinnedCasters = 4;
constexpr u32 VegetationCasters = 0x2c;
constexpr u64 CasterMask = 0x78;
constexpr u64 VegetationMask = 0x84;
constexpr u64 VegetationHeader = 0x40;
constexpr u64 VegetationRecord = 0x60;
constexpr u64 VegetationWorld = 0x20;
constexpr u64 VegetationWind = 0x80;
// The leaf classes' programs' byte (the draws of FUN_01246560, category 0x29, and FUN_01246f50,
// 0x2a): bits 0 to 2 the vertex program (PL, ShadowCast, Wind), bits 0 and 3 the pixel program
// (PL, Dither); G_BG_Leaf_fso's for 0x29, the punch-through G_BG_Leaf_PT_fso's for 0x2a.
constexpr std::array<u64, 2> LeafClasses{0x1ac6eb0, 0x1ac6ee0};
constexpr u64 LeafPrograms = 0x80;
constexpr u32 LeafPointLit = 1;
constexpr u32 LeafShadowCast = 2;
constexpr u32 LeafWind = 4;
constexpr u32 LeafDither = 8;
// G_BG_Main's variant bit for its Dither programs, which a leaf's draw sets for its own.
constexpr u32 VariantDither = 16;
// A leaf record's rows the wind variants read: its first two (the bend's terms, then the wind's
// direction in the world and its strength) and World's three rotation rows. The ShadowCast ones
// read the next two (Scene::LeafSlide).
constexpr u64 LeafWindRow = 0x10;
constexpr u64 LeafSlideRow = 0x20;
constexpr u64 LeafWorld = 0x40;

// The classes whose vertex programs read World * ViewProj from a record per instance of their
// constants: G_BG_Glow_vso (the glow class), after a header whose rows 0, 1 and 3 transform the
// texture coordinates (u's row, v's row, the offset), 64-byte records of World * ViewProj alone;
// G_BG_Leaf_vso and its variants (the leaf classes), 192-byte records holding World at +0x40 and
// World * ViewProj at +0x80. The transform's three rows follow the glow's pixel constants
// (Scene::GlowRows).
struct RecordLayout {
    u64 vtable;
    u32 first;
    u32 stride;
    u32 world_view_proj;
    bool transform;
};
constexpr std::array<RecordLayout, 3> RecordLayouts{{
    {0x1ac6e20, 0x40, 0x40, 0, true},
    {0x1ac6eb0, 0, 0xc0, 0x80, false},
    {0x1ac6ee0, 0, 0xc0, 0x80, false},
}};
constexpr std::array<u32, Scene::GlowRows> GlowTransformRows{0, 1, 3};
// The variant bit for the Dither programs of the glow (FUN_01245340) and stand-ins (FUN_01244c90).
constexpr u32 CardDither = 2;

// The longest instance record the search tries; category 0x2a's (FUN_00445210) is 0xc0 bytes.
constexpr u32 MaxInstanceStride = 0x200;

// 3D frames between two reports, 10 s at the game's 60 frames per second.
constexpr u32 ReportPeriod = 600;

using Matrix = std::array<float, 16>;
using Inverse = std::array<double, 16>;

u64 g_module_base = 0;

// Draw thread only.
u32 g_frames = 0;
u64 g_frame = 0;
// The renderer runs and takes one scene per 3D frame.
bool g_render = false;
// The render thread's frame has drawn its 3D frame, captured or not.
bool g_drew_3d = false;
// The mesh item classes' draws hold the expected code: checked at the first capture, once the
// executable's data is relocated.
bool g_checked = false;
bool g_mesh_items = false;
std::chrono::nanoseconds g_capture{};
Scene::Header g_last{};
// World * ViewProj of the sky drawn last.
Matrix g_sky_matrix{};
float g_turned = 0.0f;
// Since the last report: the most each per-frame room held in a frame, and the most it dropped.
struct Peaks {
    u32 draws = 0;
    u32 commands = 0;
    u32 casters = 0;
    u32 cascade_commands = 0;
    u32 bone_rows = 0;
    u32 pixel_rows = 0;
    u32 lost_draws = 0;
    u32 lost_casters = 0;
    u32 lost_bones = 0;
    u32 lost_pixel_constants = 0;
};
Peaks g_peaks{};
// The frame's sky constants.
std::array<std::array<float, 4>, Scene::SkyRows> g_sky{};
// Its Scene::FrameConstants::view_slopes.
std::array<float, 2> g_view_slopes{};
std::array<u32, Categories> g_drawn{};
std::array<u32, Categories> g_not_drawn{};
// The most queue keys a frame held of each category since the last report.
std::array<u32, Categories> g_most_keys{};

template <typename T>
T Read(u64 address) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(T));
    return value;
}

// The game's matrices round to a part of the terms summed, which far from the world's origin
// (Boutoume is 7,200 under it) are far larger than their sums.
constexpr double TermRounding = 1e-6;

// Whether product = a * b, with element (r, c) at r * 4 + c.
bool IsProduct(const Matrix& a, const Matrix& b, const Matrix& product) {
    const auto absolute = [](__m256d v) { return _mm256_andnot_pd(_mm256_set1_pd(-0.0), v); };
    const auto row = [](const Matrix& m, u32 r) {
        return _mm256_cvtps_pd(_mm_loadu_ps(m.data() + r * 4));
    };
    const std::array rows{row(b, 0), row(b, 1), row(b, 2), row(b, 3)};
    for (u32 r = 0; r < 4; r++) {
        __m256d sum = _mm256_setzero_pd();
        __m256d magnitude = _mm256_setzero_pd();
        for (u32 k = 0; k < 4; k++) {
            const __m256d term = _mm256_mul_pd(_mm256_set1_pd(a[r * 4 + k]), rows[k]);
            sum = _mm256_add_pd(sum, term);
            magnitude = _mm256_add_pd(magnitude, absolute(term));
        }
        const __m256d expected = row(product, r);
        const __m256d room =
            _mm256_add_pd(_mm256_mul_pd(_mm256_set1_pd(1e-3),
                                        _mm256_max_pd(absolute(expected), _mm256_set1_pd(1.0))),
                          _mm256_mul_pd(_mm256_set1_pd(TermRounding), magnitude));
        const __m256d error = absolute(_mm256_sub_pd(sum, expected));
        if (_mm256_movemask_pd(_mm256_cmp_pd(error, room, _CMP_GT_OQ)) != 0) {
            return false;
        }
    }
    return true;
}

// The inverse of m by cofactors, false when m is singular.
bool Invert(const Matrix& m, Inverse& out) {
    std::array<double, 16> a;
    std::ranges::copy(m, a.begin());
    Inverse inv;
    inv[0] = a[5] * a[10] * a[15] - a[5] * a[11] * a[14] - a[9] * a[6] * a[15] +
             a[9] * a[7] * a[14] + a[13] * a[6] * a[11] - a[13] * a[7] * a[10];
    inv[4] = -a[4] * a[10] * a[15] + a[4] * a[11] * a[14] + a[8] * a[6] * a[15] -
             a[8] * a[7] * a[14] - a[12] * a[6] * a[11] + a[12] * a[7] * a[10];
    inv[8] = a[4] * a[9] * a[15] - a[4] * a[11] * a[13] - a[8] * a[5] * a[15] +
             a[8] * a[7] * a[13] + a[12] * a[5] * a[11] - a[12] * a[7] * a[9];
    inv[12] = -a[4] * a[9] * a[14] + a[4] * a[10] * a[13] + a[8] * a[5] * a[14] -
              a[8] * a[6] * a[13] - a[12] * a[5] * a[10] + a[12] * a[6] * a[9];
    inv[1] = -a[1] * a[10] * a[15] + a[1] * a[11] * a[14] + a[9] * a[2] * a[15] -
             a[9] * a[3] * a[14] - a[13] * a[2] * a[11] + a[13] * a[3] * a[10];
    inv[5] = a[0] * a[10] * a[15] - a[0] * a[11] * a[14] - a[8] * a[2] * a[15] +
             a[8] * a[3] * a[14] + a[12] * a[2] * a[11] - a[12] * a[3] * a[10];
    inv[9] = -a[0] * a[9] * a[15] + a[0] * a[11] * a[13] + a[8] * a[1] * a[15] -
             a[8] * a[3] * a[13] - a[12] * a[1] * a[11] + a[12] * a[3] * a[9];
    inv[13] = a[0] * a[9] * a[14] - a[0] * a[10] * a[13] - a[8] * a[1] * a[14] +
              a[8] * a[2] * a[13] + a[12] * a[1] * a[10] - a[12] * a[2] * a[9];
    inv[2] = a[1] * a[6] * a[15] - a[1] * a[7] * a[14] - a[5] * a[2] * a[15] + a[5] * a[3] * a[14] +
             a[13] * a[2] * a[7] - a[13] * a[3] * a[6];
    inv[6] = -a[0] * a[6] * a[15] + a[0] * a[7] * a[14] + a[4] * a[2] * a[15] -
             a[4] * a[3] * a[14] - a[12] * a[2] * a[7] + a[12] * a[3] * a[6];
    inv[10] = a[0] * a[5] * a[15] - a[0] * a[7] * a[13] - a[4] * a[1] * a[15] +
              a[4] * a[3] * a[13] + a[12] * a[1] * a[7] - a[12] * a[3] * a[5];
    inv[14] = -a[0] * a[5] * a[14] + a[0] * a[6] * a[13] + a[4] * a[1] * a[14] -
              a[4] * a[2] * a[13] - a[12] * a[1] * a[6] + a[12] * a[2] * a[5];
    inv[3] = -a[1] * a[6] * a[11] + a[1] * a[7] * a[10] + a[5] * a[2] * a[11] -
             a[5] * a[3] * a[10] - a[9] * a[2] * a[7] + a[9] * a[3] * a[6];
    inv[7] = a[0] * a[6] * a[11] - a[0] * a[7] * a[10] - a[4] * a[2] * a[11] + a[4] * a[3] * a[10] +
             a[8] * a[2] * a[7] - a[8] * a[3] * a[6];
    inv[11] = -a[0] * a[5] * a[11] + a[0] * a[7] * a[9] + a[4] * a[1] * a[11] - a[4] * a[3] * a[9] -
              a[8] * a[1] * a[7] + a[8] * a[3] * a[5];
    inv[15] = a[0] * a[5] * a[10] - a[0] * a[6] * a[9] - a[4] * a[1] * a[10] + a[4] * a[2] * a[9] +
              a[8] * a[1] * a[6] - a[8] * a[2] * a[5];
    const double determinant = a[0] * inv[0] + a[1] * inv[4] + a[2] * inv[8] + a[3] * inv[12];
    if (std::abs(determinant) < 1e-30) {
        return false;
    }
    for (u32 i = 0; i < 16; i++) {
        out[i] = inv[i] / determinant;
    }
    return true;
}

// How far the sky's World * ViewProj b turned or zoomed from a, the frame before's: a tenth is
// about 6 to 13 degrees.
float Turned(const Matrix& a, const Matrix& b) {
    float change = 0.0f;
    float size = 0.0f;
    for (u32 i = 0; i < 12; i++) {
        change += std::abs(b[i] - a[i]);
        size += std::abs(b[i]);
    }
    return change / size;
}

// Whether m = W * ViewProj for an affine W (last column 0, 0, 0, 1), given ViewProj's inverse;
// position receives W's translation.
bool IsWorldViewProj(const Matrix& m, const Inverse& inverse, std::array<float, 3>& position) {
    double farthest = 0.0;
    for (u32 c = 0; c < 3; c++) {
        double sum = 0.0;
        for (u32 k = 0; k < 4; k++) {
            sum += m[12 + k] * inverse[k * 4 + c];
        }
        position[c] = static_cast<float>(sum);
        farthest = std::max(farthest, std::abs(sum));
    }
    for (u32 r = 0; r < 4; r++) {
        double sum = 0.0;
        double magnitude = 0.0;
        double scale = 0.0;
        for (u32 k = 0; k < 4; k++) {
            const double term = m[r * 4 + k] * inverse[k * 4 + 3];
            sum += term;
            magnitude += std::abs(term);
            scale += std::abs(inverse[k * 4 + 3]);
        }
        const double rounding = r == 3 ? TermRounding * farthest * scale : 0.0;
        if (std::abs(sum - (r == 3 ? 1.0 : 0.0)) > 1e-3 * (1.0 + magnitude) + rounding) {
            return false;
        }
    }
    return true;
}

// Whether the mesh item classes' vtables hold the expected draws.
bool CheckMeshItems() {
    for (const MeshItemClass& item_class : MeshItemClasses) {
        const u64 vtable = g_module_base + item_class.vtable - ImageBase;
        if (Read<u64>(vtable + VtableDraw) != g_module_base + item_class.draw - ImageBase) {
            LOG_ERROR(Render_Vulkan,
                      "GRRport: the item class at {:#x} does not have the expected draw; meshes "
                      "are not drawn",
                      item_class.vtable);
            return false;
        }
    }
    return true;
}

// The mesh item class of item, or null.
const MeshItemClass* FindClass(u64 item) {
    if (!g_mesh_items) {
        return nullptr;
    }
    const u64 vtable = Read<u64>(item) - g_module_base + ImageBase;
    const auto it = std::ranges::lower_bound(MeshItemClasses, vtable, {}, &MeshItemClass::vtable);
    return it != MeshItemClasses.end() && it->vtable == vtable ? &*it : nullptr;
}

// The descriptor of the texture the item's class draws it with; 0, white, while there is none.
u32 FindTexture(u64 item, const MeshItemClass& item_class) {
    const u64 texture = item_class.texture != 0 ? Read<u64>(item + item_class.texture) : 0;
    return texture != 0 ? Textures::FindMap(texture, g_frame) : 0;
}

// The descriptor of the texture an item holds at offset; 0, white, while there is none.
u32 FindTextureAt(u64 item, u64 offset, Textures::Use use = Textures::Use::Sample) {
    const u64 texture = Read<u64>(item + offset);
    return texture != 0 ? Textures::FindMap(texture, g_frame, use) : 0;
}

// The texture an item's pass binds to slot 1: its own for PassTextureCategories, else the one
// its class's draw binds.
u32 FindItemTexture(u64 item, u32 category, const MeshItemClass& item_class) {
    if (!Holds(PassTextureCategories, category)) {
        return FindTexture(item, item_class);
    }
    const u64 texture = Read<u64>(item + PassTexture);
    return texture != 0 ? Textures::FindMap(texture, g_frame) : 0;
}

// What a draw adds to its queue category: flags, and a contour shell's push, colour and cut.
struct Extra {
    u32 flags = 0;
    std::array<float, 4> contour_plane{};
    float contour_width = 0.0f;
    float contour_range = 0.0f;
    std::array<u32, 2> contour_colour{};
    float contour_cut = 0.0f;
    float fixed_depth = 0.0f;
};

// Two floats as half floats, the first in the low bits (GLSL's unpackHalf2x16).
u32 PackHalves(float low, float high) {
    return Meshes::ToHalf(low) | (u32{Meshes::ToHalf(high)} << 16);
}

// One of them back, a colour's: ToHalf makes no denormal, and none is infinite.
float UnpackHalf(u32 half) {
    const u32 size = half & 0x7fff;
    const u32 bits = size == 0 ? 0 : (size + ((127 - 15) << 10)) << 13;
    return std::bit_cast<float>(bits | (half & 0x8000) << 16);
}

// The first 4 values of the pixel constants whose descriptor is at item + offset; false when they
// are not in the frame's constant memory.
bool ReadPixelConstants(u64 item, u64 offset, u64 block, u64 overflow,
                        std::array<float, 4>& values) {
    const u64 constants = Read<u64>(item + offset);
    if (constants == 0 || (constants != block && constants != overflow) ||
        Read<u32>(item + offset + 12) < sizeof(values)) {
        return false;
    }
    values = Read<std::array<float, 4>>(Read<u64>(constants) + Read<s32>(item + offset + 8));
    return true;
}

// An item's shadow box, two rows of its vertex constants, in the contour fields, which a character
// leaves unused: the direction and the corner's x in the plane, its y and z in the widths.
void CaptureShadowBox(u64 address, u32 size, u32 row, Extra& extra) {
    if (size < (row + 2) * 16) {
        return;
    }
    const auto toward = Read<std::array<float, 4>>(address + row * 16ull);
    const auto corner = Read<std::array<float, 4>>(address + (row + 1) * 16ull);
    extra.contour_plane = {toward[0], toward[1], toward[2], corner[0]};
    extra.contour_width = corner[1];
    extra.contour_range = corner[2];
}

// A character's split (CharacterSplit), and its shadow box.
void CaptureCharacterShape(u64 address, u32 size, Extra& extra) {
    if (size >= CharacterSplit + 2 * sizeof(float) &&
        Read<float>(address + CharacterSplit + sizeof(float)) != 0.0f) {
        extra.fixed_depth = Read<float>(address + CharacterSplit);
    }
    CaptureShadowBox(address, size, ShadowBoxRow, extra);
}

// The flags of an item's draw and, for a contour shell, its push, colour, cut and split; the
// item's vertex constants are size bytes at address.
Extra FindExtra(u64 item, const MeshItemClass& item_class, u64 block, u64 overflow, u64 address,
                u32 size) {
    Extra extra;
    if (Holds(CharacterClasses, item_class.vtable)) {
        extra.flags = Scene::DrawOpaque;
        if (item_class.vtable == OwnStencilClass &&
            Read<u8>(item + CharacterStencil) != PassStencil) {
            extra.flags |= Scene::OwnStencil << Scene::DrawVariantShift;
        }
        CaptureCharacterShape(address, size, extra);
        std::array<float, 4> cut;
        if (item_class.vtable == CutCharacterClass &&
            ReadPixelConstants(item, CharacterCutConstants, block, overflow, cut)) {
            extra.contour_cut = cut[0];
        }
        return extra;
    }
    if (!Holds(ContourClasses, item_class.vtable)) {
        return extra;
    }
    const float scale = Read<float>(item + ContourScale);
    const auto plane = Read<std::array<float, 4>>(item + ContourPlane);
    const auto widths = Read<std::array<float, 2>>(item + ContourWidths);
    extra.flags = Scene::DrawContour;
    for (u32 i = 0; i < 4; i++) {
        extra.contour_plane[i] = scale * plane[i];
    }
    extra.contour_width = scale * widths[0];
    extra.contour_range = scale * widths[1] - scale * widths[0];
    // In half floats, as the scene keeps it: the colours are dark enough that 8 bits lose them.
    // Black when the colour is not found.
    std::array<float, 4> colour{};
    if (ReadPixelConstants(item, ItemPixelConstants, block, overflow, colour)) {
        for (u32 i = 0; i < 3; i++) {
            colour[i] *= colour[3];
        }
    }
    extra.contour_colour = {PackHalves(colour[0], colour[1]), PackHalves(colour[2], 1.0f)};
    std::array<float, 4> cut;
    if (item_class.vtable == CutContourClass &&
        ReadPixelConstants(item, ContourCutConstants, block, overflow, cut)) {
        extra.contour_cut = cut[0];
    }
    if (size >= ContourSplit + 2 * sizeof(float) &&
        Read<float>(address + ContourSplit + sizeof(float)) != 0.0f) {
        extra.fixed_depth = Read<float>(address + ContourSplit);
    }
    return extra;
}

// Where an item's draw lies in the renderer's mesh buffers.
struct MeshRange {
    u32 index_count;
    u32 first_index;
    // The same triangles for depth alone.
    u32 first_depth_index;
    s32 vertex_offset;
    // The mesh's first index, and the range's first of split.vert's vertices of the whole mesh, 0
    // without.
    u32 first_mesh_index;
    u32 first_split;
    bool skinned;
    std::array<Meshes::Position, 2> box;
};

enum class Found {
    Range,
    NotResident,
    BadRange,
};

// The range of a resident mesh that a draw object names.
Found FindObjectRange(u64 draw_object, MeshRange& range) {
    const u64 mesh = draw_object != 0 ? Read<u64>(draw_object + DrawMesh) : 0;
    Meshes::Resident resident;
    if (mesh == 0 || !Meshes::Find(mesh, resident)) {
        return Found::NotResident;
    }
    const s64 first_index =
        s64{Read<s32>(draw_object + DrawIndexBase)} + Read<s32>(draw_object + DrawFirstIndex);
    const u32 index_count = Read<u32>(draw_object + DrawIndexCount);
    if (Read<u16>(draw_object + DrawRepeats) == 0 || index_count == 0 || first_index < 0 ||
        first_index + index_count > resident.index_count) {
        return Found::BadRange;
    }
    range = {
        .index_count = index_count,
        .first_index = resident.first_index + static_cast<u32>(first_index),
        .first_depth_index =
            resident.first_index + resident.index_count + static_cast<u32>(first_index),
        .vertex_offset = static_cast<s32>(resident.first_vertex),
        .first_mesh_index = resident.first_index,
        .first_split = resident.split && first_index % 3 == 0
                           ? resident.first_index + resident.index_count * 2 +
                                 static_cast<u32>(first_index) * 4
                           : 0,
        .skinned = resident.skinned,
        .box = resident.box,
    };
    return Found::Range;
}

// The range of a resident mesh the item draws.
Found FindMeshRange(u64 item, MeshRange& range) {
    return FindObjectRange(Read<u64>(item + ItemDrawObject), range);
}

// Whether there is a range, counting in header why not.
bool Counted(Found found, Scene::Header& header) {
    header.not_resident += found == Found::NotResident ? 1 : 0;
    header.bad_range += found == Found::BadRange ? 1 : 0;
    return found == Found::Range;
}

bool FindMeshRange(u64 item, Scene::Header& header, MeshRange& range) {
    return Counted(FindMeshRange(item, range), header);
}

// The ring slot of one frame, which the CPU only writes, in order.
struct Output {
    Scene::Header& header;
    const Scene::Capacities& room;
    Scene::Marker* markers;
    Scene::Draw* draws;
    Scene::DrawCommand* commands;
    Scene::DrawCommand* solid_commands;
    u32* receivers;
    Scene::Draw* casters;
    Scene::DrawCommand* cascade_commands;
    u8* bone_rows;
    u8* pixel_rows;
    std::vector<u32>& first_draws;
    std::vector<Scene::Split>& splits;
    std::vector<Scene::Split>& staged;
    std::vector<Scene::Shell>& shells;
    std::vector<u32>& large;
    std::vector<u8>& states;
    // The solid casters, captured before the others.
    u32 solid_casters = 0;
    // The last stand-ins' command, its flags and its texture.
    std::array<u32, 3> stand_ins{};
    // The palettes copied this frame: their address and first row.
    std::array<std::pair<u64, u32>, PaletteCache> palettes{};
    u32 palette_count = 0;
    // Null when nothing reads the motion.
    std::vector<Scene::Mover>* movers = nullptr;
};

struct Bones {
    u32 first = Scene::NoBones;
    u32 count = 0;
};

struct PixelConstants {
    u32 first = Scene::NoConstants;
    u32 count = 0;
};

// The bones a skinned item draws with, copied into the frame's bone rows once a frame.
Bones CaptureBones(Output& out, u64 item, const MeshRange& range) {
    Scene::Header& header = out.header;
    const u64 palette = Read<u64>(item + ItemBones);
    const u32 count = Read<u32>(item + ItemBones + 12) / BoneBytes;
    if (!range.skinned || Read<u64>(item + ItemSkin) == 0 || palette == 0 || count == 0) {
        return {};
    }
    const u64 address = Read<u64>(palette) + Read<s32>(item + ItemBones + 8);
    for (u32 i = 0; i < out.palette_count; i++) {
        if (out.palettes[i].first == address) {
            return {out.palettes[i].second, count};
        }
    }
    if (header.bone_rows + count * 3 > out.room.bone_rows) {
        header.full |= Scene::FullBones;
        header.lost_bones++;
        return {};
    }
    const u32 first = header.bone_rows;
    std::memcpy(out.bone_rows + first * 16ull, reinterpret_cast<const void*>(address),
                count * BoneBytes);
    header.bone_rows += count * 3;
    if (out.palette_count < PaletteCache) {
        out.palettes[out.palette_count++] = {address, first};
    }
    return {first, count};
}

// Adds the next command's Scene::Shell, for a contour shell that no texture cuts, where the fog
// changes too little over it to show.
void AddShell(Output& out, u64 item, const MeshRange& range, const Matrix& m, const Extra& extra) {
    // The rows of fog.glsl's Fog.
    const auto& [starts, lengths, fog, values] = g_sky;
    // The composite divides a character's colours by their tone: two of the picture's darkest steps
    // (1 / (12.92 * 255)) at the shell's ends.
    const float unseen = values[1] / 1648.0f;
    // The middle of the mesh's box, where its first bone puts it, by the clip w.
    std::array<float, 3> middle;
    float square = 0.0f;
    for (u32 i = 0; i < 3; i++) {
        const float half = 0.5f * (range.box[1][i] - range.box[0][i]);
        middle[i] = range.box[0][i] + half;
        square += half * half;
    }
    const u64 palette = Read<u64>(item + ItemBones);
    if (range.skinned && palette != 0 && Read<u32>(item + ItemBones + 12) >= BoneBytes) {
        const auto bone = Read<std::array<std::array<float, 4>, 3>>(
            Read<u64>(palette) + Read<s32>(item + ItemBones + 8));
        const std::array<float, 3> at = middle;
        for (u32 i = 0; i < 3; i++) {
            middle[i] = bone[i][0] * at[0] + bone[i][1] * at[1] + bone[i][2] * at[2] + bone[i][3];
        }
    }
    const auto row = [&](u32 i) {
        return m[i] * middle[0] + m[i + 4] * middle[1] + m[i + 8] * middle[2] + m[i + 12];
    };
    // As distance.glsl does.
    const float along = g_view_slopes[0] == 0.0f ? row(3)
                                                 : std::hypot(row(3), row(0) * g_view_slopes[0],
                                                              row(1) * g_view_slopes[1]);
    // Other bones may hold a part further out: of the game's meshes Queen Alua's scarf the most.
    constexpr float Loose = 0.9f;
    const float reach =
        (std::sqrt(square) + Loose) * std::sqrt(m[3] * m[3] + m[7] * m[7] + m[11] * m[11]);
    if (lengths[1] > 0.0f && along + reach > starts[1]) {
        // The sky shows through, which the GPU alone knows.
        return;
    }
    const auto cover = [&](float z) {
        const float in = std::clamp((z - starts[0]) * lengths[0], 0.0f, 1.0f);
        return in == 0.0f ? 0.0f : values[3] * in / (in + values[2]);
    };
    const float least = cover(along - reach);
    const float half_change = 0.5f * (cover(along + reach) - least);
    Scene::Shell shell{out.header.commands,
                       {UnpackHalf(extra.contour_colour[0]),
                        UnpackHalf(extra.contour_colour[0] >> 16),
                        UnpackHalf(extra.contour_colour[1])}};
    for (u32 i = 0; i < 3; i++) {
        // Toned as fog.glsl does on a character.
        const float gain = fog[i] * values[1] - shell.colour[i];
        if (!(std::abs(half_change * gain) <= unseen)) {
            return;
        }
        shell.colour[i] += (least + half_change) * gain;
    }
    out.shells.push_back(shell);
}

// The item's pixel constants (its material, pixel slot 1), copied into the frame's pixel rows.
PixelConstants CapturePixelConstants(Output& out, u64 item, u64 block, u64 overflow) {
    Scene::Header& header = out.header;
    const u64 constants = Read<u64>(item + ItemPixelConstants);
    const u32 count = std::min(Read<u32>(item + ItemPixelConstants + 12) / 16, MaxItemPixelRows);
    if (constants == 0 || (constants != block && constants != overflow) || count == 0) {
        return {};
    }
    if (header.pixel_rows + count > out.room.pixel_rows) {
        header.full |= Scene::FullPixels;
        header.lost_pixel_constants++;
        return {};
    }
    const u32 first = header.pixel_rows;
    std::memcpy(out.pixel_rows + first * 16ull,
                reinterpret_cast<const void*>(Read<u64>(constants) +
                                              Read<s32>(item + ItemPixelConstants + 8)),
                count * 16ull);
    header.pixel_rows += count;
    return {first, count};
}

Scene::Draw MakeDraw(const Matrix& world_view_proj, u32 category, u32 texture, Bones bones,
                     const Extra& extra, PixelConstants pixel) {
    return {
        .world_view_proj = world_view_proj,
        .category = category | extra.flags,
        .texture = texture,
        .bones = bones.first,
        .bone_count = bones.count,
        .contour_plane = extra.contour_plane,
        .contour_width = extra.contour_width,
        .contour_range = extra.contour_range,
        .contour_cut = extra.contour_cut,
        .fixed_depth = extra.fixed_depth,
        .pixel_constants = pixel.first,
        .pixel_rows = pixel.count,
        .contour_colour = extra.contour_colour,
    };
}

Scene::Draw AddDraw(Output& out, const Matrix& world_view_proj, u32 category, u32 texture,
                    Bones bones = {}, const Extra& extra = {}, PixelConstants pixel = {}) {
    out.header.skinned_draws += bones.first != Scene::NoBones ? 1 : 0;
    const Scene::Draw draw = MakeDraw(world_view_proj, category, texture, bones, extra, pixel);
    std::memcpy(&out.draws[out.header.draws++], &draw, sizeof(draw));
    g_drawn[std::min<size_t>(category, Categories - 1)]++;
    return draw;
}

// The item's draw, of one instance that writes depth, for its motion.
void AddMover(const Output& out, u64 item, const MeshRange& range, const Scene::Draw& draw) {
    if (out.movers == nullptr) {
        return;
    }
    Scene::Mover& mover = out.movers->emplace_back(Scene::Mover{
        .world_view_proj = draw.world_view_proj,
        .index_count = range.index_count,
        .first_index = range.first_index,
        .vertex_offset = range.vertex_offset,
    });
    if ((draw.category & Scene::DrawContour) != 0) {
        mover.contour_plane = draw.contour_plane;
        mover.contour_width = {draw.contour_width, draw.contour_range};
    }
    if (draw.bones != Scene::NoBones) {
        mover.bones = draw.bones;
        mover.bone_count = draw.bone_count;
        const u64 rows = Read<u64>(Read<u64>(item + ItemBones)) + Read<s32>(item + ItemBones + 8);
        for (u32 r = 0; r < 3; r++) {
            mover.anchor[r] = Read<float>(rows + r * 16 + 12);
        }
    }
}

// Adds command to commands, which the queue's order by category keeps together; false when it
// is not next to them.
bool Extend(Scene::CommandRange& commands, u32 command) {
    if (commands.count == 0) {
        commands.first = command;
    }
    if (commands.first + commands.count != command) {
        return false;
    }
    commands.count++;
    return true;
}

// The layout of the item's records when its class's vertex program reads them (RecordLayouts).
const RecordLayout* FindRecordLayout(u64 item) {
    const u64 vtable = Read<u64>(item) - g_module_base + ImageBase;
    const auto found = std::ranges::find(RecordLayouts, vtable, &RecordLayout::vtable);
    return found != RecordLayouts.end() ? &*found : nullptr;
}

// Draws range once per draw from first_draw on.
Scene::DrawCommand WriteCommand(Output& out, const MeshRange& range, u32 first_draw) {
    const Scene::DrawCommand command{
        .index_count = range.index_count,
        .instance_count = out.header.draws - first_draw,
        .first_index = range.first_index,
        .vertex_offset = range.vertex_offset,
        .first_instance = first_draw,
    };
    std::memcpy(&out.commands[out.header.commands++], &command, sizeof(command));
    out.first_draws.push_back(first_draw);
    out.states.push_back(0);
    return command;
}

// WriteCommand for a pipeline with a geometry stage.
Scene::DrawCommand WriteStaged(Output& out, const MeshRange& range, u32 first_draw) {
    // shortcut: triangles past MaxSplitTriangles are left out; raise it if a mesh has more.
    out.staged.push_back({out.header.commands,
                          std::min(range.index_count, Scene::MaxSplitTriangles * 3),
                          range.first_index, range.vertex_offset, 0, false});
    return WriteCommand(out, range, first_draw);
}

// Whether the pixel program (mesh.frag) of a background draw with these flags cuts no pixel, and
// its vertex program (mesh.vert) places a mesh without skin by its matrix alone, as it does not a
// leaf in the wind.
bool IsSolid(u32 category, u32 flags) {
    switch (category) {
    case 0x05:
    case 0x06:
        return true;
    case 0x13:
    case 0x14:
    case VblendCategory:
    case MblendCategory:
    case 0x28:
    case 0x29:
        return (flags & (Scene::DrawWind | VariantDither << Scene::DrawVariantShift)) == 0;
    default:
        return false;
    }
}

// The rows of its material that G_BG_Main's plain and PL programs read.
constexpr u32 MainRows = 5;
constexpr u32 PointLitRows = 6;

// Commands put in the order of their steps, those of a step as they came. Where the nearest are
// drawn first, a depth takes fewer writes.
struct DepthOrder {
    static constexpr u32 Steps = 256;
    std::vector<std::pair<Scene::DrawCommand, u32>> commands;
    std::vector<Scene::DrawCommand> sorted;

    // Of depths between first and last; no number and what lies past them goes to the ends.
    void Add(const Scene::DrawCommand& command, float depth, float first, float last) {
        const float step = (depth - first) / (last - first) * Steps;
        commands.emplace_back(command,
                              step > 0.0f ? static_cast<u32>(std::min(step, Steps - 1.0f)) : 0);
    }

    void Write(Scene::DrawCommand* out) {
        std::array<u32, Steps> next{};
        for (const auto& [command, step] : commands) {
            next[step]++;
        }
        std::exclusive_scan(next.begin(), next.end(), next.begin(), 0u);
        sorted.resize(commands.size());
        for (const auto& [command, step] : commands) {
            sorted[next[step]++] = command;
        }
        // At once: the ring is slow to write out of order.
        std::memcpy(out, sorted.data(), sorted.size() * sizeof(Scene::DrawCommand));
        commands.clear();
    }
};

// A solid whose box covers less than this squared of the picture, of its command's first instance,
// is small: what it hides cost less than drawing it twice on an RTX A2000, where of the values
// tried at 1080p and 1440p this was the fastest.
constexpr float SmallSolid = 0.15f;

// The solid draws of the depth before the scene, those with their back faces culled and the others.
std::array<DepthOrder, 2> g_solid_orders;

void AddSolidDepth(const Scene::DrawCommand& command, bool culled, float depth) {
    g_solid_orders[culled].Add(command, depth, -4.0f, 14.0f);
}

// The solid draws of one instance until the queue's end, grouped by their mesh, matrix and culling.
// The game draws a mesh as index lists, one for each of its materials, that lie one behind the
// other but apart in the queue. Depth needs no material, so those that touch draw as one.
struct SolidLists {
    static constexpr u32 None = ~0u;
    static constexpr u32 Buckets = 4096;
    struct List {
        u32 first_index;
        u32 index_count;
        u32 next;
    };
    struct Group {
        Matrix world_view_proj;
        s32 vertex_offset;
        bool culled;
        // The first of its draws, and the depth it is put in order by.
        u32 first_draw;
        float depth;
        // The first of its lists, which follow each other by their first index.
        u32 lists;
        // The next group of its bucket.
        u32 next;
    };
    std::vector<Group> groups;
    std::vector<List> lists;
    std::vector<u32> buckets = std::vector<u32>(Buckets, None);

    void Add(const Matrix& m, const MeshRange& range, bool culled, u32 first_draw, float depth) {
        // The origin tells most places of a mesh apart.
        const auto origin =
            std::bit_cast<std::array<u64, 2>>(std::array{m[12], m[13], m[14], m[15]});
        const u64 mesh = static_cast<u32>(range.vertex_offset);
        u32& bucket = buckets[_mm_crc32_u64(_mm_crc32_u64(mesh, origin[0]), origin[1]) % Buckets];
        u32 g = bucket;
        while (g != None &&
               !(groups[g].vertex_offset == range.vertex_offset && groups[g].culled == culled &&
                 std::memcmp(&groups[g].world_view_proj, &m, sizeof(m)) == 0)) {
            g = groups[g].next;
        }
        if (g == None) {
            g = static_cast<u32>(groups.size());
            groups.push_back({m, range.vertex_offset, culled, first_draw, depth, None, bucket});
            bucket = g;
        }
        u32* at = &groups[g].lists;
        while (*at != None && lists[*at].first_index < range.first_depth_index) {
            at = &lists[*at].next;
        }
        const u32 next = std::exchange(*at, static_cast<u32>(lists.size()));
        lists.push_back({range.first_depth_index, range.index_count, next});
    }

    // Adds the groups' commands to g_solid_orders and forgets them all.
    void Take() {
        for (const Group& group : groups) {
            Scene::DrawCommand command{.instance_count = 1,
                                       .vertex_offset = group.vertex_offset,
                                       .first_instance = group.first_draw};
            for (u32 l = group.lists; l != None; l = lists[l].next) {
                const List& list = lists[l];
                // Behind a list that ends within a triangle the next one's would be cut otherwise.
                if (command.index_count != 0 && command.index_count % 3 == 0 &&
                    command.first_index + command.index_count == list.first_index) {
                    command.index_count += list.index_count;
                    continue;
                }
                if (command.index_count != 0) {
                    AddSolidDepth(command, group.culled, group.depth);
                }
                command.first_index = list.first_index;
                command.index_count = list.index_count;
            }
            if (command.index_count != 0) {
                AddSolidDepth(command, group.culled, group.depth);
            }
        }
        groups.clear();
        lists.clear();
        std::ranges::fill(buckets, None);
    }
};
SolidLists g_solid_lists;

// Writes the solid draws' depth commands: the culled ones from the front on, the others from the
// back.
void WriteSolidDepths(Output& out) {
    g_solid_lists.Take();
    Scene::Header& header = out.header;
    header.culled_solids = static_cast<u32>(g_solid_orders[true].commands.size());
    header.other_solids = static_cast<u32>(g_solid_orders[false].commands.size());
    g_solid_orders[true].Write(out.solid_commands);
    g_solid_orders[false].Write(out.solid_commands + (out.room.draws - header.other_solids));
}

// Adds the last command, of count draws, to those that look the shadow up (mesh.frag). one: one of
// them.
void AddReceiver(Output& out, u32 count, const Scene::Draw& one) {
    if (one.bones != Scene::NoBones) {
        for (u32 draw = 0; draw < count; draw++) {
            out.receivers[out.room.draws - 1 - out.header.skinned_receivers++] =
                (out.header.commands - 1) | draw << Scene::ReceiverShift;
        }
        return;
    }
    for (u32 first = 0; first < count; first += Scene::FewDraws) {
        out.receivers[out.header.receivers++] =
            (out.header.commands - 1) | first / Scene::FewDraws << Scene::ReceiverShift;
    }
}

// As WriteCommand, keeping the commands of the categories drawn apart together, and the solid ones
// also in commands of their own. draw: one of the command's.
void AddCommand(Output& out, const MeshRange& range, u32 first_draw, const Scene::Draw& draw) {
    Scene::Header& header = out.header;
    const u32 category = draw.category & ((1u << Scene::DrawVariantShift) - 1);
    const u32 flags = draw.category;
    if ((category == SkyCategory && !Extend(header.sky, header.commands)) ||
        (category == CloudCategory && !Extend(header.clouds, header.commands)) ||
        (category == OccluderCategory && !Extend(header.occluders, header.commands)) ||
        (category == GStoneCategory && !Extend(header.stones, header.commands)) ||
        (category == 0x2a && (flags & Scene::DrawLeaf) != 0 &&
         !Extend(header.leaves, header.commands)) ||
        // Their geometry program places a command's draws all by the first's matrix.
        (category == ContourCategory && header.draws - first_draw == 1 &&
         !Extend(header.contours, header.commands))) {
        header.scattered_commands++;
    }
    Scene::DrawCommand command = category == ContourCategory ? WriteStaged(out, range, first_draw)
                                                             : WriteCommand(out, range, first_draw);
    if (command.instance_count > Scene::FewDraws) {
        out.large.push_back(header.commands - 1);
    }
    const u32 receivers = header.receivers;
    if (!Holds(UnshadowedCategories, category)) {
        AddReceiver(out, command.instance_count, draw);
    }
    const bool culled = (flags & Scene::DrawCull) != 0;
    out.states.back() =
        (culled ? SceneRing::CullsBack : 0) |
        (category == ContourCategory && draw.contour_cut > 0.0f ? SceneRing::Cuts : 0);
    if (category == DummyCategory && culled && draw.texture == 0 && !range.skinned &&
        (flags & VariantDither << Scene::DrawVariantShift) == 0) {
        Extend(header.stand_ins, header.commands - 1);
    }
    if (category == DummyCategory && (flags & VariantDither << Scene::DrawVariantShift) == 0) {
        // A stand-in's pixels read its flags and texture alone. A run of the same ones names one
        // first draw, so that they draw at once: in a city they are thousands.
        if (out.stand_ins == std::array{header.commands - 1, flags, draw.texture}) {
            out.first_draws.back() = out.first_draws[out.first_draws.size() - 2];
        }
        out.stand_ins = {header.commands, flags, draw.texture};
    }
    header.queue_triangles += u64{command.index_count} / 3 * command.instance_count;
    const bool cut = category == CutCategory && command.instance_count == 1 &&
                     draw.pixel_rows > 1 && (flags & VariantDither << Scene::DrawVariantShift) == 0;
    if (!cut && (range.skinned || !IsSolid(category, flags))) {
        return;
    }
    // Its box's middle in clip space, and how far its corners reach from there.
    const Matrix& m = draw.world_view_proj;
    std::array<float, 4> middle{m[12], m[13], m[14], m[15]};
    std::array<float, 4> reach{};
    for (u32 i = 0; i < 3; i++) {
        for (u32 k = 0; k < 4; k++) {
            middle[k] += m[i * 4 + k] * 0.5f * (range.box[0][i] + range.box[1][i]);
            reach[k] += std::abs(m[i * 4 + k] * 0.5f * (range.box[1][i] - range.box[0][i]));
        }
    }
    if (cut) {
        // How much of the picture's width or height it covers, both 2 in clip space.
        const auto cover = [&](u32 axis) {
            const float least = std::max((middle[axis] - reach[axis]) / middle[3], -1.0f);
            const float most = std::min((middle[axis] + reach[axis]) / middle[3], 1.0f);
            return std::max(most - least, 0.0f) / 2.0f;
        };
        out.states.back() |= SceneRing::DepthFirst;
        header.cut_cover =
            std::max(header.cut_cover, middle[3] > reach[3] ? cover(0) * cover(1) : 1.0f);
        return;
    }
    // By the clip w of the corner that lies farthest.
    const float depth = std::log2(middle[3] + reach[3]);
    if (middle[3] > reach[3] &&
        reach[0] * reach[1] < SmallSolid * SmallSolid * middle[3] * middle[3]) {
        // The scene pass gives it its depth.
    } else {
        // Its depth tells where it looks the shadow up, but for a leaf, which may slide there.
        if ((flags & Scene::DrawLeaf) == 0) {
            header.receivers = receivers;
        }
        if (command.instance_count == 1) {
            g_solid_lists.Add(m, range, culled, first_draw, depth);
        } else {
            command.first_index = range.first_depth_index;
            AddSolidDepth(command, culled, depth);
        }
    }
    const bool main = ((category == 0x13 && draw.pixel_rows >= MainRows) ||
                       (category == 0x14 && draw.pixel_rows >= PointLitRows)) &&
                      (flags >> Scene::DrawVariantShift & MainNormal) == 0 && draw.texture != 0;
    const bool lit = main && category == 0x14;
    if (header.solid_runs != 0) {
        Scene::SolidRun& last = header.solids[header.solid_runs - 1];
        if (last.main == main && last.lit == lit && last.culled == culled &&
            Extend(last.range, header.commands - 1)) {
            return;
        }
    }
    if (header.solid_runs != Scene::MaxSolidRuns) {
        header.solids[header.solid_runs++] = {{header.commands - 1, 1}, main, lit, culled};
    }
}

// Whether the opaque pass (FUN_00673c90) culls the back faces of a category's item: G_BG_Main's
// programs set the cull value 2 for a variant with bit 0x40 and 0 without (FUN_004479e0 and the
// like), the stand-ins' for bit 4 (FUN_00443260); the pass sets 2 before the glow, Vblend, Mblend,
// character and enemy core categories and those of 0x05 and 0x06, and 0 before the leaves.
bool CullsBack(u32 category, u32 variant) {
    switch (category) {
    case 0x13:
    case 0x14:
    case 0x15:
        return (variant & 0x40) != 0;
    case DummyCategory:
        return (variant & 4) != 0;
    case 0x05:
    case 0x06:
    case 0x16:
    case 0x1a:
    case 0x1c:
    case 0x1d:
    case 0x28:
    case 0x2e:
    case EnemyCoreCategory:
    case EnemyCoreBlendCategory:
        return true;
    default:
        return false;
    }
}

void CaptureVariant(u64 item, u32 category, Extra& extra);

// The wind a leaf's record (G_BG_Leaf_Wind_vso) or a vegetation caster's
// (G_BG_LeafShadow_Wind_vso) bends it by: into contour_plane the second row's direction, turned
// into the mesh's space by the rotation rows of the World at world, and its strength; then the
// first row's terms.
void ReadWind(u64 record, u64 world, Scene::Draw& draw) {
    const auto wind = Read<std::array<float, 4>>(record + LeafWindRow);
    for (u32 r = 0; r < 3; r++) {
        const auto row = Read<std::array<float, 3>>(world + r * 16ull);
        // In the program's order, for the last bit.
        draw.contour_plane[r] = row[2] * wind[2] + row[1] * wind[1] + row[0] * wind[0];
    }
    draw.contour_plane[3] = wind[3];
    const auto bend = Read<std::array<float, 4>>(record);
    draw.contour_width = bend[0];
    draw.contour_range = bend[1];
    draw.contour_cut = bend[2];
    draw.fixed_depth = bend[3];
}

// The draws of an item's instances, alike but for what each one's record gives.
struct DrawFill {
    Scene::Draw draw;
    Scene::Draw* to = nullptr;
    // LeafSlideRows for each, from the row contour_colour names.
    u8* slides = nullptr;
    u64 records = 0;
    u32 stride = 0;
    u32 world_view_proj = 0;
    u32 count = 0;
};

void Fill(const DrawFill& fill) {
    constexpr size_t MatrixBytes = sizeof(Matrix);
    Scene::Draw draw = fill.draw;
    for (u32 n = 0; n < fill.count; n++) {
        const u64 record = fill.records + u64{n} * fill.stride;
        if (fill.slides != nullptr) {
            draw.contour_colour[0] = fill.draw.contour_colour[0] + n * Scene::LeafSlideRows;
            std::memcpy(fill.slides + n * Scene::LeafSlideRows * 16ull,
                        reinterpret_cast<const void*>(record + LeafSlideRow),
                        Scene::LeafSlideRows * 16);
        }
        if ((draw.category & Scene::DrawWind) != 0) {
            ReadWind(record, record + LeafWorld, draw);
        }
        std::memcpy(&fill.to[n], reinterpret_cast<const void*>(record + fill.world_view_proj),
                    MatrixBytes);
        std::memcpy(reinterpret_cast<u8*>(&fill.to[n]) + MatrixBytes,
                    reinterpret_cast<const u8*>(&draw) + MatrixBytes, sizeof(draw) - MatrixBytes);
    }
}

// Those of many instances, for the casters' thread and, at the frame's end, the draw thread.
std::vector<DrawFill> g_fills;
alignas(64) std::atomic<u32> g_fill_count{};
alignas(64) std::atomic<u32> g_fills_taken{};
std::atomic<u32> g_filling{};
alignas(64) std::atomic<bool> g_fills_open{};
constexpr u32 FewDraws = 4;

bool FillNext() {
    u32 place = g_fills_taken.load();
    if (place >= g_fill_count.load()) {
        return false;
    }
    g_filling++;
    bool taken = false;
    while (!taken && place < g_fill_count.load()) {
        taken = g_fills_taken.compare_exchange_weak(place, place + 1);
    }
    if (taken) {
        Fill(g_fills[place]);
    }
    g_filling--;
    return taken;
}

void BeginFills(u32 most) {
    g_fill_count = 0;
    // The casters' thread may have come to FillNext after the last frame's end.
    while (g_filling.load() != 0) {
        _mm_pause();
    }
    g_fills_taken = 0;
    g_fills.resize(std::max<size_t>(g_fills.size(), most));
    g_fills_open = true;
}

void EndFills() {
    while (FillNext()) {
    }
    g_fills_open = false;
    while (g_filling.load() != 0) {
        _mm_pause();
    }
}

void AddDraws(Output& out, DrawFill& fill, u32 category) {
    Scene::Header& header = out.header;
    if (const u32 room = out.room.draws - header.draws; fill.count > room) {
        fill.count = room;
        header.full |= Scene::FullDraws;
        header.overflow++;
    }
    fill.to = &out.draws[header.draws];
    header.draws += fill.count;
    header.skinned_draws += fill.draw.bones != Scene::NoBones ? fill.count : 0;
    g_drawn[std::min<size_t>(category, Categories - 1)] += fill.count;
    const u32 place = g_fill_count.load(std::memory_order_relaxed);
    if (fill.count < FewDraws || place == g_fills.size()) {
        Fill(fill);
        return;
    }
    g_fills[place] = fill;
    g_fill_count.store(place + 1, std::memory_order_release);
}

// A draw per instance of an item whose records layout gives, with its material and bones
// (G_BG_Glow_Skin_vso reads the same records), its instances sharing a command.
void CaptureRecords(Output& out, u64 item, u32 category, u64 address, u32 size, u32 instances,
                    const RecordLayout& layout, const Inverse& inverse, u64 block, u64 overflow) {
    Scene::Header& header = out.header;
    const MeshItemClass* const item_class = FindClass(item);
    MeshRange range;
    if (size < layout.first + layout.world_view_proj + sizeof(Matrix)) {
        header.bad_instances += instances;
        return;
    }
    if (item_class == nullptr || !FindMeshRange(item, header, range)) {
        return;
    }
    const u32 texture = FindItemTexture(item, category, *item_class);
    PixelConstants pixel = CapturePixelConstants(out, item, block, overflow);
    if (layout.transform && pixel.count != 0) {
        if (header.pixel_rows + Scene::GlowRows > out.room.pixel_rows) {
            header.full |= Scene::FullPixels;
            header.lost_pixel_constants++;
            pixel = {};
        } else {
            for (const u32 row : GlowTransformRows) {
                std::memcpy(out.pixel_rows + header.pixel_rows++ * 16ull,
                            reinterpret_cast<const void*>(address + row * 16ull), 16);
            }
            pixel.count += Scene::GlowRows;
        }
    }
    const Bones bones = CaptureBones(out, item, range);
    const u32 variant = Read<u16>(item + ItemVariant);
    Extra extra;
    if (layout.transform && pixel.count != 0) {
        extra.flags = Scene::DrawTransform |
                      ((variant & CardDither) != 0 ? VariantDither << Scene::DrawVariantShift : 0u);
    }
    const bool leaf = Holds(LeafClasses, layout.vtable);
    const u8 programs = leaf ? Read<u8>(item + LeafPrograms) : u8{0};
    if (leaf) {
        extra.flags |=
            Scene::DrawLeaf | ((programs & LeafPointLit) != 0 ? Scene::DrawLights : 0u) |
            ((programs & LeafDither) != 0 ? VariantDither << Scene::DrawVariantShift : 0u);
    }
    extra.flags |= CullsBack(category, variant) ? Scene::DrawCull : 0u;
    const u32 first_draw = header.draws;
    const u64 records = address + layout.first;
    const u32 whole = (size - layout.first - layout.world_view_proj - sizeof(Matrix)) /
                          std::max(layout.stride, 1u) +
                      1;
    const u32 count = std::min(instances, whole);
    header.bad_instances += instances - count;
    // One tells for all, which one program reads.
    if (std::array<float, 3> position;
        !IsWorldViewProj(Read<Matrix>(records + layout.world_view_proj), inverse, position)) {
        header.bad_instances += count;
        return;
    }
    u8* slides = nullptr;
    if ((programs & LeafShadowCast) != 0) {
        if (header.pixel_rows + count * Scene::LeafSlideRows > out.room.pixel_rows) {
            header.full |= Scene::FullPixels;
            header.lost_pixel_constants += count;
        } else {
            extra.flags |= Scene::LeafSlide << Scene::DrawVariantShift;
            extra.contour_colour[0] = header.pixel_rows;
            slides = out.pixel_rows + header.pixel_rows * 16ull;
            header.pixel_rows += count * Scene::LeafSlideRows;
        }
    }
    extra.flags |= (programs & LeafWind) != 0 ? Scene::DrawWind : 0u;
    DrawFill fill{
        .draw = MakeDraw(Read<Matrix>(records + layout.world_view_proj), category, texture, bones,
                         extra, pixel),
        .slides = slides,
        .records = records,
        .stride = layout.stride,
        .world_view_proj = layout.world_view_proj,
        .count = count,
    };
    AddDraws(out, fill, category);
    if (header.draws != first_draw) {
        AddCommand(out, range, first_draw, fill.draw);
    }
}

// The background's classes whose instances are records of World and World * ViewProj, of which the
// game writes only the second (GameWork).
constexpr u32 InstancePair = 2 * sizeof(Matrix);
bool HoldsInstancePairs(const MeshItemClass& item_class) {
    return item_class.vtable == 0x1ac6f10 || item_class.vtable == 0x1ac6df0;
}

// The stride of the instance records from address and the offset in them of World followed by
// World * ViewProj, checked on the first, second and last instance.
bool FindInstanceLayout(u64 address, u32 size, u32 instances, const Matrix& view_proj, u32& stride,
                        u32& offset) {
    const auto holds_pair = [&view_proj](u64 record) {
        return IsProduct(Read<Matrix>(record), view_proj, Read<Matrix>(record + sizeof(Matrix)));
    };
    constexpr u32 PairBytes = 2 * sizeof(Matrix);
    for (u32 o = 0; o + PairBytes <= std::min(size, MaxInstanceStride); o += 16) {
        if (!holds_pair(address + o)) {
            continue;
        }
        for (u32 s = o + PairBytes; s <= MaxInstanceStride; s += 16) {
            if (u64{instances - 1} * s + o + PairBytes > size) {
                break;
            }
            if (holds_pair(address + s + o) && holds_pair(address + u64{instances - 1} * s + o)) {
                stride = s;
                offset = o;
                return true;
            }
        }
    }
    return false;
}

// Draws each instance of an instanced mesh item with its own World * ViewProj, and the item's
// material.
void CaptureInstances(Output& out, u64 item, u32 category, u64 address, u32 size, u32 instances,
                      u64 block, u64 overflow) {
    Scene::Header& header = out.header;
    header.instanced++;
    u32 stride = 0;
    u32 offset = 0;
    const MeshItemClass* const item_class = FindClass(item);
    bool found = false;
    if (item_class != nullptr && HoldsInstancePairs(*item_class)) {
        stride = InstancePair;
        found = u64{instances} * InstancePair <= size;
    } else if (item_class != nullptr) {
        found = FindInstanceLayout(address, size, instances, header.view_proj, stride, offset);
    }
    if (!found) {
        header.unknown_instances++;
        return;
    }
    MeshRange range;
    if (!FindMeshRange(item, header, range)) {
        return;
    }
    const u32 texture = FindItemTexture(item, category, *item_class);
    Extra extra = FindExtra(item, *item_class, block, overflow, 0, 0);
    CaptureVariant(item, category, extra);
    const PixelConstants pixel = CapturePixelConstants(out, item, block, overflow);
    const u32 first_draw = header.draws;
    DrawFill fill{
        .draw = MakeDraw(Read<Matrix>(address + offset + sizeof(Matrix)), category, texture, {},
                         extra, pixel),
        .records = address + offset,
        .stride = stride,
        .world_view_proj = sizeof(Matrix),
        .count = instances,
    };
    AddDraws(out, fill, category);
    if (header.draws != first_draw) {
        AddCommand(out, range, first_draw, fill.draw);
    }
}

bool IsAffine(const Matrix& m) {
    return std::abs(m[3]) < 1e-4f && std::abs(m[7]) < 1e-4f && std::abs(m[11]) < 1e-4f &&
           std::abs(m[15] - 1.0f) < 1e-4f;
}

bool IsCasterCategory(u32 category) {
    return category == StaticCasters || category == SkinnedCasters || category == TexturedCasters ||
           category == TexturedSkinnedCasters || category == VegetationCasters ||
           category == EnemyCasters;
}

// The item of key i of the queue.
u64 ItemOf(u64 keys, u64 items, u32 i) {
    return items + ((Read<u64>(keys + i * 8ull) >> 32) << 4);
}

// A background item of the port's own (GameWork), null when it is one of the game's.
const GameWork::BackgroundItem* BackgroundOf(u64 item) {
    const auto* const own = reinterpret_cast<const GameWork::BackgroundItem*>(item);
    return own->kind == GameWork::BackgroundItem::Wall ||
                   own->kind == GameWork::BackgroundItem::StandIn
               ? own
               : nullptr;
}

const GameWork::WallItem* WallOf(const GameWork::BackgroundItem& item) {
    return item.kind == GameWork::BackgroundItem::Wall
               ? reinterpret_cast<const GameWork::WallItem*>(&item)
               : nullptr;
}

// The material rows of a wall as G_BG_Main's programs number them, of those that its variant reads:
// the colour, the surface, and in the fifth that the frame has its light's shadow.
constexpr u32 WallRows = 6;
PixelConstants CaptureWallConstants(Output& out, const GameWork::WallItem& wall) {
    Scene::Header& header = out.header;
    if (header.pixel_rows + WallRows > out.room.pixel_rows) {
        header.full |= Scene::FullPixels;
        header.lost_pixel_constants++;
        return {};
    }
    std::array<std::array<float, 4>, WallRows> rows{};
    std::ranges::copy(wall.colour, rows[0].begin());
    rows[0][3] = 1.0f;
    std::ranges::copy(wall.surface, rows[1].begin());
    rows[4][1] = std::bit_cast<float>(1u);
    const u32 first = header.pixel_rows;
    std::memcpy(out.pixel_rows + first * 16ull, rows.data(), sizeof(rows));
    header.pixel_rows += WallRows;
    return {first, WallRows};
}

// Draws each instance of a background item of the port's own.
void CaptureBackground(Output& out, const GameWork::BackgroundItem& item, u64 items, u32 category,
                       u32 variant) {
    Scene::Header& header = out.header;
    header.mesh_items++;
    header.instanced += item.instances > 1 ? 1 : 0;
    MeshRange range;
    if (!Counted(FindObjectRange(item.material, range), header)) {
        return;
    }
    const auto find = [](u64 texture) {
        return texture != 0 ? Textures::FindMap(texture, g_frame) : 0;
    };
    Extra extra;
    extra.flags = CullsBack(category, variant) ? Scene::DrawCull : 0u;
    u32 texture = 0;
    PixelConstants pixel;
    if (const GameWork::WallItem* const wall = WallOf(item); wall != nullptr) {
        texture = find(wall->texture);
        extra.flags |= variant << Scene::DrawVariantShift;
        extra.contour_colour[0] = (variant & MainSpecular) != 0 ? find(wall->specular_map) : 0;
        extra.contour_colour[1] = (variant & MainNormal) != 0 ? find(wall->normal_map) : 0;
        pixel = CaptureWallConstants(out, *wall);
    }
    const u64 matrices = items + item.matrices * 16ull;
    const u32 first_draw = header.draws;
    DrawFill fill{
        .draw = MakeDraw(Read<Matrix>(matrices), category, texture, {}, extra, pixel),
        .records = matrices,
        .stride = sizeof(Matrix),
        .count = item.instances,
    };
    AddDraws(out, fill, category);
    if (header.draws == first_draw) {
        return;
    }
    if (item.instances == 1) {
        AddMover(out, 0, range, fill.draw);
    }
    AddCommand(out, range, first_draw, fill.draw);
}

// What the items up to eight keys ahead point to, by key; 0 where that is not of a known class.
constexpr u32 KeysAhead = 8;
struct Ahead {
    u64 vtable = 0;
    const MeshItemClass* item_class = nullptr;
    std::array<u64, KeysAhead> draw_objects{};
    std::array<u64, KeysAhead> meshes{};
    std::array<u64, KeysAhead> textures{};
};

// Other threads wrote the items and what they point to, so each step along their pointers is a
// wait for the memory unless it is asked for some items ahead of key i.
void FetchAhead(Ahead& ahead, u64 keys, u64 items, u32 i, u32 count,
                const std::array<u64, 2>& blocks) {
    if (i + 2 * KeysAhead < count) {
        const u32 category = Read<u8>(keys + (i + 2 * KeysAhead) * 8ull + 3);
        Fetch(ItemOf(keys, items, i + 2 * KeysAhead),
              category == DummyCategory  ? sizeof(GameWork::BackgroundItem)
              : category == MainCategory ? sizeof(GameWork::WallItem)
                                         : 192);
    }
    if (const u32 at = i % KeysAhead; i + KeysAhead < count) {
        const u64 item = ItemOf(keys, items, i + KeysAhead);
        const GameWork::BackgroundItem* const own = BackgroundOf(item);
        const GameWork::WallItem* const wall = own != nullptr ? WallOf(*own) : nullptr;
        if (const u64 vtable = Read<u64>(item); own == nullptr && vtable != ahead.vtable) {
            ahead.vtable = vtable;
            ahead.item_class = FindClass(item);
        }
        const MeshItemClass* const known = own == nullptr ? ahead.item_class : nullptr;
        const u64 draw_object = own != nullptr     ? own->material
                                : known != nullptr ? Read<u64>(item + ItemDrawObject)
                                                   : 0;
        const u64 texture = wall != nullptr ? wall->texture
                            : known != nullptr && known->texture != 0
                                ? Read<u64>(item + known->texture)
                                : 0;
        ahead.draw_objects[at] = draw_object;
        ahead.textures[at] = texture;
        Fetch(draw_object + DrawMesh, DrawIndexCount + 4 - DrawMesh);
        Fetch(texture + Textures::SerialOffset, 1);
        for (const auto& [place, most] :
             {std::pair{ItemConstants, 192u}, {ItemPixelConstants, 128u}}) {
            if (const u64 block = own == nullptr ? Read<u64>(item + place) : 0;
                block != 0 && Holds(blocks, block)) {
                Fetch(Read<u64>(block) + Read<s32>(item + place + 8),
                      std::min(Read<u32>(item + place + 12), most));
            }
        }
        if (own != nullptr) {
            Fetch(items + own->matrices * 16ull, std::min<u32>(own->instances, 3) * sizeof(Matrix));
        }
    }
    if (const u32 at = (i + 4) % KeysAhead; i + 4 < count) {
        const u64 draw_object = ahead.draw_objects[at];
        ahead.meshes[at] = draw_object != 0 ? Read<u64>(draw_object + DrawMesh) : 0;
        Fetch(ahead.meshes[at] + Meshes::SerialOffset, 1);
        if (const u64 texture = ahead.textures[at]; texture != 0) {
            Textures::FetchEntry(texture);
        }
    }
    if (const u64 mesh = ahead.meshes[(i + 2) % KeysAhead]; mesh != 0 && i + 2 < count) {
        Meshes::FetchEntry(mesh);
    }
    if (const u64 mesh = ahead.meshes[(i + 1) % KeysAhead]; mesh != 0 && i + 1 < count) {
        Meshes::FetchResident(mesh);
    }
}

// The cascades a mesh with no bones and no wind can cast into where world puts it. One whose box
// lies past a side or the depth range of a cascade draws nothing there: no depth is clamped. depth
// takes how far from the light the box ends, -1 to 1.
u32 CascadesShowing(const Scene::Header& header, const std::array<Meshes::Position, 2>& box,
                    const Matrix& world, float* depth = nullptr) {
    const Matrix& light = header.light_view_proj;
    if (light[3] != 0.0f || light[7] != 0.0f || light[11] != 0.0f || light[15] != 1.0f) {
        return ~0u;
    }
    const auto absolute = [](__m256d v) { return _mm256_andnot_pd(_mm256_set1_pd(-0.0), v); };
    const auto times = [](double a, __m256d v) { return _mm256_mul_pd(_mm256_set1_pd(a), v); };
    const auto row = [](const Matrix& m, u32 r) {
        return _mm256_cvtps_pd(_mm_loadu_ps(m.data() + r * 4));
    };
    const std::array lights{row(light, 0), row(light, 1), row(light, 2)};
    // In the light's clip space the box's middle, its reach, and the terms summed, which the
    // vertex program's rounding goes by.
    __m256d middle = row(light, 3);
    __m256d reach = _mm256_setzero_pd();
    __m256d terms = absolute(middle);
    for (u32 r = 0; r < 4; r++) {
        const double at = r < 3 ? 0.5 * (double{box[0][r]} + double{box[1][r]}) : 1.0;
        const double half = r < 3 ? 0.5 * (double{box[1][r]} - double{box[0][r]}) : 0.0;
        __m256d axis = _mm256_setzero_pd();
        __m256d axis_terms = _mm256_setzero_pd();
        for (u32 k = 0; k < 3; k++) {
            const __m256d term = times(world[r * 4 + k], lights[k]);
            axis = _mm256_add_pd(axis, term);
            axis_terms = _mm256_add_pd(axis_terms, absolute(term));
        }
        middle = _mm256_add_pd(middle, times(at, axis));
        reach = _mm256_add_pd(reach, times(half, absolute(axis)));
        terms = _mm256_add_pd(terms, times(std::abs(at) + half, axis_terms));
    }
    alignas(32) std::array<double, 4> m;
    alignas(32) std::array<double, 4> e;
    alignas(32) std::array<double, 4> t;
    _mm256_store_pd(m.data(), middle);
    _mm256_store_pd(e.data(), reach);
    _mm256_store_pd(t.data(), terms);
    if (depth != nullptr) {
        *depth = static_cast<float>(m[2] + e[2]);
    }
    // A box that is not a number, or turned inside out, compares false and shows.
    constexpr double Rounding = 0x1p-16;
    const auto past = [&](u32 axis, double scale, double offset) {
        const double size = std::abs(scale);
        return std::abs(m[axis] * scale + offset) - e[axis] * size >
               1.0 + Rounding * (t[axis] * size + std::abs(offset) + 1.0);
    };
    if (!(box[0][0] <= box[1][0])) {
        return ~0u;
    }
    if (past(2, 1.0, 0.0)) {
        return 0;
    }
    // Reaches in a cascade below which a box is left out: from Low down, two texels each way.
    const double small =
        header.shadow_size <= LowShadowSize ? 4.0 / static_cast<double>(header.shadow_size) : 0.0;
    u32 showing = 0;
    for (u32 c = 0; c < header.cascades; c++) {
        const std::array<float, 4>& crop = header.cascade_crops[c];
        const bool out = past(0, crop[0], crop[2]) || past(1, crop[1], crop[3]) ||
                         (e[0] * std::abs(crop[0]) < small && e[1] * std::abs(crop[1]) < small);
        showing |= out ? 0 : 1u << c;
    }
    return showing;
}

// As CascadesShowing, for a mesh the wind bends: shadow.vert puts a vertex back at its distance
// from the mesh's origin, measured in the world, so that it stays within a sphere around that.
u32 CascadesShowingBent(const Scene::Header& header, const std::array<Meshes::Position, 2>& box,
                        const Matrix& world) {
    float square = 0.0f;
    for (u32 i = 0; i < 3; i++) {
        const float farthest = std::max(std::abs(box[0][i]), std::abs(box[1][i]));
        square += farthest * farthest;
    }
    // More than the program's roots round by.
    const float radius = std::sqrt(square) * 1.0001f;
    const Matrix place{1.0f, 0.0f, 0.0f, 0.0f, 0.0f,      1.0f,      0.0f,      0.0f,
                       0.0f, 0.0f, 1.0f, 0.0f, world[12], world[13], world[14], 1.0f};
    return CascadesShowing(header, {{{-radius, -radius, -radius}, {radius, radius, radius}}},
                           place);
}

// Writes the commands of a caster's instances: in each cascade one for each run that shows there.
struct CasterRuns {
    const Output& out;
    std::array<u32, Scene::MaxCascades>& counts;
    std::array<u32, Scene::MaxCascades>& triangles;
    Scene::DrawCommand command;
    // Null for commands that stay as they come.
    std::array<DepthOrder, Scene::MaxCascades>* orders = nullptr;
    std::array<u32, Scene::MaxCascades> lengths{};
    std::array<float, Scene::MaxCascades> depths{};

    // The next caster, instance, shows in the cascades of showing; none ends all runs before it.
    void Add(u32 instance, u32 showing, float depth = 0.0f) {
        for (u32 c = 0; c < Scene::MaxCascades; c++) {
            const bool shows = ((showing >> c) & 1) != 0;
            if (lengths[c] != 0 && (!shows || lengths[c] == Scene::CasterRun)) {
                command.instance_count = lengths[c];
                command.first_instance = instance - lengths[c];
                if (orders != nullptr) {
                    (*orders)[c].Add(command, depths[c], -1.0f, 1.0f);
                } else {
                    std::memcpy(&out.cascade_commands[c * out.room.casters + counts[c]], &command,
                                sizeof(command));
                }
                counts[c]++;
                triangles[c] += command.index_count / 3 * lengths[c];
                lengths[c] = 0;
            }
            if (shows) {
                depths[c] = lengths[c] == 0 ? depth : std::min(depths[c], depth);
                lengths[c]++;
            }
        }
    }
};

// Draws a shadow caster item into the cascades its mask names, each instance with its World; an
// enemy's with its World * LightViewProj.
void CaptureCaster(Output& out, u64 item, u32 category, u64 address, u32 size, u64 block,
                   u64 overflow) {
    Scene::Header& header = out.header;
    const bool vegetation = category == VegetationCasters;
    // An enemy's caster goes into every cascade.
    const u32 mask =
        (category == EnemyCasters ? ~0u
                                  : Read<u32>(item + (vegetation ? VegetationMask : CasterMask))) &
        ((1u << header.cascades) - 1);
    // Categories 1 to 4 draw the item's instances (FUN_00670750), their vertex programs reading
    // each instance's World from the constants, as vegetation's records do; an enemy's is one.
    const u32 instances =
        category == EnemyCasters ? 1 : std::max<u32>(Read<u16>(item + ItemInstances), 1);
    const u64 first = vegetation ? VegetationHeader + VegetationWorld : 0;
    const u64 stride = vegetation ? VegetationRecord : sizeof(Matrix);
    const MeshItemClass* const item_class = FindClass(item);
    MeshRange range;
    if (item_class == nullptr || mask == 0 ||
        first + (instances - 1) * stride + sizeof(Matrix) > size ||
        FindMeshRange(item, range) != Found::Range) {
        header.lost_casters++;
        return;
    }
    const u32 texture = FindTexture(item, *item_class);
    std::array<float, 4> cut{};
    const bool leaf =
        vegetation && ReadPixelConstants(item, ItemPixelConstants, block, overflow, cut);
    const Bones bones = vegetation ? Bones{} : CaptureBones(out, item, range);
    header.skinned_casters += bones.first != Scene::NoBones ? 1 : 0;
    bool placed = false;
    // One that no texture cuts reads its places alone, as a solid caster.
    const bool whole =
        !vegetation && category != EnemyCasters && (texture == 0 || Textures::IsOpaque(texture));
    // Their draws lie behind the solid casters' matrices.
    const u32 behind = out.solid_casters - Scene::DrawsOfMatrices(out.solid_casters);
    CasterRuns runs{
        .out = out,
        .counts = header.cascade_commands,
        .triangles = header.cascade_triangles,
        .command = {.index_count = range.index_count,
                    .first_index = whole ? range.first_depth_index : range.first_index,
                    .vertex_offset = range.vertex_offset},
    };
    for (u32 n = 0; n < instances; n++) {
        if (header.casters == out.room.casters) {
            header.full |= Scene::FullCasters;
            break;
        }
        if (n + 8 < instances) {
            Fetch(address + first + (n + 8) * stride, sizeof(Matrix));
        }
        const Matrix world = Read<Matrix>(address + first + n * stride);
        if (!IsAffine(world)) {
            continue;
        }
        placed = true;
        header.cascades_with_casters |= mask;
        const bool wind = vegetation && Read<u8>(item + VegetationWind) != 0;
        const bool rigid = category != EnemyCasters && bones.first == Scene::NoBones && !wind;
        const u32 showing = mask & (rigid  ? CascadesShowing(header, range.box, world)
                                    : wind ? CascadesShowingBent(header, range.box, world)
                                           : ~0u);
        if (showing == 0) {
            continue;
        }
        Scene::Draw draw{
            .world_view_proj = world,
            .category = category | (leaf ? Scene::DrawLeaf : 0u),
            .texture = texture,
            .bones = bones.first,
            .bone_count = bones.count,
            .contour_colour = {std::bit_cast<u32>(cut[0]), 0},
        };
        if (category == EnemyCasters && size >= 9 * 16) {
            const auto across = Read<std::array<float, 2>>(address + 4 * 16);
            const auto down = Read<std::array<float, 2>>(address + 5 * 16);
            draw.contour_plane = {across[0], across[1], down[0], down[1]};
            draw.contour_width = Read<float>(address + 7 * 16);
            draw.contour_range = Read<float>(address + 7 * 16 + 4);
            draw.contour_cut = Read<float>(address + 8 * 16 + 12);
            draw.contour_colour[1] = FindTextureAt(item, EnemyCasterMap, Textures::Use::Whole);
        }
        if (wind) {
            const u64 record = address + VegetationHeader + n * stride;
            draw.category |= Scene::DrawWind;
            ReadWind(record, record + VegetationWorld, draw);
        }
        runs.Add(header.casters - behind, showing);
        std::memcpy(&out.casters[header.casters++ - behind], &draw, sizeof(draw));
    }
    runs.Add(header.casters - behind, 0);
    if (!placed) {
        header.lost_casters++;
        return;
    }
    header.caster_items++;
}

// The frame's solid casters, which cut no pixel and bend by no bone or wind: their depth needs a
// World alone. A thread of their own captures them while the draw thread captures the other items;
// what it leaves (others, by key) the draw thread captures after both.
// Those of one large mesh in the far cascades: how many, and their places added up.
struct Standing {
    u32 count = 0;
    std::array<double, 3> places{};
};
struct SolidCasters {
    Output* out = nullptr;
    u64 keys = 0;
    u64 items = 0;
    std::array<u64, 2> blocks{};
    u32 cascades = 0;
    u32 key_count = 0;
    u32 casters = 0;
    u32 caster_items = 0;
    std::array<u32, Scene::MaxCascades> commands{};
    std::array<u32, Scene::MaxCascades> triangles{};
    u32 cascades_with_casters = 0;
    bool far_moved = false;
    std::vector<u32> others;
    std::array<DepthOrder, Scene::MaxCascades> orders;
    // By their first index.
    std::unordered_map<u32, Standing> standings, last_standings;
};
SolidCasters g_solid_casters;
enum class CasterWork : u32 { Ready, Taken, Done };
std::atomic<CasterWork> g_caster_work{CasterWork::Done};

// Whether the item is a solid caster, its draws then added to its cascades.
bool CaptureSolidCaster(SolidCasters& c, u64 item, u32 category) {
    if (category == VegetationCasters || category == EnemyCasters) {
        return false;
    }
    const Output& out = *c.out;
    const u32 mask = Read<u32>(item + CasterMask) & ((1u << c.cascades) - 1);
    const u32 instances = std::max<u32>(Read<u16>(item + ItemInstances), 1);
    const u64 constants = Read<u64>(item + ItemConstants);
    const MeshItemClass* const item_class = FindClass(item);
    MeshRange range;
    if (mask == 0 || item_class == nullptr || constants == 0 || !Holds(c.blocks, constants) ||
        instances * sizeof(Matrix) > Read<u32>(item + ItemConstants + 12) ||
        c.casters + instances > out.room.casters || FindMeshRange(item, range) != Found::Range ||
        range.skinned) {
        return false;
    }
    if (const u64 texture = item_class->texture != 0 ? Read<u64>(item + item_class->texture) : 0;
        texture != 0) {
        const u32 descriptor = Textures::Find(texture);
        if (descriptor == 0 || !Textures::IsOpaque(descriptor)) {
            return false;
        }
    }
    const u64 address = Read<u64>(constants) + Read<s32>(item + ItemConstants + 8);
    bool placed = false;
    CasterRuns runs{
        .out = out,
        .counts = c.commands,
        .triangles = c.triangles,
        .command = {.index_count = range.index_count,
                    .first_index = range.first_depth_index,
                    .vertex_offset = range.vertex_offset},
        .orders = &c.orders,
    };
    const auto& [least, most] = range.box;
    // shortcut: a smaller thing may blink as it moves, a few pixels in the far cascades.
    const bool large =
        SceneRing::far_cascades_kept &&
        std::hypot(most[0] - least[0], most[1] - least[1], most[2] - least[2]) > 10.0f;
    for (u32 n = 0; n < instances; n++) {
        const Matrix world = Read<Matrix>(address + n * sizeof(Matrix));
        if (!IsAffine(world)) {
            continue;
        }
        placed = true;
        c.cascades_with_casters |= mask;
        float depth = 0.0f;
        if (const u32 showing = mask & CascadesShowing(out.header, range.box, world, &depth);
            showing != 0) {
            runs.Add(c.casters, showing, depth);
            std::memcpy(reinterpret_cast<Matrix*>(out.casters) + c.casters++, &world,
                        sizeof(world));
            if (showing >= 4 && large) {
                Standing& standing = c.standings[range.first_index];
                standing.count++;
                for (u32 k = 0; k < 3; k++) {
                    standing.places[k] += world[12 + k];
                }
            }
        }
    }
    runs.Add(c.casters, 0);
    if (!placed) {
        return false;
    }
    c.caster_items++;
    return true;
}

// Captures the frame's solid casters unless the other thread has begun to.
void CaptureSolidCasters() {
    if (CasterWork ready = CasterWork::Ready;
        !g_caster_work.compare_exchange_strong(ready, CasterWork::Taken)) {
        return;
    }
    SolidCasters& c = g_solid_casters;
    Ahead ahead;
    for (u32 i = 0; i < c.key_count; i++) {
        const u32 category = Read<u8>(c.keys + i * 8ull + 3);
        if (!IsCasterCategory(category)) {
            continue;
        }
        FetchAhead(ahead, c.keys, c.items, i, c.key_count, c.blocks);
        if (!CaptureSolidCaster(c, ItemOf(c.keys, c.items, i), category)) {
            c.others.push_back(i);
        }
    }
    for (u32 cascade = 0; cascade < c.cascades; cascade++) {
        c.orders[cascade].Write(c.out->cascade_commands + cascade * c.out->room.casters);
    }
    // Moved by more than the lookup's offset hides, which grows with the texels
    // (CaptureCharacterShadow), but not to where another one stood.
    const double hidden =
        0.05 * std::max(1.0, double{Scene::ShadowSize} / c.out->header.shadow_size);
    c.far_moved = std::ranges::any_of(c.standings, [&](const auto& now) {
        const auto& [count, to] = now.second;
        const auto& [last_count, from] = c.last_standings[now.first];
        const double moved = std::hypot(to[0] - from[0], to[1] - from[1], to[2] - from[2]);
        return last_count == count && moved > hidden && moved < 10.0;
    });
    g_caster_work = CasterWork::Done;
    g_caster_work.notify_one();
}

// The player's graphics settings, read at each frame's start. They only take away from what the
// game's frame asks for.
Settings::Graphics g_graphics;

// Whether the player's settings leave out a category's items.
bool IsTurnedOff(u32 category) {
    return (!g_graphics.outlines &&
            (category == ContourCategory || category == EnemyContourCategory)) ||
           (!g_graphics.distortion && Holds(DistortionCategories, category));
}

// The frame's constants, and the light's view-projection and crops of its shadow pass.
Scene::FrameConstants CaptureCascades(u64 packet, Scene::Header& header) {
    Scene::FrameConstants frame{};
    if (Read<u8>(packet + ShadowsOn) != 0 && g_graphics.shadows != Settings::Quality::Off) {
        header.shadow_size = ShadowSizes[static_cast<u32>(g_graphics.shadows)];
        header.cascades = Read<u32>(packet + ShadowMode) == 2 ? Scene::MaxCascades : 1;
        header.caster_slope_bias = Read<float>(packet + CasterSlopeBias);
    }
    header.light_view_proj = Read<Matrix>(packet + LightViewProj);
    for (u32 c = 0; c < header.cascades; c++) {
        const auto crop = Read<Matrix>(packet + CascadeCrop + c * CascadeStride);
        header.cascade_crops[c] = {crop[0], crop[5], crop[12], crop[13]};
    }
    frame.eye = header.eye;
    frame.cascades = header.cascades;
    return frame;
}

// The characters' shadow (Scene::FrameConstants::character_shadow and the rest), as
// FUN_00675560 and Reflection_gso make it; without its constants in the frame's constant memory
// it stays 0. The shadow maps have size texels a side in use.
void CaptureCharacterShadow(u64 packet, u64 block, u64 overflow, u32 size,
                            Scene::FrameConstants& frame) {
    const float sides = static_cast<float>(Scene::ShadowSides(size));
    const float scale = static_cast<float>(size) / sides;
    frame.shadow_mode = Read<u32>(packet + ShadowMode);
    const u64 constants = Read<u64>(packet + FrameVertexConstants);
    if (constants != 0 && (constants == block || constants == overflow) &&
        Read<u32>(packet + FrameVertexConstants + 12) >= (CharacterShadowRow + 4) * 16) {
        const u64 rows = Read<u64>(constants) + Read<s32>(packet + FrameVertexConstants + 8) +
                         CharacterShadowRow * 16ull;
        frame.character_shadow = Read<std::array<float, 16>>(rows);
        // One cascade is looked up at these coordinates, four through cascade_texture.
        for (u32 row = 0; row < 4 && frame.shadow_mode != 2; row++) {
            frame.character_shadow[row * 4] *= scale;
            frame.character_shadow[row * 4 + 1] *= scale;
        }
        if (Read<u32>(packet + FrameVertexConstants + 12) >= (ShadowOffsetRow + 1) * 16) {
            frame.shadow_offset =
                Read<std::array<float, 4>>(rows + (ShadowOffsetRow - CharacterShadowRow) * 16ull);
            // It keeps a surface from shadowing itself, so it grows with the shadow map's texels.
            // Smaller ones leave it: far from the world's origin the rounding alone needs it.
            for (float& offset : frame.shadow_offset) {
                offset *= std::max(1.0f, static_cast<float>(Scene::ShadowSize) /
                                             static_cast<float>(size));
            }
        }
    }
    frame.shadow_split = Read<std::array<float, 4>>(packet + ShadowSplit);
    frame.kept_cascade = Scene::NoCascade;
    // At Lowest the four lookups fall on one point: texels apart, they would blur the shadow of a
    // character away.
    frame.cascade_texel = size == ShadowSizes.back() ? 0.0f : 1.0f / sides;
    for (u32 c = 0; c < Scene::MaxCascades; c++) {
        const u64 cascade = packet + c * CascadeStride;
        frame.cascade_texture[c] = {Read<float>(cascade + CascadeTexture) * scale,
                                    Read<float>(cascade + CascadeTexture + 0x14) * scale,
                                    Read<float>(cascade + CascadeTexture + 0x30) * scale,
                                    Read<float>(cascade + CascadeTexture + 0x34) * scale};
    }
}

// The frame's light rows, or none when they are not in the frame's constant memory.
void CaptureLight(u64 packet, u64 block, u64 overflow, Scene::FrameConstants& frame,
                  Scene::Header& header) {
    const u64 constants = Read<u64>(packet + LightConstants);
    if (constants == 0 || (constants != block && constants != overflow) ||
        Read<u32>(packet + LightConstants + 12) < sizeof(frame.light)) {
        header.no_light++;
        return;
    }
    std::memcpy(frame.light.data(),
                reinterpret_cast<const void*>(Read<u64>(constants) +
                                              Read<s32>(packet + LightConstants + 8)),
                sizeof(frame.light));
}

float Reciprocal(float value) {
    return value >= 0.0001f || value <= -0.0001f ? 1.0f / value : 10000.0f;
}

float SrgbToLinear(float value) {
    return value > 0.03928f ? std::pow((value + 0.055f) / 1.055f, 2.4f) : value / 12.92f;
}

// The offset and scale of the curve scale x / (x + offset) that FUN_00672380 and FUN_006759f0 make
// of a curve setting k: 1 / k and 1 / k + 1, 1 / k - 1 and 1 / k for a negative k, and a curve
// that leaves x almost as it is for a k near 0.
std::array<float, 2> Curve(float k) {
    if (k > 0.0001f) {
        return {1.0f / k, 1.0f / k + 1.0f};
    }
    if (k < -0.0001f) {
        return {1.0f / k - 1.0f, 1.0f / k};
    }
    return {10000.0f, 10001.0f};
}

// The composite's variant and constants as FUN_00672380 sets them from the frame's settings, but
// those of the renderer's exposure and white (OnDrawFrameEnd), and the bloom's blurs.
void CaptureComposite(u64 packet, u64 renderer, Scene::Header& header) {
    const u64 result = Read<u64>(renderer + AutoExposure + ExposureResult);
    header.exposure_result = result != 0 ? Read<u64>(result) : 0;
    const auto bloom = Read<std::array<float, 3>>(packet + BloomColour);
    auto& c = header.composite_constants;
    c[2] = {bloom[0], bloom[1], bloom[2], Read<float>(packet + CharacterBloom)};
    u32 variant = 0;
    const float tone = Read<u8>(packet + ToneOn) != 0 ? Read<float>(packet + Tone) : 0.0f;
    if (tone > 0.0001f || tone < -0.0001f) {
        variant |= Scene::CompositeTone;
    }
    const std::array<float, 2> curve = Curve(tone);
    c[3] = {curve[0], curve[1], Reciprocal(Read<float>(packet + CharacterTone)), 0.0f};
    // The saturation matrix of the luminance weights 0.3086, 0.6094 and 0.082, each input channel
    // scaled by its gain; the identity without correction.
    c[4] = {1.0f, 0.0f, 0.0f, 0.0f};
    c[5] = {0.0f, 1.0f, 0.0f, 0.0f};
    c[6] = {0.0f, 0.0f, 1.0f, 0.0f};
    if (Read<u8>(packet + CorrectionOn) != 0) {
        const float saturation = Read<float>(packet + Saturation);
        const auto gains = Read<std::array<float, 3>>(packet + CorrectionGains);
        const float rest = 1.0f - saturation;
        const std::array<float, 3> weights{rest * 0.3086f, rest * 0.6094f, rest * 0.082f};
        for (u32 i = 0; i < 3; i++) {
            for (u32 j = 0; j < 3; j++) {
                c[4 + i][j] = gains[i] * (weights[i] + (i == j ? saturation : 0.0f));
            }
        }
        variant |= Scene::CompositeCorrection;
    }
    variant |= g_graphics.outlines && Read<u8>(packet + InkOn) != 0 ? Scene::CompositeContour : 0;
    const bool bloom_on = Read<u8>(packet + BloomOn) != 0 && g_graphics.bloom;
    variant |= bloom_on ? Scene::CompositeBloom : 0;
    variant |= Read<u8>(packet + ExposureOn) != 0 ? Scene::CompositeExposure : 0;
    header.composite = variant;
    // The exposure measures the bloom's down-sample, which stays without the blurs.
    header.bloom_blurs = bloom_on ? Read<u32>(g_module_base + BloomBlurs - ImageBase) : 0;
    header.post_aa = g_graphics.antialiasing && Read<u32>(g_module_base + PostAntiAliasing -
                                                          ImageBase) == PostAntiAliasingOn
                         ? 1
                         : 0;
    header.capture = Read<u64>(packet + CaptureTarget) != 0 ? 1 : 0;
    const auto clear = Read<std::array<float, 3>>(packet + ClearColour);
    header.clear_colour = {SrgbToLinear(clear[0]), SrgbToLinear(clear[1]), SrgbToLinear(clear[2])};
}

// Whether the frame runs SSAO and the depth of field, and what their passes take (FUN_00652800,
// FUN_00650080).
void CaptureSsao(u64 packet, Scene::Header& header) {
    const auto global = [](u64 address) { return g_module_base + address - ImageBase; };
    const bool ssao = g_graphics.ambient_occlusion != Settings::Quality::Off &&
                      Read<u8>(global(SsaoOn)) != 0 && Read<u8>(global(SsaoDepth)) != 0;
    const bool dof = g_graphics.depth_of_field && Read<u8>(global(DofOn)) != 0;
    if (!ssao && !dof && !Motion::Wanted()) {
        return;
    }
    const Matrix projection = Read<Matrix>(packet + Projection);
    Inverse inverse{};
    if (!Invert(projection, inverse)) {
        return;
    }
    for (u32 i = 0; i < 16; i++) {
        header.inverse_projection[i] = static_cast<float>(inverse[i]);
    }
    header.projection_y = projection[5];
    header.ssao_radius = Read<float>(global(SsaoRadius));
    header.ssao_bias = Read<float>(global(SsaoBias));
    header.ssao_blurs = Read<u32>(global(SsaoBlurs));
    const s32 edge = Read<s32>(global(SsaoEdge));
    header.ssao_edge = edge != 0 ? 65535.0f / static_cast<float>(edge) : 0.0f;
    header.ssao_strength = Read<float>(global(SsaoStrength));
    header.ssao_offset = Read<float>(global(SsaoOffset));
    header.ssao = !ssao                                                         ? 0
                  : g_graphics.ambient_occlusion == Settings::Quality::Original ? 1
                                                                                : Scene::HalfSsao;
    // As FUN_00650080: a range below 1 counts as 1.
    const float range = Read<float>(global(DofRange));
    header.dof_focus = Read<float>(global(DofFocus));
    header.dof_inverse_range = range < 1.0f ? 1.0f : 1.0f / range;
    header.dof = dof ? 1 : 0;
}

// A little more than the game's own 16:9, which its projection holds rounded.
constexpr float GameAspect = 1.79f;

// Whether the frame runs the sky pass and its fog, the pass's constants as FUN_006759f0 sets them,
// and how the fog measures.
void CaptureSky(u64 packet, Scene::FrameConstants& frame, Scene::Header& header) {
    header.sky_pass = (Read<u32>(packet + SkyOn) != 0 ? Scene::SkyPass : 0) |
                      (Read<u8>(packet + FogOn) != 0 ? Scene::SkyFog : 0);
    const float near = Read<float>(packet + CameraNear);
    const std::array<float, 3> starts{Read<float>(packet + FogStart),
                                      Read<float>(packet + SkyStart),
                                      Read<float>(packet + InkFadeStart)};
    const auto fog = Read<std::array<float, 3>>(packet + FogColour);
    const std::array<float, 2> curve = Curve(Read<float>(packet + FogCurve));
    auto& c = frame.sky_constants;
    c[0] = {starts[0], starts[1], starts[2], near};
    c[1] = {Reciprocal(Read<float>(packet + FogEnd) - starts[0]),
            Reciprocal(Read<float>(packet + SkyEnd) - starts[1]),
            Reciprocal(Read<float>(packet + InkFadeEnd) - starts[2]),
            1.0f - near / Read<float>(packet + CameraFar)};
    c[2] = {fog[0], fog[1], fog[2], 0.0f};
    c[3] = {Read<float>(packet + SkyBrightness), Read<float>(packet + CharacterTone), curve[0],
            curve[1]};
    // Every curve ends at 1.
    if (header.sky_pass == (Scene::SkyPass | Scene::SkyFog) && c[1][0] > 0.0f) {
        header.fog_covers = Read<float>(packet + FogEnd);
    }
    // The ink contours fade with the fog alone.
    if (header.sky_pass != (Scene::SkyPass | Scene::SkyFog)) {
        c[0] = c[1] = {};
    }
    g_sky = c;
    // For the player's cameras alone: an event's fog stays the game's.
    const Matrix projection = Read<Matrix>(packet + Projection);
    const bool wider = g_graphics.field_of_view > 100 || projection[5] > GameAspect * projection[0];
    const float share =
        wider ? std::sqrt(FieldOfView::KeptShare(Read<u32>(packet + PacketFrame))) : 0.0f;
    g_view_slopes = {share / projection[0], share / projection[5]};
    frame.view_slopes = g_view_slopes;
}

// The frame's point lights, copied into its pixel rows: none when they are not in the frame's
// constant memory or find no room.
void CapturePointLights(Output& out, u64 packet, u64 block, u64 overflow,
                        Scene::FrameConstants& frame) {
    Scene::Header& header = out.header;
    frame.point_lights = {Scene::NoConstants, 0, 0, 0};
    const u64 constants = Read<u64>(packet + PointLightConstants);
    const u32 size = std::min(Read<u32>(packet + PointLightConstants + 12), PointLightBytes);
    const u32 rows = size / PointLightRecordBytes * (PointLightRecordBytes / 16);
    if (constants == 0 || (constants != block && constants != overflow) || rows == 0) {
        return;
    }
    if (header.pixel_rows + rows > out.room.pixel_rows) {
        header.full |= Scene::FullPixels;
        header.lost_pixel_constants++;
        return;
    }
    std::memcpy(out.pixel_rows + header.pixel_rows * 16ull,
                reinterpret_cast<const void*>(Read<u64>(constants) +
                                              Read<s32>(packet + PointLightConstants + 8)),
                rows * 16ull);
    frame.point_lights = {header.pixel_rows, size / PointLightRecordBytes, 0, 0};
    header.pixel_rows += rows;
}

// The reflection's rows after a draw's pixel constants (Scene::ReflectionRows): the words that
// move its coordinates (ReflectionWords, shift dwords on) and its texture; without them the draw
// goes without the reflection.
void CaptureReflection(Output& out, u64 address, u32 size, u64 texture, u32 shift, u32 flags,
                       Extra& extra, PixelConstants& pixel) {
    Scene::Header& header = out.header;
    if (pixel.count == 0 || size < (ReflectionWords.back() + shift + 1) * 4 ||
        pixel.first + pixel.count != header.pixel_rows) {
        return;
    }
    if (header.pixel_rows + Scene::ReflectionRows > out.room.pixel_rows) {
        header.full |= Scene::FullPixels;
        return;
    }
    std::array<u32, 12> rows{};
    for (u32 i = 0; i < ReflectionWords.size(); i++) {
        rows[i] = Read<u32>(address + (ReflectionWords[i] + shift) * 4ull);
    }
    rows[8] = texture != 0 ? Textures::FindMap(texture, g_frame) : 0;
    std::memcpy(out.pixel_rows + header.pixel_rows * 16ull, rows.data(), sizeof(rows));
    header.pixel_rows += Scene::ReflectionRows;
    pixel.count += Scene::ReflectionRows;
    extra.flags |= flags;
}

// A character's program variant: the point lights, and the reflection.
void CaptureCharacter(Output& out, u64 item, u64 address, u32 size, Extra& extra,
                      PixelConstants& pixel) {
    const u32 variant = Read<u16>(item + ItemVariant) & CharacterVariantBits;
    extra.flags |= (variant & CharacterLights) != 0 ? Scene::DrawLights : 0u;
    extra.flags |= (variant & (CharacterNormal | CharacterGradation)) << Scene::DrawVariantShift;
    if ((variant & CharacterNormal) != 0) {
        extra.contour_colour[1] = FindTextureAt(item, CharacterNormalMap);
    }
    if ((variant & CharacterReflection) != 0) {
        CaptureReflection(
            out, address, size, Read<u64>(item + ReflectionTexture), 0,
            Scene::DrawReflection |
                (Read<u8>(item + ReflectionAdds) != 0 ? Scene::DrawReflectionAdd : 0u),
            extra, pixel);
    }
}

// An entry of an effect list as FUN_006765e0 sorts it.
struct EffectEntry {
    u32 item;
    u8 order;
    u16 group;
    u16 depth;
};

// FUN_00678080's order: by group, then order, then depth, far first.
bool EffectBefore(const EffectEntry& a, const EffectEntry& b) {
    if (a.group != b.group) {
        return a.group < b.group;
    }
    if (a.order != b.order) {
        return a.order < b.order;
    }
    return a.depth > b.depth;
}

bool EffectTied(const EffectEntry& a, const EffectEntry& b) {
    return !EffectBefore(a, b) && !EffectBefore(b, a);
}

// Sorts the median of a, b and c to b.
void EffectMedian(EffectEntry* a, EffectEntry* b, EffectEntry* c) {
    if (EffectBefore(*b, *a)) {
        std::swap(*a, *b);
    }
    if (EffectBefore(*c, *b)) {
        std::swap(*b, *c);
        if (EffectBefore(*b, *a)) {
            std::swap(*a, *b);
        }
    }
}

// Moves the hole at `hole` of a heap of `bottom` entries to its bottom, then `value` up to where
// it belongs.
void EffectHeapHole(EffectEntry* first, ptrdiff_t hole, ptrdiff_t bottom, EffectEntry value) {
    const ptrdiff_t top = hole;
    ptrdiff_t child = 2 * hole + 2;
    for (; child < bottom; child = 2 * child + 2) {
        if (EffectBefore(first[child], first[child - 1])) {
            child--;
        }
        first[hole] = first[child];
        hole = child;
    }
    if (child == bottom) {
        first[hole] = first[bottom - 1];
        hole = bottom - 1;
    }
    for (ptrdiff_t parent = (hole - 1) / 2; top < hole && EffectBefore(first[parent], value);
         parent = (hole - 1) / 2) {
        first[hole] = first[parent];
        hole = parent;
    }
    first[hole] = value;
}

// Splits [first, last) around a median guess: the entries tied with it gathered in the returned
// span, those before it below and those after it above.
std::pair<EffectEntry*, EffectEntry*> EffectPartition(EffectEntry* first, EffectEntry* last) {
    EffectEntry* const mid = first + (last - first) / 2;
    const ptrdiff_t span = last - 1 - first;
    if (span > 40) {
        const ptrdiff_t step = (span + 1) / 8;
        EffectMedian(first, first + step, first + 2 * step);
        EffectMedian(mid - step, mid, mid + step);
        EffectMedian(last - 1 - 2 * step, last - 1 - step, last - 1);
        EffectMedian(first + step, mid, last - 1 - step);
    } else {
        EffectMedian(first, mid, last - 1);
    }
    EffectEntry* pfirst = mid;
    EffectEntry* plast = pfirst + 1;
    while (first < pfirst && EffectTied(pfirst[-1], *pfirst)) {
        pfirst--;
    }
    while (plast < last && EffectTied(*plast, *pfirst)) {
        plast++;
    }
    EffectEntry* gfirst = plast;
    EffectEntry* glast = pfirst;
    for (;;) {
        for (; gfirst < last; gfirst++) {
            if (EffectBefore(*pfirst, *gfirst)) {
                continue;
            }
            if (EffectBefore(*gfirst, *pfirst)) {
                break;
            }
            std::swap(*plast++, *gfirst);
        }
        for (; first < glast; glast--) {
            if (EffectBefore(glast[-1], *pfirst)) {
                continue;
            }
            if (EffectBefore(*pfirst, glast[-1])) {
                break;
            }
            std::swap(*--pfirst, glast[-1]);
        }
        if (glast == first && gfirst == last) {
            return {pfirst, plast};
        }
        if (glast == first) {
            if (plast != gfirst) {
                std::swap(*pfirst, *plast);
            }
            plast++;
            std::swap(*pfirst++, *gfirst++);
        } else if (gfirst == last) {
            std::swap(*--glast, *--pfirst);
            std::swap(*pfirst, *--plast);
        } else {
            std::swap(*gfirst++, *--glast);
        }
    }
}

// FUN_00678080 step for step: it does not keep tied entries in their order past 32 entries, and
// which way it turns them decides how effects that blend over each other stack (the gravity
// storm's pale core).
void EffectSortFirst(EffectEntry* first, EffectEntry* last, ptrdiff_t ideal) {
    for (;;) {
        if (last - first <= 32) {
            // The game's insertion sort, which keeps tied entries in their order.
            std::stable_sort(first, last, EffectBefore);
            return;
        }
        if (ideal <= 0) {
            const ptrdiff_t count = last - first;
            for (ptrdiff_t hole = count / 2; hole > 0;) {
                hole--;
                EffectHeapHole(first, hole, count, first[hole]);
            }
            for (; last - first >= 2; last--) {
                const EffectEntry value = last[-1];
                last[-1] = first[0];
                EffectHeapHole(first, 0, last - 1 - first, value);
            }
            return;
        }
        const auto [tied_first, tied_last] = EffectPartition(first, last);
        ideal = ideal / 2 + ideal / 4;
        if (tied_first - first < last - tied_last) {
            EffectSortFirst(first, tied_first, ideal);
            first = tied_last;
        } else {
            EffectSortFirst(tied_last, last, ideal);
            last = tied_first;
        }
    }
}

// The order FUN_006765e0 draws a list in: FUN_00678080's order; each group's depths made to fall;
// then by depth, far first, the order kept among equal depths (FUN_00676bc0).
void SortEffects(std::span<EffectEntry> entries) {
    EffectSortFirst(entries.data(), entries.data() + entries.size(),
                    static_cast<ptrdiff_t>(entries.size()));
    for (size_t i = 1; i < entries.size(); i++) {
        if (entries[i].group == entries[i - 1].group) {
            entries[i].depth = std::min(entries[i].depth, entries[i - 1].depth);
        }
    }
    std::ranges::stable_sort(entries, std::ranges::greater{}, &EffectEntry::depth);
}

// A draw and a command for an effect material item of list l with its pixel rows
// (Scene::EffectRows, SmokeRows or DeformRows), and the smoke's normal map in slot 2 after it
// (normal_map); false when its class is another, or its constants, mesh, normal map or room are
// missing.
bool CaptureEffect(Output& out, u64 item, u32 l, const Inverse& inverse, u64 block, u64 overflow,
                   u64& normal_map) {
    Scene::Header& header = out.header;
    const MeshItemClass* const item_class = FindClass(item);
    const bool smoke = item_class != nullptr && item_class->vtable == SmokeClass;
    const bool deform = item_class != nullptr && item_class->vtable == DeformClass;
    const u32 smoke_programs = smoke ? Read<u16>(item + SmokePrograms) : 0;
    const u16 variant = smoke ? Read<u16>(item + SmokeVariant) : 0;
    if ((variant & SmokeNormalMapBound) != 0) {
        normal_map = Read<u64>(item + SmokeNormalMap);
    }
    const u64 vertex = Read<u64>(item + ItemConstants);
    const u64 pixel = Read<u64>(item + ItemPixelConstants);
    if (item_class == nullptr || (item_class->vtable != EffectClass && !smoke && !deform) ||
        (variant & SmokeSecondBinding) != 0 ||
        ((smoke_programs & SmokeNormal) != 0 && normal_map == 0) ||
        (smoke_programs >> SmokeDepthShift) >= Scene::EffectDepthModes || vertex == 0 ||
        (vertex != block && vertex != overflow) ||
        Read<u32>(item + ItemConstants + 12) < (smoke    ? SmokeVertexBytes
                                                : deform ? DeformVertexBytes
                                                         : EffectVertexBytes) ||
        pixel == 0 || (pixel != block && pixel != overflow) ||
        Read<u32>(item + ItemPixelConstants + 12) < (smoke ? SmokePixelBytes : 16)) {
        return false;
    }
    const u64 address = Read<u64>(vertex) + Read<s32>(item + ItemConstants + 8);
    const Matrix world_view_proj = Read<Matrix>(address);
    std::array<float, 3> position;
    MeshRange range;
    if (!IsWorldViewProj(world_view_proj, inverse, position)) {
        return false;
    }
    if (header.draws == out.room.draws) {
        header.full |= Scene::FullDraws;
        header.overflow++;
        return false;
    }
    if (!FindMeshRange(item, header, range)) {
        return false;
    }
    const u32 row_count = smoke ? Scene::SmokeRows : deform ? Scene::DeformRows : Scene::EffectRows;
    if (header.pixel_rows + row_count > out.room.pixel_rows) {
        header.full |= Scene::FullPixels;
        header.lost_pixel_constants++;
        return false;
    }
    const u32 first_row = header.pixel_rows;
    u8* const rows = out.pixel_rows + first_row * 16ull;
    const u64 pixel_address = Read<u64>(pixel) + Read<s32>(item + ItemPixelConstants + 8);
    const u32 pixel_rows = smoke ? SmokePixelBytes / 16 : 1;
    std::memcpy(rows, reinterpret_cast<const void*>(pixel_address), pixel_rows * 16ull);
    const std::span<const u32> vertex_rows = smoke    ? std::span<const u32>{SmokeVertexRows}
                                             : deform ? std::span<const u32>{DeformVertexRows}
                                                      : std::span<const u32>{EffectVertexRows};
    for (u32 r = 0; r < vertex_rows.size(); r++) {
        std::memcpy(rows + (pixel_rows + r) * 16ull,
                    reinterpret_cast<const void*>(address + vertex_rows[r] * 16ull), 16);
    }
    if (smoke) {
        const u32 descriptor = normal_map != 0 ? Textures::FindMap(normal_map, g_frame) : 0;
        std::memcpy(rows + SmokeEyeRow * 16ull, &descriptor, sizeof(descriptor));
    }
    if (deform) {
        const u32 descriptor = FindTextureAt(item, DeformMap, Textures::Use::Whole);
        std::memcpy(rows + (Scene::DeformRows - 1) * 16ull + 4, &descriptor, sizeof(descriptor));
    }
    header.pixel_rows += row_count;
    // Each with its depth mode where the material's own programs have it.
    const u32 programs =
        smoke ? (smoke_programs & SmokeProgramBits) | Scene::DrawSmoke |
                    smoke_programs >> SmokeDepthShift << EffectDepthShift
        : deform
            ? DeformPixelPrograms | Scene::DrawDeform |
                  (Read<u8>(item + DeformPrograms) >> DeformDepthShift) % Scene::EffectDepthModes
                      << EffectDepthShift
            : Read<u8>(item + EffectPrograms);
    const Bones bones = CaptureBones(out, item, range);
    header.skinned_draws += bones.first != Scene::NoBones ? 1 : 0;
    const Scene::Draw draw{
        .world_view_proj = world_view_proj,
        .category = programs | Scene::DrawEffect,
        .texture = smoke || (programs & EffectTex) != 0 ? FindTexture(item, *item_class) : 0,
        .bones = bones.first,
        .bone_count = bones.count,
        .pixel_constants = first_row,
        .pixel_rows = row_count,
    };
    const u32 first_draw = header.draws;
    std::memcpy(&out.draws[header.draws++], &draw, sizeof(draw));
    Extend(header.effects[l], header.commands);
    WriteCommand(out, range, first_draw);
    if (header.half_effects != 0) {
        header.effect_screens += Meshes::ScreensOf(
            Read<u64>(Read<u64>(item + ItemDrawObject) + DrawMesh),
            range.first_index - range.first_mesh_index, range.index_count, world_view_proj);
    }
    return true;
}

// What a draw adds for its programs' variant: its culling, and for G_BG_Main or G_BG_Vblend the
// variant byte and the descriptors of the maps its programs read.
void CaptureVariant(u64 item, u32 category, Extra& extra) {
    const u32 variant = Read<u16>(item + ItemVariant) & 0xff;
    extra.flags |= CullsBack(category, variant) ? Scene::DrawCull : 0u;
    if (category == EnemyCoreCategory || category == EnemyCoreBlendCategory) {
        extra.contour_colour[0] = FindTextureAt(item, EnemyCoreRamp);
    }
    if (category == DummyCategory && (variant & CardDither) != 0) {
        extra.flags |= VariantDither << Scene::DrawVariantShift;
    }
    if (Holds(MainCategories, category)) {
        extra.flags |= variant << Scene::DrawVariantShift;
        if ((variant & MainSpecular) != 0) {
            extra.contour_colour[0] = FindTextureAt(item, MainSpecularMap);
        }
        if ((variant & MainNormal) != 0) {
            extra.contour_colour[1] = FindTextureAt(item, MainNormalMap);
        }
    } else if (category == VblendCategory) {
        extra.flags |= variant << Scene::DrawVariantShift;
        extra.contour_colour[0] = FindTextureAt(item, VblendSecond);
        if ((variant & VblendSpecular) != 0) {
            extra.contour_colour[1] = FindTextureAt(item, VblendSpecularMap);
        }
        if ((variant & VblendSubSpecular) != 0) {
            extra.contour_cut = std::bit_cast<float>(FindTextureAt(item, VblendSubSpecularMap));
        }
    } else if (category == MblendCategory) {
        // Specular comes with its maps' row (CaptureMblendMaps).
        extra.flags |= (variant & MblendVariantBits & ~MblendSpecular) << Scene::DrawVariantShift;
        extra.contour_colour[0] = FindTextureAt(item, MblendSecond);
        extra.contour_colour[1] = FindTextureAt(item, MblendMask);
    }
}

// A G_BG_Mblend Specular draw's specular maps: their descriptors in a row after its pixel
// constants, and the Specular bit; without the row the draw goes without the highlight.
void CaptureMblendMaps(Output& out, u64 item, Extra& extra, PixelConstants& pixel) {
    Scene::Header& header = out.header;
    if ((Read<u16>(item + ItemVariant) & MblendSpecular) == 0 || pixel.count == 0 ||
        pixel.first + pixel.count != header.pixel_rows) {
        return;
    }
    if (header.pixel_rows == out.room.pixel_rows) {
        header.full |= Scene::FullPixels;
        return;
    }
    const std::array<u32, 4> row{FindTextureAt(item, MblendSpecularMap),
                                 FindTextureAt(item, MblendSecondSpecularMap), 0, 0};
    std::memcpy(out.pixel_rows + header.pixel_rows++ * 16ull, row.data(), sizeof(row));
    pixel.count++;
    extra.flags |= MblendSpecular << Scene::DrawVariantShift;
}

// A draw and a command for a blended background item (Scene::Header::blended), its constants World
// and World * ViewProj, or World * ViewProj alone; false when its constants, mesh or room are
// missing.
bool CaptureBlended(Output& out, u64 item, u32 category, Scene::CommandRange& commands,
                    const Inverse& inverse, u64 block, u64 overflow) {
    Scene::Header& header = out.header;
    const MeshItemClass* const item_class = FindClass(item);
    const u64 constants = Read<u64>(item + ItemConstants);
    const u32 size = Read<u32>(item + ItemConstants + 12);
    if (item_class == nullptr || constants == 0 || (constants != block && constants != overflow) ||
        size < sizeof(Matrix)) {
        return false;
    }
    const u64 address = Read<u64>(constants) + Read<s32>(item + ItemConstants + 8);
    const Matrix first = Read<Matrix>(address);
    const bool two = size >= 2 * sizeof(Matrix);
    const Matrix second = two ? Read<Matrix>(address + sizeof(Matrix)) : Matrix{};
    std::array<float, 3> position;
    Matrix world_view_proj;
    if (two && IsProduct(first, header.view_proj, second)) {
        world_view_proj = second;
    } else if (IsWorldViewProj(first, inverse, position)) {
        world_view_proj = first;
    } else if (size >= CharacterWorldViewProj + sizeof(Matrix) &&
               IsWorldViewProj(Read<Matrix>(address + CharacterWorldViewProj), inverse, position)) {
        world_view_proj = Read<Matrix>(address + CharacterWorldViewProj);
    } else {
        return false;
    }
    MeshRange range;
    if (header.draws == out.room.draws) {
        header.full |= Scene::FullDraws;
        header.overflow++;
        return false;
    }
    if (!FindMeshRange(item, header, range)) {
        return false;
    }
    Extra extra = FindExtra(item, *item_class, block, overflow, address, size);
    CaptureVariant(item, category, extra);
    PixelConstants pixel = CapturePixelConstants(out, item, block, overflow);
    if (category == GlassesCategory) {
        // As a character's, so the wearer does not shadow them.
        extra.flags |= Scene::DrawOpaque;
        CaptureShadowBox(address, size, GlassesShadowBoxRow, extra);
        if ((Read<u16>(item + ItemVariant) & GlassesReflection) != 0) {
            CaptureReflection(out, address, size, Read<u64>(item + GlassesReflectionTexture),
                              GlassesReflectionShift, Scene::DrawReflection, extra, pixel);
        }
    }
    const bool core = category == EnemyCoreBlendCategory;
    if (item_class->vtable == BlendedCharacterClass || core) {
        // The alpha, the first word of a row after the draw's.
        std::array<float, 4> alpha{};
        if (pixel.count == 0 || !ReadPixelConstants(item, core ? EnemyCoreAlpha : BlendedAlpha,
                                                    block, overflow, alpha)) {
            return false;
        }
        if (header.pixel_rows == out.room.pixel_rows) {
            header.full |= Scene::FullPixels;
            header.lost_pixel_constants++;
            return false;
        }
        std::memcpy(out.pixel_rows + header.pixel_rows++ * 16ull, alpha.data(), sizeof(alpha));
        pixel.count++;
    }
    if (item_class->vtable == BlendedCharacterClass) {
        extra.flags = Scene::DrawOpaque | Scene::DrawBlend;
        CaptureCharacterShape(address, size, extra);
        if ((Read<u16>(item + ItemVariant) & CharacterNormal) != 0) {
            extra.flags |= CharacterNormal << Scene::DrawVariantShift;
            extra.contour_colour[1] = FindTextureAt(item, CharacterNormalMap);
        }
    }
    const u32 first_draw = header.draws;
    const Scene::Draw draw =
        AddDraw(out, world_view_proj, category, FindItemTexture(item, category, *item_class),
                CaptureBones(out, item, range), extra, pixel);
    Extend(commands, header.commands);
    WriteStaged(out, range, first_draw);
    AddReceiver(out, 1, draw);
    return true;
}

const EnemyLayout* FindEnemyLayout(u64 item) {
    const u64 vtable = Read<u64>(item) - g_module_base + ImageBase;
    const auto found = std::ranges::find(EnemyLayouts, vtable, &EnemyLayout::vtable);
    return found != EnemyLayouts.end() ? &*found : nullptr;
}

// A draw and a command in commands for an enemy's body or contour shell with its rows
// (Scene::EnemyRows); false when its class is another, or its constants, mesh or room are
// missing.
bool CaptureEnemy(Output& out, u64 item, u32 category, Scene::CommandRange& commands,
                  const Inverse& inverse, u64 block, u64 overflow) {
    Scene::Header& header = out.header;
    const MeshItemClass* const item_class = FindClass(item);
    const EnemyLayout* const layout = FindEnemyLayout(item);
    const u64 vertex = Read<u64>(item + ItemConstants);
    const u64 pixel = Read<u64>(item + ItemPixelConstants);
    if (item_class == nullptr || layout == nullptr || vertex == 0 ||
        (vertex != block && vertex != overflow) ||
        Read<u32>(item + ItemConstants + 12) < (layout->words.back() + 1) * 4 || pixel == 0 ||
        (pixel != block && pixel != overflow) ||
        Read<u32>(item + ItemPixelConstants + 12) < layout->pixel_bytes) {
        return false;
    }
    const u64 address = Read<u64>(vertex) + Read<s32>(item + ItemConstants + 8);
    const Matrix world_view_proj = Read<Matrix>(address + layout->world_view_proj * 16ull);
    std::array<float, 3> position;
    MeshRange range;
    if (!IsWorldViewProj(world_view_proj, inverse, position)) {
        return false;
    }
    if (header.draws == out.room.draws) {
        header.full |= Scene::FullDraws;
        header.overflow++;
        return false;
    }
    if (!FindMeshRange(item, header, range)) {
        return false;
    }
    if (header.pixel_rows + Scene::EnemyRows > out.room.pixel_rows) {
        header.full |= Scene::FullPixels;
        header.lost_pixel_constants++;
        return false;
    }
    const u32 first_row = header.pixel_rows;
    u8* const rows = out.pixel_rows + first_row * 16ull;
    std::array<float, 4> scale{};
    std::memcpy(
        scale.data(),
        reinterpret_cast<const void*>(Read<u64>(pixel) + Read<s32>(item + ItemPixelConstants + 8)),
        layout->pixel_bytes);
    std::memcpy(rows, scale.data(), 16);
    for (u32 r = 0; r < layout->rows.size(); r++) {
        std::memcpy(rows + (1 + r) * 16ull,
                    reinterpret_cast<const void*>(address + layout->rows[r] * 16ull), 16);
    }
    const std::array<float, 4> terms{
        Read<float>(address + layout->words[0] * 4), Read<float>(address + layout->words[1] * 4),
        Read<float>(address + layout->words[2] * 4),
        std::bit_cast<float>(FindTextureAt(item, layout->displacement, Textures::Use::Whole))};
    std::memcpy(rows + (1 + layout->rows.size()) * 16ull, terms.data(), 16);
    header.pixel_rows += Scene::EnemyRows;
    const Bones bones = CaptureBones(out, item, range);
    header.skinned_draws += bones.first != Scene::NoBones ? 1 : 0;
    const Scene::Draw draw{
        .world_view_proj = world_view_proj,
        .category = category | layout->flags,
        .texture = FindTexture(item, *item_class),
        .bones = bones.first,
        .bone_count = bones.count,
        .pixel_constants = first_row,
        .pixel_rows = Scene::EnemyRows,
    };
    const u32 first_draw = header.draws;
    std::memcpy(&out.draws[header.draws++], &draw, sizeof(draw));
    AddMover(out, item, range, draw);
    g_drawn[std::min<size_t>(category, Categories - 1)]++;
    Extend(commands, header.commands);
    WriteStaged(out, range, first_draw);
    return true;
}

// A draw and a command for a distortion item of a part of Scene::Header::distortions, with its
// rows (Scene::DistortionRows); false when its class is another, or its constants, mesh or room
// are missing.
bool CaptureDistortion(Output& out, u64 item, u32 category, Scene::CommandRange& commands,
                       const Inverse& inverse, u64 block, u64 overflow) {
    Scene::Header& header = out.header;
    const MeshItemClass* const item_class = FindClass(item);
    const u64 vertex = Read<u64>(item + ItemConstants);
    const u64 pixel = Read<u64>(item + ItemPixelConstants);
    if (item_class == nullptr || vertex == 0 || (vertex != block && vertex != overflow)) {
        return false;
    }
    const bool refraction = Holds(RefractionClasses, item_class->vtable);
    if (refraction ? Read<u32>(item + ItemConstants + 12) < RefractionVertexBytes
                   : !Holds(DistortionClasses, item_class->vtable) ||
                         Read<u32>(item + ItemConstants + 12) < DistortionVertexBytes ||
                         pixel == 0 || (pixel != block && pixel != overflow) ||
                         Read<u32>(item + ItemPixelConstants + 12) < 4) {
        return false;
    }
    const u64 address = Read<u64>(vertex) + Read<s32>(item + ItemConstants + 8);
    const Matrix world_view_proj = Read<Matrix>(address);
    std::array<float, 3> position;
    MeshRange range;
    if (!IsWorldViewProj(world_view_proj, inverse, position)) {
        return false;
    }
    if (header.draws == out.room.draws) {
        header.full |= Scene::FullDraws;
        header.overflow++;
        return false;
    }
    if (!FindMeshRange(item, header, range)) {
        return false;
    }
    const std::span<const u32> vertex_rows = refraction
                                                 ? std::span<const u32>{RefractionVertexRows}
                                                 : std::span<const u32>{DistortionVertexRows};
    const u32 row_count = 1 + static_cast<u32>(vertex_rows.size());
    if (header.pixel_rows + row_count > out.room.pixel_rows) {
        header.full |= Scene::FullPixels;
        header.lost_pixel_constants++;
        return false;
    }
    const u32 first_row = header.pixel_rows;
    u8* const rows = out.pixel_rows + first_row * 16ull;
    const std::array<float, 4> strength{
        refraction ? Read<float>(address + RefractionStrength * 4)
                   : Read<float>(Read<u64>(pixel) + Read<s32>(item + ItemPixelConstants + 8))};
    std::memcpy(rows, strength.data(), 16);
    for (u32 r = 0; r < vertex_rows.size(); r++) {
        std::memcpy(rows + (1 + r) * 16ull,
                    reinterpret_cast<const void*>(address + vertex_rows[r] * 16ull), 16);
    }
    header.pixel_rows += row_count;
    const Bones bones = CaptureBones(out, item, range);
    header.skinned_draws += bones.first != Scene::NoBones ? 1 : 0;
    const Scene::Draw draw{
        .world_view_proj = world_view_proj,
        .category = category | Scene::DrawEffect |
                    (refraction ? Scene::DrawRefraction : Scene::DrawDistortion),
        .texture = refraction ? 0 : FindTexture(item, *item_class),
        .bones = bones.first,
        .bone_count = bones.count,
        .pixel_constants = first_row,
        .pixel_rows = row_count,
    };
    const u32 first_draw = header.draws;
    std::memcpy(&out.draws[header.draws++], &draw, sizeof(draw));
    g_drawn[std::min<size_t>(category, Categories - 1)]++;
    if (!Extend(commands, header.commands)) {
        header.scattered_commands++;
    }
    WriteCommand(out, range, first_draw);
    return true;
}

// A draw and a command for a gravity stone with its rows (Scene::GStoneViewRows after its pixel
// constants); false when its class is another, or its constants, mesh or room are missing.
bool CaptureGStone(Output& out, u64 item, u32 category, const Inverse& inverse, u64 block,
                   u64 overflow) {
    Scene::Header& header = out.header;
    const MeshItemClass* const item_class = FindClass(item);
    const u64 vertex = Read<u64>(item + ItemConstants);
    if (item_class == nullptr || !Holds(GStoneClasses, item_class->vtable) || vertex == 0 ||
        (vertex != block && vertex != overflow) ||
        Read<u32>(item + ItemConstants + 12) < (GStoneWorldViewProjRow + 4) * 16) {
        return false;
    }
    const u64 address = Read<u64>(vertex) + Read<s32>(item + ItemConstants + 8);
    const Matrix world_view_proj = Read<Matrix>(address + GStoneWorldViewProjRow * 16ull);
    std::array<float, 3> position;
    MeshRange range;
    if (!IsWorldViewProj(world_view_proj, inverse, position)) {
        return false;
    }
    if (header.draws == out.room.draws) {
        header.full |= Scene::FullDraws;
        header.overflow++;
        return false;
    }
    if (!FindMeshRange(item, header, range)) {
        return false;
    }
    PixelConstants pixel = CapturePixelConstants(out, item, block, overflow);
    if (pixel.count == 0 || header.pixel_rows + Scene::GStoneViewRows > out.room.pixel_rows) {
        header.full |= pixel.count != 0 ? Scene::FullPixels : 0u;
        return false;
    }
    std::memcpy(out.pixel_rows + header.pixel_rows * 16ull,
                reinterpret_cast<const void*>(address + GStoneViewRow * 16ull),
                Scene::GStoneViewRows * 16ull);
    header.pixel_rows += Scene::GStoneViewRows;
    pixel.count += Scene::GStoneViewRows;
    Extra extra;
    extra.contour_colour[1] = FindTextureAt(item, GStoneNormalMap);
    const u32 first_draw = header.draws;
    const Scene::Draw draw = AddDraw(out, world_view_proj, category, FindTexture(item, *item_class),
                                     CaptureBones(out, item, range), extra, pixel);
    AddCommand(out, range, first_draw, draw);
    return true;
}

// The depth mode a pass draws a distortion or refraction item with, from its variant byte.
// shortcut: a mode past the game's eight draws as the last; the game's switch keeps the state
// before it. None was seen.
u32 DistortionMode(u32 variant) {
    return std::min((variant & 0xffu) >> 1, Scene::EffectDepthModes - 1);
}

bool IsVein(u64 item, u64 vein_class) {
    const MeshItemClass* const item_class = FindClass(item);
    return item_class != nullptr && item_class->vtable == vein_class;
}

// A draw and a command for a vein item, as an effect of the list after the transparents with its
// pixel rows (Scene::VeinRows); false when its constants, mesh or room are missing.
bool CaptureVein(Output& out, u64 item, u32 category, Scene::CommandRange& commands,
                 const Inverse& inverse, u64 block, u64 overflow) {
    Scene::Header& header = out.header;
    const MeshItemClass* const item_class = FindClass(item);
    const u64 vertex = Read<u64>(item + ItemConstants);
    const u64 pixel = Read<u64>(item + ItemPixelConstants);
    if (item_class == nullptr || vertex == 0 || (vertex != block && vertex != overflow) ||
        Read<u32>(item + ItemConstants + 12) < VeinVertexBytes || pixel == 0 ||
        (pixel != block && pixel != overflow) || Read<u32>(item + ItemPixelConstants + 12) < 16) {
        return false;
    }
    const u64 address = Read<u64>(vertex) + Read<s32>(item + ItemConstants + 8);
    const Matrix world_view_proj = Read<Matrix>(address);
    std::array<float, 3> position;
    MeshRange range;
    if (!IsWorldViewProj(world_view_proj, inverse, position) ||
        !FindMeshRange(item, header, range)) {
        return false;
    }
    if (header.draws == out.room.draws) {
        header.full |= Scene::FullDraws;
        header.overflow++;
        return false;
    }
    if (header.pixel_rows + Scene::VeinRows > out.room.pixel_rows) {
        header.full |= Scene::FullPixels;
        header.lost_pixel_constants++;
        return false;
    }
    const u32 first_row = header.pixel_rows;
    u8* const rows = out.pixel_rows + first_row * 16ull;
    std::memcpy(
        rows,
        reinterpret_cast<const void*>(Read<u64>(pixel) + Read<s32>(item + ItemPixelConstants + 8)),
        16);
    for (u32 r = 0; r < VeinVertexRows.size(); r++) {
        std::memcpy(rows + (1 + r) * 16ull,
                    reinterpret_cast<const void*>(address + VeinVertexRows[r] * 16ull), 16);
    }
    header.pixel_rows += Scene::VeinRows;
    const Bones bones = CaptureBones(out, item, range);
    header.skinned_draws += bones.first != Scene::NoBones ? 1 : 0;
    const Scene::Draw draw{
        .world_view_proj = world_view_proj,
        .category = category | Scene::DrawVein | Scene::DrawEffect,
        .texture = FindTexture(item, *item_class),
        .bones = bones.first,
        .bone_count = bones.count,
        .pixel_constants = first_row,
        .pixel_rows = Scene::VeinRows,
    };
    const u32 first_draw = header.draws;
    std::memcpy(&out.draws[header.draws++], &draw, sizeof(draw));
    Extend(commands, header.commands);
    WriteCommand(out, range, first_draw);
    return true;
}

// The vein items of the render queue's keys first to end, the last commands of the queue's
// (Scene::Header::veins), then the effect lists' effect material items, a draw each, in the order
// the frame draws them, and their states. FUN_006707e0 leaves the blend as it was for a mode past
// 6; each list's pass sets mode 0 first.
void CaptureEffects(Output& out, u64 packet, u64 items, u64 keys, u32 first_blended,
                    u32 end_blended, u32 first_vein, u32 end_vein, const Inverse& inverse,
                    u64 block, u64 overflow) {
    Scene::Header& header = out.header;
    for (u32 i = first_blended; i < end_blended; i++) {
        const u64 key = Read<u64>(keys + i * 8ull);
        const u64 item = items + ((key >> 32) << 4);
        if (((key >> 24) & 0xff) == BlendCategory &&
            !CaptureBlended(out, item, BlendCategory, header.blended, inverse, block, overflow)) {
            header.lost_effects++;
        }
    }
    for (u32 i = first_blended; i < end_blended; i++) {
        const u64 key = Read<u64>(keys + i * 8ull);
        const u32 command = header.commands;
        if (((key >> 24) & 0xff) == GStoneBlendCategory &&
            (!CaptureGStone(out, items + ((key >> 32) << 4), GStoneBlendCategory, inverse, block,
                            overflow) ||
             !Extend(header.blended, command))) {
            header.lost_effects++;
        }
    }
    for (u32 i = first_blended; i < end_blended && Read<u32>(packet + EnemyCoresOn) != 0; i++) {
        const u64 key = Read<u64>(keys + i * 8ull);
        if (((key >> 24) & 0xff) == EnemyCoreBlendCategory &&
            !CaptureBlended(out, items + ((key >> 32) << 4), EnemyCoreBlendCategory, header.blended,
                            inverse, block, overflow)) {
            header.lost_effects++;
        }
    }
    for (u32 i = first_vein; i < end_vein; i++) {
        const u64 key = Read<u64>(keys + i * 8ull);
        const u64 item = items + ((key >> 32) << 4);
        if (((key >> 24) & 0xff) == VeinCategory && IsVein(item, VeinClass) &&
            !CaptureVein(out, item, VeinCategory, header.veins, inverse, block, overflow)) {
            header.lost_effects++;
        }
    }
    for (u32 i = first_vein; i < end_vein && Read<u32>(packet + EnemyVeinsOn) != 0; i++) {
        const u64 key = Read<u64>(keys + i * 8ull);
        const u64 item = items + ((key >> 32) << 4);
        if (((key >> 24) & 0xff) == EnemyVeinCategory && IsVein(item, EnemyVeinClass) &&
            !CaptureVein(out, item, EnemyVeinCategory, header.enemy_veins, inverse, block,
                         overflow)) {
            header.lost_effects++;
        }
    }
    header.queue_commands = header.commands;
    std::array<EffectEntry, std::ranges::max(EffectCapacities)> entries;
    // The normal map slot 2 holds through the lists, none before the first smoke draw's.
    u64 normal_map = 0;
    for (u32 l = 0; l < Scene::EffectLists; l++) {
        const u64 list = packet + EffectListOffsets[l];
        const u64 first = Read<u64>(list + 8);
        const u32 count =
            first != 0 ? std::min({Read<u32>(list), Read<u32>(list + 4), EffectCapacities[l]}) : 0;
        for (u32 i = 0; i < count; i++) {
            const u64 entry = first + i * u64{EffectEntryBytes};
            entries[i] = {Read<u32>(entry), Read<u8>(entry + 4), Read<u16>(entry + 6),
                          Read<u16>(entry + 8)};
        }
        const std::span<EffectEntry> sorted{entries.data(), count};
        SortEffects(sorted);
        u32 blend = 0;
        for (const EffectEntry& entry : sorted) {
            const u64 item = items + entry.item;
            const u64 vtable = Read<u64>(item) - g_module_base + ImageBase;
            const u32 command = header.commands;
            if (const auto mesh = std::ranges::find(ListClasses, vtable, &ListClass::vtable);
                mesh != ListClasses.end()) {
                blend = 0;
                if (!g_graphics.outlines && (mesh->state == Scene::ListContourState ||
                                             mesh->state == Scene::ListEnemyContourState)) {
                    continue;
                }
                const u32 category = Read<u16>(item + ItemVariant) >> 8;
                if (FindEnemyLayout(item) != nullptr
                        ? CaptureEnemy(out, item, category, header.effects[l], inverse, block,
                                       overflow)
                        : CaptureBlended(out, item, category, header.effects[l], inverse, block,
                                         overflow)) {
                    header.effect_states[command - header.queue_commands] = mesh->state;
                } else {
                    header.lost_effects++;
                }
                continue;
            }
            // A refraction item: an effect with the blend mode the list is in.
            if (vtable == RefractionListClass) {
                if (!g_graphics.distortion) {
                    continue;
                }
                if (CaptureDistortion(out, item, RefractionCategory, header.effects[l], inverse,
                                      block, overflow)) {
                    header.effect_states[command - header.queue_commands] =
                        static_cast<u8>(blend * Scene::EffectDepthModes +
                                        DistortionMode(Read<u8>(item + RefractionMode))) |
                        Scene::EffectReadsScene;
                } else {
                    header.lost_effects++;
                }
                continue;
            }
            const bool smoke = vtable == SmokeClass;
            const bool deform = vtable == DeformClass;
            const u32 mode = Read<u16>(item + (smoke    ? SmokeBlend
                                               : deform ? DeformBlend
                                                        : EffectBlend));
            blend = mode < Scene::EffectBlendModes ? mode : blend;
            if (!CaptureEffect(out, item, l, inverse, block, overflow, normal_map)) {
                header.lost_effects++;
                continue;
            }
            const u32 depth = smoke    ? Read<u16>(item + SmokePrograms) >> SmokeDepthShift
                              : deform ? (Read<u8>(item + DeformPrograms) >> DeformDepthShift) %
                                             Scene::EffectDepthModes
                                       : Read<u8>(item + EffectPrograms) >> EffectDepthShift;
            header.effect_states[command - header.queue_commands] =
                static_cast<u8>(blend * Scene::EffectDepthModes + depth);
        }
    }
}

// The scene captured at the 3D frame's start, published as the 2D pass ends: after it the game
// waits for the flip before.
Scene::Header g_pending_header;
u8* g_pending_slot = nullptr;

void PublishPending() {
    Particles::Begin(nullptr, nullptr);
    if (g_pending_slot != nullptr) {
        LowLatency::Publishes(++g_frame, g_pending_header.screen_only == 0);
        SceneRing::Publish(g_frame, g_pending_header);
        g_pending_slot = nullptr;
    }
}

// Writes the camera, a draw per item of a mesh class whose mesh is resident, and a marker per
// other item with World * ViewProj into a ring slot, with the frame's shadow casters.
void Capture(u64 packet, u64 renderer) {
    const auto start = std::chrono::steady_clock::now();
    if (!g_checked) {
        g_checked = true;
        g_mesh_items = CheckMeshItems();
        std::thread([] {
            Common::SetCurrentThreadName("GRRport:Casters");
            while (true) {
                g_caster_work.wait(CasterWork::Taken);
                g_caster_work.wait(CasterWork::Done);
                CaptureSolidCasters();
                for (u32 waits = 0; g_fills_open.load(); waits++) {
                    if (FillNext()) {
                        waits = 0;
                    } else if (waits < 1000) {
                        _mm_pause();
                    } else {
                        std::this_thread::yield();
                    }
                }
            }
        }).detach();
    }
    PublishPending();
    Scene::Layout layout;
    u8* const slot = SceneRing::Begin(layout, Read<u64>(packet + CaptureTarget) != 0);
    if (slot == nullptr) {
        return;
    }
    g_graphics = Settings::LiveGraphics();
    GameWork::SetDetail(g_graphics.near_environment_detail, g_graphics.character_detail);
    Scene::Header header{};
    header.layout = layout;
    header.view_proj = Read<Matrix>(packet + ViewProj);
    Inverse inverse{};
    (void)Invert(header.view_proj, inverse);
    // The view-projection without its z and the eye's place; z goes through as the fourth value.
    Matrix about_eye = header.view_proj;
    about_eye[2] = about_eye[6] = about_eye[10] = 0.0f;
    about_eye[12] = about_eye[13] = about_eye[15] = 0.0f;
    about_eye[14] = 1.0f;
    if (Inverse back{}; Invert(about_eye, back)) {
        std::ranges::transform(back, header.clip_to_world.begin(),
                               [](double value) { return static_cast<float>(value); });
    }
    const auto eye = Read<std::array<float, 3>>(packet + CameraPosition);
    header.eye = {eye[0], eye[1], eye[2], 1.0f};
    const u64 keys = Read<u64>(packet + Keys);
    const u64 items = Read<u64>(packet + Items);
    const u64 block = Read<u64>(packet + ConstantBlock);
    const u64 overflow = Read<u64>(packet + OverflowBlock);
    header.keys = std::min(Read<u32>(packet + QueueCount), GameWork::MaxKeys);
    Scene::FrameConstants frame = CaptureCascades(packet, header);
    CaptureLight(packet, block, overflow, frame, header);
    CaptureCharacterShadow(packet, block, overflow, header.shadow_size, frame);
    header.character_shadow = frame.character_shadow;
    header.cascade_texture = frame.cascade_texture;
    header.shadow_split = frame.shadow_split;
    header.shadow_offset = frame.shadow_offset;
    CaptureComposite(packet, renderer, header);
    CaptureSsao(packet, header);
    CaptureSky(packet, frame, header);
    Output out{
        .header = header,
        .room = layout.size,
        .markers = reinterpret_cast<Scene::Marker*>(slot),
        .draws = reinterpret_cast<Scene::Draw*>(slot + layout.draws),
        .commands = reinterpret_cast<Scene::DrawCommand*>(slot + layout.commands),
        .solid_commands = reinterpret_cast<Scene::DrawCommand*>(slot + layout.solid_commands),
        .receivers = reinterpret_cast<u32*>(slot + layout.receivers),
        .casters = reinterpret_cast<Scene::Draw*>(slot + layout.caster_draws),
        .cascade_commands = reinterpret_cast<Scene::DrawCommand*>(slot + layout.caster_commands),
        .bone_rows = slot + layout.bones,
        .pixel_rows = slot + layout.pixels,
        .first_draws = SceneRing::NewLists().first_draws,
        .splits = SceneRing::NewLists().splits,
        .staged = SceneRing::NewLists().staged,
        .shells = SceneRing::NewLists().shells,
        .large = SceneRing::NewLists().large,
        .states = SceneRing::NewLists().states,
        .movers = Motion::Wanted() ? &SceneRing::NewLists().movers : nullptr,
    };
    g_drawn = {};
    g_not_drawn = {};
    for (u32 c = 0; c < Categories; c++) {
        g_most_keys[c] = std::max(g_most_keys[c], Read<u32>(packet + CategoryCounts + c * 4));
    }
    CapturePointLights(out, packet, block, overflow, frame);
    header.first_distortion_draws =
        Read<u32>(packet + CategoryCounts + RefractionCategory * 4) != 0 ? 2 : 1;
    header.half_effects = g_graphics.half_resolution_particles;
    header.effect_screens = 0.0f;
    header.distorts = 0;
    header.reads_copy = 0;
    if (g_graphics.distortion) {
        for (const u32 category : SceneCopyCategories) {
            const u32 count = Read<u32>(packet + CategoryCounts + category * 4);
            header.distorts |= count;
            header.reads_copy |= category != DistortionCategories[0] ? count : 0;
        }
        for (const u64 particles : DistortionParticles) {
            header.reads_copy |= Read<u64>(packet + particles) != Read<u64>(packet + particles + 8);
        }
        header.distorts |= header.reads_copy;
    }
    header.scene_copy = header.distorts | Read<u32>(packet + CategoryCounts + GStoneCategory * 4);
    const bool clouds = Read<u32>(packet + CloudsOn) != 0;
    const float last_turned = std::exchange(g_turned, 0.0f);
    u32 sky_items = 0;
    u32 first_vein = 0;
    u32 end_vein = 0;
    u32 first_blended = 0;
    u32 end_blended = 0;
    const std::array blocks{block, overflow};
    g_solid_casters.others.clear();
    g_solid_casters.last_standings.clear();
    g_solid_casters = {
        .out = &out,
        .keys = keys,
        .items = items,
        .blocks = blocks,
        .cascades = header.cascades,
        .key_count = header.cascades != 0 ? header.keys : 0,
        .others = std::move(g_solid_casters.others),
        .orders = std::move(g_solid_casters.orders),
        .standings = std::move(g_solid_casters.last_standings),
        .last_standings = std::move(g_solid_casters.standings),
    };
    BeginFills(header.keys);
    g_caster_work = CasterWork::Ready;
    g_caster_work.notify_one();
    Ahead ahead;
    for (u32 i = 0; i < header.keys; i++) {
        const u32 category = Read<u8>(keys + i * 8ull + 3);
        if (const bool caster = IsCasterCategory(category); caster || category == PrepassCategory) {
            header.prepass += caster && header.cascades != 0 ? 0 : 1;
            continue;
        }
        FetchAhead(ahead, keys, items, i, header.keys, blocks);
        const u64 item = ItemOf(keys, items, i);
        if (const auto* const own = BackgroundOf(item)) {
            CaptureBackground(out, *own, items, category, Read<u8>(keys + i * 8ull + 2));
            continue;
        }
        if (category == CloudCategory && !clouds) {
            header.clouds_off++;
            continue;
        }
        if (Holds(UndrawnCategories, category) || IsTurnedOff(category)) {
            header.undrawn++;
            continue;
        }
        if (category == GlassesCategory) {
            if (!CaptureBlended(out, item, category, header.glasses, inverse, block, overflow)) {
                g_not_drawn[std::min<size_t>(category, Categories - 1)]++;
            }
            continue;
        }
        if (category == GStoneCategory) {
            if (!CaptureGStone(out, item, category, inverse, block, overflow)) {
                g_not_drawn[std::min<size_t>(category, Categories - 1)]++;
            }
            continue;
        }
        if (Holds(DistortionCategories, category)) {
            const auto part = std::ranges::find(DistortionCategories, category);
            if (!CaptureDistortion(
                    out, item, category,
                    header.distortions[part - DistortionCategories.begin()]
                                      [DistortionMode(Read<u16>(item + ItemVariant))],
                    inverse, block, overflow)) {
                g_not_drawn[std::min<size_t>(category, Categories - 1)]++;
            }
            continue;
        }
        // The enemies' bodies and contour shells, with their own rows.
        const bool enemy = Holds(EnemyCategories, category);
        if (enemy || category == EnemyContourCategory) {
            if (!CaptureEnemy(out, item, category, enemy ? header.enemies : header.enemy_contours,
                              inverse, block, overflow)) {
                g_not_drawn[std::min<size_t>(category, Categories - 1)]++;
            }
            continue;
        }
        // The blended background items, stones and enemy cores draw with the effects, before the
        // veins (CaptureEffects).
        if (category == BlendCategory || category == GStoneBlendCategory ||
            category == EnemyCoreBlendCategory) {
            first_blended = end_blended == 0 ? i : first_blended;
            end_blended = i + 1;
            continue;
        }
        // The veins draw with the effects (CaptureEffects), Kat's and the enemies' from one span.
        if ((category == VeinCategory && IsVein(item, VeinClass)) ||
            (category == EnemyVeinCategory && IsVein(item, EnemyVeinClass))) {
            first_vein = end_vein == 0 ? i : first_vein;
            end_vein = i + 1;
            continue;
        }
        const u64 constants = Read<u64>(item + ItemConstants);
        if (constants == 0 || (constants != block && constants != overflow)) {
            header.no_constants++;
            continue;
        }
        const u64 address = Read<u64>(constants) + Read<s32>(item + ItemConstants + 8);
        const u32 size = Read<u32>(item + ItemConstants + 12);
        if (category == OccluderCategory) {
            MeshRange range;
            if (header.draws == out.room.draws) {
                header.full |= Scene::FullDraws;
                header.overflow++;
            } else if (size >= sizeof(Matrix) && FindMeshRange(item, header, range)) {
                const u32 first_draw = header.draws;
                const Scene::Draw draw = AddDraw(out, Read<Matrix>(address), category, 0);
                AddCommand(out, range, first_draw, draw);
                continue;
            }
            g_not_drawn[category]++;
            continue;
        }
        const u16 instances = Read<u16>(item + ItemInstances);
        if (const RecordLayout* const layout = FindRecordLayout(item)) {
            header.records++;
            CaptureRecords(out, item, category, address, size, std::max<u16>(instances, 1), *layout,
                           inverse, block, overflow);
            continue;
        }
        if (instances > 1) {
            CaptureInstances(out, item, category, address, size, instances, block, overflow);
            continue;
        }
        if (size < sizeof(Matrix)) {
            header.other_layout++;
            continue;
        }
        const Matrix first = Read<Matrix>(address);
        const bool two = size >= 2 * sizeof(Matrix);
        const Matrix second = two ? Read<Matrix>(address + sizeof(Matrix)) : Matrix{};
        const MeshItemClass* const item_class = FindClass(item);
        const bool character = size >= CharacterWorldViewProj + sizeof(Matrix);
        const Matrix character_wvp =
            character ? Read<Matrix>(address + CharacterWorldViewProj) : Matrix{};
        Matrix world_view_proj;
        std::array<float, 3> position;
        if (two && item_class != nullptr && HoldsInstancePairs(*item_class)) {
            header.world_and_wvp++;
            world_view_proj = second;
            position = {};
        } else if (two && IsProduct(first, header.view_proj, second)) {
            header.world_and_wvp++;
            world_view_proj = second;
            position = {first[12], first[13], first[14]};
        } else if (IsWorldViewProj(first, inverse, position)) {
            header.wvp_only++;
            world_view_proj = first;
        } else if (character && IsWorldViewProj(character_wvp, inverse, position)) {
            header.character_layout++;
            world_view_proj = character_wvp;
        } else if (two && Holds(LambertCategories, category)) {
            header.wvp_only++;
            world_view_proj = second;
            if (!IsWorldViewProj(second, inverse, position)) {
                position = {};
            }
        } else if (category == SkyCategory || category == CloudCategory) {
            // The sky's and the clouds' programs read their World * ViewProj and nothing of the
            // frame's: while the camera moves, theirs is not the frame's view-projection's, and
            // no World comes back out of it.
            header.wvp_only++;
            world_view_proj = first;
            position = {};
        } else {
            header.other_layout++;
            continue;
        }
        if (category == SkyCategory && sky_items++ == 0) {
            // Of a fast turn's frames only the first is a cut: kept, they would all be drawn late.
            g_turned = Turned(g_sky_matrix, world_view_proj);
            header.cut = g_turned > std::max(0.1f, std::min(0.5f, 2.0f * last_turned)) ? 1 : 0;
            g_sky_matrix = world_view_proj;
        }
        if (item_class != nullptr) {
            header.mesh_items++;
            MeshRange range;
            if (header.draws == out.room.draws) {
                header.full |= Scene::FullDraws;
                header.overflow++;
            } else if (FindMeshRange(item, header, range)) {
                const u32 first_draw = header.draws;
                const u32 texture = FindItemTexture(item, category, *item_class);
                Extra extra = FindExtra(item, *item_class, block, overflow, address, size);
                CaptureVariant(item, category, extra);
                PixelConstants pixel = CapturePixelConstants(out, item, block, overflow);
                if ((extra.flags & Scene::DrawOpaque) != 0) {
                    CaptureCharacter(out, item, address, size, extra, pixel);
                }
                if (category == MblendCategory) {
                    CaptureMblendMaps(out, item, extra, pixel);
                }
                if (category == EnemyCoreCategory && size >= EnemyCoreSplit + 2 * sizeof(float) &&
                    Read<float>(address + EnemyCoreSplit + sizeof(float)) != 0.0f) {
                    extra.fixed_depth = Read<float>(address + EnemyCoreSplit);
                }
                if ((category == SkyCategory || category == CloudCategory) &&
                    size >= FixedDepthConstant + sizeof(float)) {
                    extra.flags |= Scene::DrawFixedDepth;
                    extra.fixed_depth = Read<float>(address + FixedDepthConstant);
                }
                const Scene::Draw draw = AddDraw(out, world_view_proj, category, texture,
                                                 CaptureBones(out, item, range), extra, pixel);
                AddMover(out, item, range, draw);
                if (category == ContourCategory && extra.contour_cut <= 0.0f) {
                    AddShell(out, item, range, world_view_proj, extra);
                }
                if (Holds(SplitCategories, category) && extra.fixed_depth != 0.0f &&
                    range.index_count <= Scene::MaxSplitTriangles * 3) {
                    out.splits.push_back(
                        {header.commands, range.index_count,
                         range.first_split != 0 ? range.first_mesh_index : range.first_index,
                         range.vertex_offset, range.first_split,
                         (draw.category & Scene::DrawOpaque) != 0 && draw.texture != 0 &&
                             draw.pixel_constants != Scene::NoConstants && draw.pixel_rows >= 9});
                }
                AddCommand(out, range, first_draw, draw);
                continue;
            }
        }
        g_not_drawn[std::min<size_t>(category, Categories - 1)]++;
        if (header.markers < Scene::MaxMarkers) {
            const Scene::Marker marker{position[0], position[1], position[2], category};
            std::memcpy(&out.markers[header.markers++], &marker, sizeof(marker));
        }
    }
    WriteSolidDepths(out);
    CaptureSolidCasters();
    g_caster_work.wait(CasterWork::Taken);
    const SolidCasters& solid = g_solid_casters;
    out.solid_casters = header.casters = solid.casters;
    header.caster_items = solid.caster_items;
    header.solid_casters = header.cascade_commands = solid.commands;
    header.cascade_triangles = solid.triangles;
    header.cascades_with_casters = solid.cascades_with_casters;
    header.far_caster_moved = solid.far_moved;
    for (size_t n = 0; n < solid.others.size(); n++) {
        if (n + 8 < solid.others.size()) {
            Fetch(ItemOf(keys, items, solid.others[n + 8]), 192);
        }
        if (n + 4 < solid.others.size()) {
            const u64 item = ItemOf(keys, items, solid.others[n + 4]);
            for (const u64 place : {ItemConstants, ItemPixelConstants}) {
                if (const u64 of = Read<u64>(item + place); of != 0 && Holds(blocks, of)) {
                    Fetch(Read<u64>(of) + Read<s32>(item + place + 8),
                          std::min(Read<u32>(item + place + 12), 832u));
                }
            }
        }
        const u32 i = solid.others[n];
        const u64 item = ItemOf(keys, items, i);
        const u64 constants = Read<u64>(item + ItemConstants);
        if (constants == 0 || !Holds(blocks, constants)) {
            header.no_constants++;
            continue;
        }
        CaptureCaster(out, item, Read<u8>(keys + i * 8ull + 3),
                      Read<u64>(constants) + Read<s32>(item + ItemConstants + 8),
                      Read<u32>(item + ItemConstants + 12), block, overflow);
    }
    CaptureEffects(out, packet, items, keys, first_blended, end_blended, first_vein, end_vein,
                   inverse, block, overflow);
    EndFills();
    if (const u64 pattern = Read<u64>(packet + DitherPattern); pattern != 0) {
        frame.dither[0] = Textures::Find(pattern, Textures::Use::Whole);
    }
    frame.cascades_with_casters = header.cascades_with_casters;
    std::memcpy(slot + layout.frame, &frame, sizeof(frame));
    g_pending_header = header;
    g_pending_slot = slot;
    Particles::Begin(slot, &g_pending_header);
    g_last = header;
    Peaks& p = g_peaks;
    p.draws = std::max(p.draws, header.draws);
    p.commands = std::max(p.commands, header.commands);
    p.casters = std::max(p.casters, header.casters);
    p.cascade_commands = std::max(p.cascade_commands, std::ranges::max(header.cascade_commands));
    p.bone_rows = std::max(p.bone_rows, header.bone_rows);
    p.pixel_rows = std::max(p.pixel_rows, header.pixel_rows);
    p.lost_draws = std::max(p.lost_draws, header.overflow);
    p.lost_casters = std::max(p.lost_casters, header.lost_casters);
    p.lost_bones = std::max(p.lost_bones, header.lost_bones);
    p.lost_pixel_constants = std::max(p.lost_pixel_constants, header.lost_pixel_constants);
    const auto taken = std::chrono::steady_clock::now() - start;
    g_capture += taken;
    g_pending_header.capture_ms = std::chrono::duration<float, std::milli>(taken).count();
}

// The shown categories with the most items in counts, as " category:count", most first.
std::string Largest(const std::array<u32, Categories>& counts, size_t shown = 5) {
    std::array<std::pair<u32, u32>, Categories> sorted{};
    for (u32 i = 0; i < Categories; i++) {
        sorted[i] = {counts[i], i};
    }
    std::ranges::sort(sorted, std::greater{});
    std::string largest;
    for (size_t i = 0; i < shown && sorted[i].first != 0; i++) {
        largest += fmt::format(" {:#04x}:{}", sorted[i].second, sorted[i].first);
    }
    return largest;
}

// Logs the render queue's size per category and the camera of one frame, and what the captures
// since the last report found.
void Report(u64 packet) {
    std::array<u32, Categories> counts{};
    u32 used = 0;
    for (u32 i = 0; i < Categories; i++) {
        counts[i] = Read<u32>(packet + CategoryCounts + i * 4);
        used += counts[i] != 0 ? 1 : 0;
    }
    const auto eye = Read<std::array<float, 3>>(packet + CameraPosition);
    LOG_INFO(Render_Vulkan,
             "GRRport: 3D frame: {} queue keys in {} categories, the largest{}; camera at "
             "({:.1f}, {:.1f}, {:.1f})",
             Read<u32>(packet + QueueCount), used, Largest(counts), eye[0], eye[1], eye[2]);
    if (g_render) {
        LOG_INFO(Render_Vulkan,
                 "GRRport: capture {:.3f} ms; last frame {} keys, {} in the Z prepass or casting "
                 "shadows; drawn once: {} World and World * ViewProj, {} World * ViewProj alone, "
                 "{} as characters, {} other constants, {} without constants, {} of a mesh class; "
                 "{} instanced items, {} without a known layout, {} instances not matching, {} "
                 "items of the glow and leaf classes; {} "
                 "draws in {} commands; {} meshes not resident, {} bad ranges, {} past the limit; "
                 "{} frames skipped for want of a slot",
                 std::chrono::duration<double, std::milli>(g_capture).count() / ReportPeriod,
                 g_last.keys, g_last.prepass, g_last.world_and_wvp, g_last.wvp_only,
                 g_last.character_layout, g_last.other_layout, g_last.no_constants,
                 g_last.mesh_items, g_last.instanced, g_last.unknown_instances,
                 g_last.bad_instances, g_last.records, g_last.draws, g_last.commands,
                 g_last.not_resident, g_last.bad_range, g_last.overflow, SceneRing::Skipped());
        LOG_INFO(Render_Vulkan, "GRRport: drawn by category{}; crosses by category{}",
                 Largest(g_drawn, Categories), Largest(g_not_drawn, Categories));
        LOG_INFO(Render_Vulkan,
                 "GRRport: categories, the most keys a frame held of each since the last report:{}",
                 Largest(g_most_keys, Categories));
        LOG_INFO(
            Render_Vulkan,
            "GRRport: shadows: {} cascades; {} caster items in {} draws, commands per cascade "
            "{} {} {} {} with {} {} {} {} triangles; {} of them skinned, {} without a mesh, mask "
            "or World; the scene's commands with {} triangles",
            g_last.cascades, g_last.caster_items, g_last.casters, g_last.cascade_commands[0],
            g_last.cascade_commands[1], g_last.cascade_commands[2], g_last.cascade_commands[3],
            g_last.cascade_triangles[0], g_last.cascade_triangles[1], g_last.cascade_triangles[2],
            g_last.cascade_triangles[3], g_last.skinned_casters, g_last.lost_casters,
            g_last.queue_triangles);
        LOG_INFO(Render_Vulkan,
                 "GRRport: skinning: {} skinned draws, {} bone rows, {} items whose bones found no "
                 "room",
                 g_last.skinned_draws, g_last.bone_rows, g_last.lost_bones);
        const Peaks& p = g_peaks;
        LOG_INFO(Render_Vulkan,
                 "GRRport: rooms, the most a frame used since the last report of each room: draws "
                 "{} of {}, commands {} of {}, caster draws {} of {}, commands in a cascade {} of "
                 "{}, bone rows {} of {}, material rows {} of {}; the most a frame dropped: {} "
                 "draws, {} casters, {} skins, {} materials",
                 p.draws, g_last.layout.size.draws, p.commands, g_last.layout.size.draws, p.casters,
                 g_last.layout.size.casters, p.cascade_commands, g_last.layout.size.casters,
                 p.bone_rows, g_last.layout.size.bone_rows, p.pixel_rows,
                 g_last.layout.size.pixel_rows, p.lost_draws, p.lost_casters, p.lost_bones,
                 p.lost_pixel_constants);
        LOG_INFO(Render_Vulkan,
                 "GRRport: look: composite variant {:#x}, {} bloom blurs, anti-aliasing {}; "
                 "exposure {} x {}; "
                 "light constants {}; {} sky commands to the sky's target, "
                 "{} cloud commands blended, {} scattered; {} cloud items "
                 "left out with the clouds off, {} items of a category no pass draws; effects "
                 "drawn after the clouds {}, the transparents {}, the distortion {} and the "
                 "composite {}, {} left out",
                 g_last.composite, g_last.bloom_blurs, g_last.post_aa != 0 ? "on" : "off",
                 g_last.exposure[0], g_last.exposure[1], g_last.no_light != 0 ? "missing" : "read",
                 g_last.sky.count, g_last.clouds.count, g_last.scattered_commands,
                 g_last.clouds_off, g_last.undrawn, g_last.effects[0].count,
                 g_last.effects[1].count, g_last.effects[2].count,
                 g_last.effects[Scene::LateEffects].count, g_last.lost_effects);
        const auto& s = g_sky;
        LOG_INFO(Render_Vulkan,
                 "GRRport: sky pass {}, fog {}; near {}, 1 - near/far {}; fog from {} (1/length "
                 "{}), sky through it from {} (1/length {}), ink fades from {} (1/length {}); fog "
                 "colour ({}, {}, {}); sky brightness {}, characters' tone {}, fog curve {} {}",
                 (g_last.sky_pass & Scene::SkyPass) != 0 ? "on" : "off",
                 (g_last.sky_pass & Scene::SkyFog) != 0 ? "on" : "off", s[0][3], s[1][3], s[0][0],
                 s[1][0], s[0][1], s[1][1], s[0][2], s[1][2], s[2][0], s[2][1], s[2][2], s[3][0],
                 s[3][1], s[3][2], s[3][3]);
    }
    g_capture = {};
    g_peaks = {};
    g_most_keys = {};
}

// On a cut of 50 m or more the game asks the auto exposure twice, for the cut's first two frames
// (FUN_0066a710, by FUN_006732a0), to take the next measure as it is; it nears the later ones for
// seconds. A frame has the last one measured and reads the result at once (FUN_006734a0): at the
// soonest that of the second frame before it, so the last taken as it is is the cut's first. Here
// they come later: once that one is there, it is taken with the exposure its frame was drawn with.
// The game asks from another thread, at times a frame early: the camera tells which frame it is.
void TakeMeasure(u64 packet, u64 renderer) {
    static std::array<float, 3> place{};
    // A request found before its frame; the 3D frames since a cut and the number of the cut's first
    // frame until its measure is there.
    static bool asked = false;
    static u32 since = 0;
    static u64 cut = 0;
    const auto last_place =
        std::exchange(place, Read<std::array<float, 3>>(packet + CameraPosition));
    const float moved =
        std::hypot(place[0] - last_place[0], place[1] - last_place[1], place[2] - last_place[2]);
    std::atomic_ref direct{*reinterpret_cast<u32*>(renderer + AutoExposure + ExposureDirect)};
    const bool asks = direct.exchange(0) != 0;
    since++;
    if (asked || (asks && moved >= 50.0f)) {
        // This frame finds a measure from before the cut in any case.
        direct.store(1);
        g_pending_header.cut = 1;
        asked = false;
        since = 0;
        cut = g_frame + 1;
        return;
    }
    asked = asks && since > 2;
    const Exposure::Measure last = Exposure::At(~0ULL);
    if (cut == 0 || last.frame < cut) {
        return;
    }
    // The renderer can lose a frame, though it keeps this one: then a later one's.
    Exposure::Measure first = Exposure::At(cut);
    if (first.frame < cut) {
        first = last;
    }
    *reinterpret_cast<float*>(renderer + RendererExposure) = first.max + 0.2f;
    *reinterpret_cast<float*>(renderer + RendererWhite) =
        first.mean * Read<float>(packet + PacketExposureKey);
    cut = 0;
}

void PS4_SYSV_ABI OnDrawFrame(u32, const Hooks::Registers* registers, u64) {
    const u64 packet = registers->rdx;
    if (packet == 0) {
        return;
    }
    if (g_render) {
        g_drew_3d = true;
        Capture(packet, registers->rsi);
    }
    if (++g_frames == ReportPeriod) {
        g_frames = 0;
        Report(packet);
    }
    TakeMeasure(packet, registers->rsi);
}

// The 3D frame's end: the exposure and the white, which the frame's first pass (FUN_006732b0) moved
// on after the capture, and the composite's constants that take them.
void PS4_SYSV_ABI OnDrawFrameEnd(u32, const Hooks::Arguments* arguments, u64) {
    if (g_pending_slot == nullptr) {
        return;
    }
    const u64 packet = arguments->rdx;
    const auto exposure = Read<std::array<float, 2>>(arguments->rsi + RendererExposure);
    g_pending_header.exposure = exposure;
    const auto ink = Read<std::array<float, 3>>(packet + InkColour);
    auto& c = g_pending_header.composite_constants;
    c[0] = {exposure[0], exposure[1], Read<float>(packet + InkStrength), 0.0f};
    c[1] = {exposure[1] * ink[0], exposure[1] * ink[1], exposure[1] * ink[2],
            Read<float>(packet + InkAlpha)};
    const float white = Read<float>(arguments->rsi + RendererWhite);
    c[3][3] = Reciprocal(white * white);
}

} // namespace

// The 2D pass starts: its draws go into the frame's slot, or into one of their own when the
// frame has no 3D scene.
void PS4_SYSV_ABI OnScreenPassBegin(u32, const Hooks::Registers*, u64) {
    // A 3D frame left out for want of a slot leaves the frame out, rather than show its 2D alone.
    if (g_pending_slot == nullptr && g_drew_3d) {
        return;
    }
    if (g_pending_slot == nullptr) {
        Scene::Layout layout;
        u8* const slot = SceneRing::Begin(layout, false);
        if (slot == nullptr) {
            return;
        }
        g_pending_header = {};
        g_pending_header.layout = layout;
        g_pending_header.screen_only = 1;
        g_pending_slot = slot;
    }
    Screen::Begin(g_pending_slot, g_pending_header);
}

void PS4_SYSV_ABI OnScreenPass(u32, const Hooks::Arguments*, u64) {
    Screen::End();
    PublishPending();
}

void PS4_SYSV_ABI OnRenderFrameEnd(u32, const Hooks::Arguments*, u64) {
    g_drew_3d = false;
    PublishPending();
}

bool Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    g_module_base = module_base;
    GameWork::Install(module_base, c, capacity);
    const auto hooked = [](Hooks::Result result) {
        return result == Hooks::Result::Hooked || result == Hooks::Result::Chained;
    };
    if (!hooked(Hooks::ObserveEntry(module_base, DrawFrame, c, capacity, &OnDrawFrame, 0)) ||
        !hooked(Hooks::ObserveReturn(module_base, DrawFrame, c, capacity, &OnDrawFrameEnd, 0)) ||
        !hooked(Hooks::ObserveEntry(module_base, ScreenPass, c, capacity, &OnScreenPassBegin, 0)) ||
        !hooked(Hooks::ObserveReturn(module_base, ScreenPass, c, capacity, &OnScreenPass, 0)) ||
        !hooked(
            Hooks::ObserveReturn(module_base, RenderFrame, c, capacity, &OnRenderFrameEnd, 0))) {
        LOG_ERROR(Render_Vulkan, "GRRport: the render thread's frame is not the expected code");
        return false;
    }
    if (!Meshes::Install(module_base, c, capacity) ||
        !Textures::Install(module_base, c, capacity) ||
        !Screen::Install(module_base, c, capacity) ||
        !Particles::Install(module_base, c, capacity)) {
        return false;
    }
    g_render = true;
    Renderer::Start();
    return true;
}

} // namespace GrrPort::Grr::FrameCapture
