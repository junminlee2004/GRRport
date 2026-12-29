// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <utility>
#include "common/types.h"

// One frame's scene, as the capture writes it for the renderer: the markers, the draws and their
// indirect commands, the frame's constants, and the shadow casters' draws and each cascade's
// commands, which the GPU reads in the ring slot.
namespace GrrPort::Grr::Scene {

/// The world position of one item the renderer does not draw, read as a vertex attribute.
struct Marker {
    float x;
    float y;
    float z;
    u32 category;
};
static_assert(sizeof(Marker) == 16);

/// One mesh draw: the item's World * ViewProj in the game's order (a row vector times it gives
/// clip space with depth from -w to w), its queue category and flags, the descriptor of its
/// texture, for a skinned mesh the first row of its bones in the frame's bone rows and their count
/// (NoBones for others), for a contour shell the plane and the two widths of its push and the alpha
/// of its texture under which it is cut and in fixed_depth the curve of its geometry program's
/// split (0 for none; a character's and an enemy's core their own), for a character (DrawOpaque) in
/// the plane and widths its shadow box (the direction, then the corner) and in the cut a PT
/// character's, the depth k of a sky or cloud draw
/// (DrawFixedDepth), the first row of its item's pixel constants in the frame's pixel rows and
/// their count (NoConstants without), and a contour shell's colour in four half floats (a
/// vegetation caster's cut in the first, DrawLeaf). The vertex programs read it from its buffer
/// (draw.glsl).
struct Draw {
    std::array<float, 16> world_view_proj;
    u32 category;
    u32 texture;
    u32 bones;
    u32 bone_count;
    std::array<float, 4> contour_plane;
    float contour_width;
    float contour_range;
    float contour_cut;
    float fixed_depth;
    u32 pixel_constants;
    u32 pixel_rows;
    std::array<u32, 2> contour_colour;
};
inline constexpr u32 NoBones = ~0u;
/// A draw of one instance that writes depth and may move by itself, kept in the CPU's memory for
/// the motion the temporal upscalers read (Motion): its matrix, a contour shell's plane and widths,
/// its bones as Draw's (a count of 0 without), its command's range, and a point of the mesh's space
/// that tells it from other draws of its mesh, its first bone's.
struct Mover {
    std::array<float, 16> world_view_proj;
    std::array<float, 4> contour_plane{};
    std::array<float, 2> contour_width{};
    u32 bones = NoBones;
    u32 bone_count = 0;
    u32 index_count;
    u32 first_index;
    s32 vertex_offset;
    std::array<float, 3> anchor{};
};
/// cull.comp's Few: a command of more draws takes a group of its own.
inline constexpr u32 FewDraws = 4;
/// The bit of a receiver's number (Header::receivers) from which it counts its command's draws.
inline constexpr u32 ReceiverShift = 20;
/// The most instances of a caster that share a command: casters.comp takes a lane for each.
inline constexpr u32 CasterRun = 8;
/// A command of the queue that draws a character (G_CH_Main_2) or an enemy's core (G_EN_Core) whose
/// geometry program splits each triangle in four (split.vert), and its mesh's range. With
/// first_split, the first of its indices into split.vert's vertices, those are of the whole mesh's
/// triangles, from first_index on.
struct Split {
    u32 command;
    u32 index_count;
    u32 first_index;
    s32 vertex_offset;
    u32 first_split;
    // An opaque character with a texture and the nine rows of its material mesh.frag's TOON reads.
    bool toon;
};
/// A command that draws a contour shell of one colour, the fog in it (fogged.glsl).
struct Shell {
    u32 command;
    std::array<float, 3> colour;
};
/// split.vert's vertices of a triangle, its corners and then its edges' middles, as the four that
/// the game's geometry programs make of it, in the order of their strips.
inline constexpr std::array<u32, 12> SplitPattern{0, 3, 5, 3, 4, 5, 5, 4, 2, 3, 1, 4};
inline constexpr u32 SplitVertices = 6;
/// shortcut: a draw of more triangles goes unsplit; raise it if a character ever has as many.
inline constexpr u32 MaxSplitTriangles = 32768;
inline constexpr u32 NoConstants = ~0u;
static_assert(sizeof(Draw) == 128);
inline constexpr u32 DrawContour = 1u << 31;
inline constexpr u32 DrawOpaque = 1u << 30;
inline constexpr u32 DrawFixedDepth = 1u << 29;
inline constexpr u32 DrawEffect = 1u << 28;
inline constexpr u32 DrawTransform = 1u << 27;
inline constexpr u32 DrawLeaf = 1u << 26;
inline constexpr u32 DrawLights = 1u << 25;
inline constexpr u32 DrawWind = 1u << 24;
inline constexpr u32 DrawReflection = 1u << 23;
inline constexpr u32 DrawReflectionAdd = 1u << 22;
inline constexpr u32 DrawSmoke = 1u << 21;
inline constexpr u32 DrawVein = 1u << 20;
/// A draw whose pixel program is its material's Blend one: an enemy's (G_EN_Main_Blend_fso), or
/// a character's (G_CH_Main_2_Blend_fso), whose last pixel row holds its item's alpha.
inline constexpr u32 DrawBlend = 1u << 19;
/// A distortion item's draw (G_EF_Distortion), an effect's with these rows: its pixel constants
/// (the push's strength), then of its vertex constants the distortion map's coordinates'
/// transform (rows 4 and 5: u's and v's factors of u, of v, and their offsets in w) and the
/// colour (row 6).
inline constexpr u32 DrawDistortion = 1u << 18;
/// A draw whose back faces the opaque pass culls (the game's cull value 2): its pixel program
/// leaves them out.
inline constexpr u32 DrawCull = 1u << 16;
/// A refraction item's draw (G_EF_Refraction), an effect's with these rows: the push's strength
/// (its vertex constants' word 0x24), the normal's turn into the view (rows 4, 5 and 6: x and y)
/// and the colour (row 8).
inline constexpr u32 DrawRefraction = 1u << 17;
/// An enemy's rows (G_EN_Main): its pixel constants (the ramp's scale, the alpha); its
/// displacement map's coordinates' transform (vertex rows 4, 5 and 7); the eye in the mesh's
/// space with the displacement's scale (row 8); then the normal's lean, the split's curve and
/// switch (vertex constants words 37, 40 and 41) and the displacement map's descriptor. Its
/// contour shell's (G_EN_Contour, DrawContour): its colour; the map's transform (rows 8, 9 and
/// 11); the plane it is pushed back to (row 12); then the displacement's scale, the split's curve
/// and switch (words 0x35, 0x38 and 0x39) and the map's descriptor.
inline constexpr u32 EnemyRows = 6;
/// An enemy core's draw (G_EN_Core, category 0x35) keeps its ramp's descriptor in contour_colour's
/// first word.
/// A gravity stone's draw (G_BG_GStone, category 0x30): its pixel constants, then the rows its
/// vertex program turns the world normal into the view with (vertex constants rows 3, 4 and 5);
/// contour_colour's second word holds its normal map's descriptor.
inline constexpr u32 GStoneViewRows = 3;
/// A G_BG_Main draw (categories 0x13, 0x14, 0x15 and 0x34) keeps its item's variant byte above
/// the category: 2 the Normal programs (contour_colour's second word holds the normal map's
/// descriptor), 4 Specular (its first the specular map's), 8 by the category (0x13 FixedShadow,
/// the others PL), 16 Dither. A G_BG_Vblend draw (category 0x16) too: 2 Specular, 4 SubSpecular, 8
/// PL, 16 Dither; contour_colour holds its second texture's descriptor and its specular map's,
/// contour_cut's bits its second specular map's. A G_BG_Mblend draw (category 0x1a): 4 Specular
/// (its two specular maps' descriptors in a row after its pixel constants), 8 PL; contour_colour
/// holds its second texture's descriptor and its mask's. A character's draw (DrawOpaque): 2 the
/// Normal programs (contour_colour's second word holds the normal map's descriptor), 8 Gradation,
/// OwnStencil when it draws with its own stencil reference.
/// A leaf's (DrawLeaf): 16 Dither, LeafSlide when its vertex program is a ShadowCast one. A glow's
/// or a stand-in's: 16 Dither.
inline constexpr u32 DrawVariantShift = 8;
/// A ShadowCast leaf (G_BG_Leaf_ShadowCast_*_vso) slides its shadow lookup point as a character
/// does, along its record's third row to the first face of the box at its fourth, so the plant does
/// not shadow itself: those LeafSlideRows rows are pixel rows from contour_colour's first word.
inline constexpr u32 LeafSlide = 32;
inline constexpr u32 LeafSlideRows = 2;
/// A character drawn with a stencil reference of its own, not the pass's 0x80: Kat's 0x81, which
/// her veins test. Its pixels mark the scene's mask with 1, other characters' with 0.75.
inline constexpr u32 OwnStencil = 32;

/// A character's reflection rows, after its pixel constants: its second texture's coordinates as
/// its vertex program makes them from the mesh's (vertex constants words 28, 29, 32 and 33, then
/// 40, 41, 45 and 46), and that texture's descriptor.
inline constexpr u32 ReflectionRows = 3;

/// A glow draw's rows after its pixel constants: its texture coordinates' transform
/// (G_BG_Glow_vso), u's row, v's row and the offset.
inline constexpr u32 GlowRows = 3;

/// The effect lists the renderer draws, in the frame's order (FUN_00428de0): after the clouds
/// (frame packet +0x4a30, FUN_006769c0), after the transparents (+0x4a00, FUN_00676120), after
/// the distortion (+0x4a10, FUN_00676780) and after the composite and the anti-aliasing (+0x4a20,
/// FUN_006768a0: over the screen, as the fly-in's JAPAN Studio logo). FUN_0066a710 makes room for
/// 512, 512, 64 and 8 items in them.
inline constexpr u32 EffectLists = 4;
inline constexpr u32 LateEffects = 3;
inline constexpr u32 MaxEffects = 512 + 512 + 64 + 8;
/// An effect's pixel rows: its pixel constants (the alpha reference, the fresnel's two borders,
/// the colour scale), then of its vertex constants the texture coordinates' transform (rows 4, 5
/// and 7), the colour (row 8) and the eye in the mesh's space (row 9, y to w).
inline constexpr u32 EffectRows = 6;
/// A smoke effect's pixel rows: its pixel constants (the normal map's strength, the alpha
/// reference, the fresnel's two borders; the line's two bands, each a centre and a half width; the
/// line's colour and the colour scale), then of its vertex constants the texture coordinates'
/// transform (rows 4, 5 and 7), the colour (row 13), the eye in the mesh's space (row 12, y to w;
/// x holds the normal map's descriptor) and the normal map's coordinates' transform (rows 8, 9 and
/// 11).
inline constexpr u32 SmokeRows = 11;
/// A deform effect's draw (G_EF_Deform: the nevi's deaths and vanishings, category 0x37), an
/// effect's (its programs Tex, Fresnel and AS) whose vertex program first pushes each vertex along
/// its normal by its deform map's red at the second coordinates (2 r - 1) times the scale and the
/// vertex colour's red, and whose colour takes only the vertex colour's alpha. Its pixel rows:
/// EffectRows (the colour vertex row 12, the eye row 13), then the deform map's coordinates'
/// transform (rows 8, 9 and 11) and row 14: x the scale, y the map's descriptor.
inline constexpr u32 DrawDeform = 1u << DrawVariantShift;
inline constexpr u32 DeformRows = 10;
/// A vein item's pixel rows: its pixel constants (the colour's scale), then of its vertex constants
/// the second texture coordinates' transform (rows 4 and 5: u's and v's factors of u, of v, and
/// their offsets in w).
inline constexpr u32 VeinRows = 3;
/// An effect's state: its blend mode (FUN_006707e0, 0 to 6) times 8 plus its depth mode
/// (FUN_01252a50, 0 to 7).
inline constexpr u32 EffectBlendModes = 7;
inline constexpr u32 EffectDepthModes = 8;
/// Kat's veins' state (G_CH_Vein, drawn by FUN_012d6c00): blend mode 3, the depth untested, back
/// faces culled.
inline constexpr u32 VeinEffectState = 3 * EffectDepthModes + 1;
/// The enemies' veins' state when Kat's drew none before them (FUN_012d6d90 sets no culling): as
/// hers, no faces culled.
inline constexpr u32 EnemyVeinEffectState = 3 * EffectDepthModes;
/// The states past the effects', of the mesh items the lists hold: a blended character
/// (FUN_01252220), its contour shell (FUN_0124e720) and a blended enemy (FUN_012572c0). Each draws
/// with blend mode 0, the depth tested and written; the shell's front faces culled, the others'
/// back faces.
inline constexpr u32 ListCharacterState = EffectBlendModes * EffectDepthModes;
inline constexpr u32 ListContourState = ListCharacterState + 1;
inline constexpr u32 ListEnemyState = ListCharacterState + 2;
/// A blended enemy's contour shell (FUN_01256e10): as the character's.
inline constexpr u32 ListEnemyContourState = ListCharacterState + 3;
inline constexpr u32 ListStates = 4;
/// Set in the state of an effect that reads the scene's copy by its place on the screen.
inline constexpr u8 EffectReadsScene = 0x80;

/// VkDrawIndexedIndirectCommand.
struct DrawCommand {
    u32 index_count;
    u32 instance_count;
    u32 first_index;
    s32 vertex_offset;
    u32 first_instance;
};
static_assert(sizeof(DrawCommand) == 20);

/// The shadow pass (FUN_00674b30) draws one cascade, or four.
inline constexpr u32 MaxCascades = 4;
inline constexpr u32 NoCascade = ~0u;
/// The shadow map: one layer of this size per cascade, as the game's (renderer +0xf578).
inline constexpr u32 ShadowSize = 2048;
/// The sides of the shadow maps that hold one of size texels a side: one smaller than the game's
/// has a rim the casters never reach, so that a lookup just past it finds light.
constexpr u32 ShadowSides(u32 size) {
    return size < ShadowSize ? size + 8 : size;
}

/// Header::ssao where it runs at half the scene's size.
inline constexpr u32 HalfSsao = 2;

/// The rows of the frame's light (the game's frame pixel constants, frame packet +0x2cd0): the
/// camera's forward axis; the near and far ends of the shadows' fade and its scale and offset; the
/// fill light's colour; the ambient colour; the sun's colour; the direction the sun's light
/// travels; three rows the background material does not read.
inline constexpr u32 LightRows = 9;
/// The composite's variants (FUN_00672380): the ink contour, the bloom, the tone curve, the
/// exposure curve and the colour correction.
inline constexpr u32 CompositeContour = 1;
inline constexpr u32 CompositeBloom = 2;
inline constexpr u32 CompositeTone = 4;
inline constexpr u32 CompositeExposure = 8;
inline constexpr u32 CompositeCorrection = 0x10;
/// The composite's constants (FUN_00672380), in the game's order: the exposure's two factors and
/// the contour's strength; the contour's colour and alpha; the bloom's colour and its scale on the
/// characters; the tone curve's offset and scale, the characters' tone factor and the exposure
/// curve's reciprocal squared white; the colour correction's three columns.
inline constexpr u32 CompositeRows = 7;
/// The sky pass's runs (FUN_00428de0 runs it when the frame packet's +0x4bf4 is set), and its fog
/// (FUN_006759f0, +0x39c).
inline constexpr u32 SkyPass = 1;
inline constexpr u32 SkyFog = 2;
/// The sky pass's constants (FUN_006759f0), in the game's order: where the fog starts, where the
/// sky starts to show through it and where the ink contours start to fade, and the camera's near
/// plane; the reciprocals of the three lengths over which they take effect, and 1 - near / far;
/// the fog's colour; the sky's brightness, the characters' tone factor, and the fog curve's offset
/// and scale.
inline constexpr u32 SkyRows = 4;

/// What the shaders read of a frame: the eye, the cascade count, a bit per cascade with casters,
/// whose layer the frame draws (a cascade without casters lights what it holds), the frame's
/// light, the sky pass's constants, and the frame's point lights: the first of their pixel rows
/// (NoConstants without) and how many lights of two rows each (position and range, colour) they
/// hold.
struct FrameConstants {
    std::array<float, 4> eye;
    u32 cascades;
    u32 cascades_with_casters;
    /// The shadow's mode (frame packet +0x430): 2 for four cascades.
    u32 shadow_mode;
    /// Whether the draws take the fog (fogged.glsl), from the render thread.
    u32 fog;
    std::array<std::array<float, 4>, LightRows> light;
    std::array<std::array<float, 4>, SkyRows> sky_constants;
    std::array<u32, 4> point_lights;
    /// The characters' shadow (G_CH_Main_2's programs): the matrix from the world to the
    /// shadow's coordinates, whose w is the camera's depth; the cascades' split by that depth;
    /// each cascade's texture coordinates' scale and offset.
    std::array<float, 16> character_shadow;
    /// What the programs add to a world position before the shadow matrix, times the clip w:
    /// towards the sun, 1/1000 of the distance.
    std::array<float, 4> shadow_offset;
    std::array<float, 4> shadow_split;
    std::array<std::array<float, 4>, MaxCascades> cascade_texture;
    /// What the layer the frame before drew (Thread::KeepCascade) takes besides, as the light's
    /// axes turn with the camera: y's part in the texture's x, x's in its y, the depth's scale and
    /// offset; its cascade, NoCascade without one.
    std::array<float, 4> kept_turn;
    u32 kept_cascade;
    /// The texel of every layer: the game's four are of one size (its table at 0x13c0420). 0 looks
    /// a point up without a blur.
    float cascade_texel;
    /// A pixel of the scene's targets as a part of them, which the render thread adds.
    std::array<float, 2> pixel;
    /// From the render thread too: the colour where nothing is drawn.
    std::array<float, 3> clear_colour;
    /// The descriptor of the pattern the Dither programs cut by (frame packet +0x2ce8, slot 6).
    alignas(16) std::array<u32, 4> dither;
    /// From the render thread, for Casters: for each cascade three rows that take a clip position's
    /// x, y and w to where the scene looks the cascade's layer up, in cells (receivers.glsl), and
    /// to the depth it compares there.
    std::array<std::array<std::array<float, 4>, 3>, MaxCascades> to_cascades;
    /// For distance.glsl, in a view wider than the game's own: the tangents of half its width and
    /// height, times the root of the part of it that is the player's camera's; else 0.
    alignas(16) std::array<float, 2> view_slopes;
};
static_assert(sizeof(FrameConstants) % 16 == 0);

/// The most markers of items that no pass draws; the capture leaves out what is past them.
inline constexpr u32 MaxMarkers = 0x8000;
static_assert(sizeof(FrameConstants) <= 1024);

/// The 2D pass (FUN_00467a20, after the 3D frame): the game's draws through its device wrapper
/// (FUN_00413d30, FUN_004142c0) with the programs the renderer ports, the Screen and ComicDemo
/// programs. A draw's vertex program (ScreenVertex*) and its primitives (a triangle strip or list,
/// indexed or not, with 32-bit indices or 16-bit ones two to a word), where its first vertex, its
/// indices and its vertex program's constants lie in the slot's 2D data, in words, the words of a
/// vertex and where in it the position, the texture coordinates and the colour lie, and for
/// ScreenVertex3DMap1ColorSkin the word of its skin (ScreenSkinWords a vertex: 4 bone indices as
/// bytes, 4 weights) and its bones (ScreenBoneWords a bone: the 4 rows of its matrix), with the
/// count of bones from bit ScreenBoneCountShift.
struct ScreenDraw {
    u32 programs;
    u32 vertices;
    u32 stride;
    u32 attributes;
    u32 indices;
    u32 vertex_constants;
    u32 skin;
    u32 bones;
};
static_assert(sizeof(ScreenDraw) == 32);
inline constexpr u32 ScreenSkinWords = 5;
inline constexpr u32 ScreenBoneCountShift = 24;
inline constexpr u32 ScreenVertexScreen = 0;
inline constexpr u32 ScreenVertex2DColor = 1;
inline constexpr u32 ScreenVertex3DMap1Color = 2;
inline constexpr u32 ScreenVertex3DMap1ColorSkin = 4;
inline constexpr u32 ScreenPixelColour = 0;
inline constexpr u32 ScreenPixelTexture = 1;
inline constexpr u32 ScreenPixelTextureGamma = 2;
inline constexpr u32 ScreenPixelComicColour = 3;
inline constexpr u32 ScreenPixelMap1 = 4;
inline constexpr u32 ScreenPixelRamp = 5;
inline constexpr u32 ScreenPixelText = 6;
inline constexpr u32 ScreenPixelMask = 7;
inline constexpr u32 ScreenPixelColmat = 0x10;
inline constexpr u32 ScreenPixelMasked = 0x20;
inline constexpr u32 ScreenPixelScissor = 0x40;
inline constexpr u32 ScreenStrip = 1u << 16;
inline constexpr u32 ScreenIndexed = 1u << 17;
inline constexpr u32 ScreenIndex32 = 1u << 18;
inline constexpr u32 ScreenSamplerClamp = 1;
inline constexpr u32 ScreenSamplerPoint = 2;
inline constexpr u32 ScreenTextureHeld = ~0u;
/// The first of a 2D draw's pixel constants, all a program reads but the colour matrix's.
inline constexpr u32 ScreenConstants = 20;
/// What the render thread reads of a 2D draw on the CPU: the vertices the draw runs (a strip's
/// triangles as a list), its target (ScreenTarget*), its blend (ScreenBlend*), whether the 16:9
/// middle of the screen may cut it off, and the descriptor of its texture when the upload was still
/// queued, else 0. Then its pixel program (ScreenPixel*, with the ScreenPixelColmat,
/// ScreenPixelMasked and ScreenPixelScissor variants) and what that reads: the descriptor of the
/// texture it samples (ScreenTextureHeld: the frame the game captured; a movie's chroma plane), how
/// that texture's sampler reads (ScreenSampler*), the descriptor of a movie's luma plane, 0 for
/// other textures, the part of its planes' width a movie fills, two 16-bit fractions, and its
/// constants, which a ScreenPixelColmat program finds in the 2D data too, from the word colmat on.
struct ScreenCall {
    u32 count;
    u8 target;
    u8 blend;
    u8 inside;
    /// Only the rows of the menu's page between its header and its caption show it.
    bool scrolled;
    /// It lies over the whole of its target and nothing drawn before shows through.
    bool covers;
    u32 queued;
    u32 program;
    u32 texture;
    u32 sampler;
    u32 luma;
    u32 crop;
    u32 colmat;
    std::array<float, ScreenConstants> constants;
};
/// The back buffer and the comic's mask (an 8-bit target, ComicDemoMask_fso).
inline constexpr u32 ScreenTargetBack = 0;
inline constexpr u32 ScreenTargetMask = 1;
/// The blends the 2D draws use, as screen.cpp's BlendControls orders them; 0 is none.
inline constexpr u32 ScreenBlendNone = 0;
inline constexpr u32 ScreenBlends = 15;
/// The lines of the game's screen at its own render resolution, and of the targets it blurs the
/// bloom and the depth of field in: ours keep them whatever the scene's size, so the blurs spread
/// as far across the screen as the game's.
inline constexpr u32 ScreenHeight = 1080;
inline constexpr u32 BlurHeight = ScreenHeight / 4;
/// A particle emitter's draw (JfParticle, FUN_006a63c0): its quads (the game's index buffer
/// 0x22fbdf0 makes each 4 vertices the triangles 0 1 2 and 0 2 3), the word of its first vertex in
/// the particle data (ParticleVertexWords each: the position and the z offset as 4 floats, the
/// colour as 4 snorm 16-bit values, the texture coordinates as 2 floats), the word of its
/// vertex constants (u_mvp, u_param0 and u_zoffset: ParticleConstantWords floats), its texture's
/// descriptor and sampler bits (ScreenSampler*), its pixel program (Particle*), its blend
/// (ParticleBlend*) and the pixel programs' colour scale.
struct ParticleDraw {
    u32 quads;
    u32 vertices;
    u32 constants;
    u32 texture;
    u32 sampler;
    u32 program;
    u32 blend;
    float scale;
};
static_assert(sizeof(ParticleDraw) == 32);
/// The particles' pixel programs: JfParticle_fso, JfParticle_AS_fso (the alpha stepped), and
/// JfParticle_Distortion_fso from the particle system's lists at +0xa0 (FUN_00672ea0, after the
/// scene's copy) and +0x80 (FUN_00673a30, with the frame before's copy).
inline constexpr u32 ParticlePlain = 0;
inline constexpr u32 ParticleAlphaStep = 1;
inline constexpr u32 ParticleDistortion = 2;
inline constexpr u32 ParticleDistortionBefore = 3;
inline constexpr u32 ParticleVertexWords = 8;
inline constexpr u32 ParticleConstantWords = 24;
/// The particles' blends (FUN_006a63c0 by the emitter's mode, its tables at 0x13c66a0 and
/// 0x13c6680), the alpha always One, 1 - SrcAlpha, reverse-subtracted: SrcAlpha, 1 - SrcAlpha
/// (modes 0 and 1); SrcAlpha, One added (2) or reverse-subtracted (3); DstColor, SrcAlpha (4);
/// Zero, SrcAlpha (5).
inline constexpr u32 ParticleBlends = 5;
/// Room for a frame's particles: the game's vertex buffers hold 4096 vertices (1024 quads) a frame
/// (FUN_006a5600), and each draw draws at least one quad.
inline constexpr u32 MaxParticleQuads = 1024;
inline constexpr u32 MaxParticleDraws = 1024;
inline constexpr u32 ParticleWords =
    MaxParticleQuads * 4 * ParticleVertexWords + MaxParticleDraws * ParticleConstantWords;

/// The room a ring slot has for the records whose count the game does not bound: draws, one per
/// drawn instance (and as many indirect commands); shadow caster draws, which hold World in place
/// of World * ViewProj (and as many commands a cascade); bone rows (3 rows of 4 floats a bone, a
/// 3 x 4 matrix that maps a column vector); pixel rows (the pixel constants of the items drawn,
/// their material, 4 floats a row); 2D draws (ScreenDraw) and the words of their data.
/// The first room, enough for the heaviest cutscenes and comics, as growing holds the picture for
/// tens of ms; the renderer doubles one when a frame overflowed it or filled more than half of it,
/// and the following frames have that room.
struct Capacities {
    u32 draws = 0x10000;
    u32 casters = 0x8000;
    u32 bone_rows = 0x10000;
    u32 pixel_rows = 0x20000;
    u32 screen_draws = 1024;
    u32 screen_words = 512 * 1024;
    bool operator==(const Capacities&) const = default;
};

/// Where a slot's records lie for its capacities, in bytes from the slot's start: the markers, the
/// draws, their commands, the solid draws' commands again, the frame's constants, the caster draws
/// (the solid ones' matrices alone, then the others' draws from DrawsOfMatrices of their count on),
/// the casters' commands (those of cascade c from caster_commands + c * cascade_commands_bytes),
/// the bone rows, the pixel rows, the 2D draws and data, the particle draws and data;
/// and the slot's size.
struct Layout {
    Capacities size;
    u64 draws;
    u64 commands;
    u64 solid_commands;
    u64 receivers;
    u64 frame;
    u64 caster_draws;
    u64 caster_commands;
    u64 cascade_commands_bytes;
    u64 bones;
    u64 pixels;
    u64 screen_draws;
    u64 screen_data;
    u64 particle_draws;
    u64 particle_data;
    u64 bytes;
};

constexpr u64 Align256(u64 value) {
    return (value + 255) & ~255ull;
}

/// The Draws that count matrices take the room of.
constexpr u32 DrawsOfMatrices(u32 count) {
    constexpr u32 MatrixBytes = sizeof(Draw::world_view_proj);
    return (count * MatrixBytes + sizeof(Draw) - 1) / sizeof(Draw);
}

constexpr Layout MakeLayout(const Capacities& c) {
    Layout l{.size = c};
    l.draws = Align256(MaxMarkers * sizeof(Marker));
    l.commands = l.draws + u64{c.draws} * sizeof(Draw);
    l.solid_commands = l.commands + u64{c.draws} * sizeof(DrawCommand);
    l.receivers = Align256(l.solid_commands + u64{c.draws} * sizeof(DrawCommand));
    l.frame = Align256(l.receivers + u64{c.draws} * sizeof(u32));
    l.caster_draws = l.frame + 1024;
    l.caster_commands = l.caster_draws + u64{c.casters} * sizeof(Draw);
    l.cascade_commands_bytes = u64{c.casters} * sizeof(DrawCommand);
    l.bones = Align256(l.caster_commands + MaxCascades * l.cascade_commands_bytes);
    l.pixels = Align256(l.bones + u64{c.bone_rows} * 16);
    l.screen_draws = Align256(l.pixels + u64{c.pixel_rows} * 16);
    l.screen_data = Align256(l.screen_draws + u64{c.screen_draws} * sizeof(ScreenDraw));
    l.particle_draws = Align256(l.screen_data + u64{c.screen_words} * 4);
    l.particle_data = l.particle_draws + MaxParticleDraws * sizeof(ParticleDraw);
    // The shaders' range of draws (WriteRingDescriptors) also starts at the casters' draws.
    l.bytes = Align256(std::max(l.particle_data + ParticleWords * u64{4},
                                l.caster_draws + u64{c.draws} * sizeof(Draw)));
    return l;
}

/// The rooms a frame found full (Header::full).
inline constexpr u32 FullDraws = 1;
inline constexpr u32 FullCasters = 2;
inline constexpr u32 FullBones = 4;
inline constexpr u32 FullPixels = 8;
inline constexpr u32 FullScreenDraws = 16;
inline constexpr u32 FullScreenWords = 32;

/// A range of the frame's indirect commands.
struct CommandRange {
    u32 first = 0;
    u32 count = 0;
};

/// A run of solid commands; main when all are of G_BG_Main's plain or PL programs with a texture
/// and without a normal map (mesh.frag's MAIN), lit when those are the PL ones, culled when the
/// back faces of all are.
struct SolidRun {
    CommandRange range;
    bool main;
    bool lit;
    bool culled;
};

/// Runs of solid commands the scene's pass draws without writing depth; more draw as the rest do.
inline constexpr u32 MaxSolidRuns = 128;

/// What the render thread reads on the CPU, kept in ordinary memory beside the ring slot.
struct Header {
    /// The game's view-projection (frame packet +0x140) in the game's order, and the matrix that
    /// takes a clip position back to the world position less the eye's, from its x, y and w alone:
    /// through z, whose difference from w holds the distance's last bits, it would shake.
    std::array<float, 16> view_proj{};
    std::array<float, 16> clip_to_world{};
    std::array<float, 4> eye{};
    /// What the capture took of the draw thread, for the F10 counter.
    float capture_ms = 0.0f;
    /// The colour the game clears the scene to (frame packet +0x14, made linear) and the
    /// composite's exposure factors, variant and constants.
    std::array<float, 3> clear_colour{};
    std::array<float, 2> exposure{};
    u32 composite = 0;
    std::array<std::array<float, 4>, CompositeRows> composite_constants{};
    /// Where the game reads its auto exposure's measure back (two floats, the mean and the max
    /// luma: the 1 x 1 target of the auto exposure object R+0xab70, its memory at **(+0x78)), 0
    /// without.
    u64 exposure_result = 0;
    /// The bloom's blurs across and down (the game's 0x19e8344).
    u32 bloom_blurs = 0;
    /// Frames whose light constants are not in the frame's constant memory.
    u32 no_light = 0;
    /// Where the slot's records lie, and the rooms it found full (Full*).
    Layout layout{};
    u32 full = 0;
    u32 markers = 0;
    /// Draws in the slot, one per drawn instance, and the indirect commands that draw them.
    u32 draws = 0;
    u32 commands = 0;
    /// Queue keys walked; of their items, those of the Z prepass, which repeats opaque items, and
    /// the shadow casters of a frame without a shadow pass.
    u32 keys = 0;
    u32 prepass = 0;
    /// Of the other items drawn once: those whose constants begin with World and
    /// World * ViewProj, those whose constants begin with World * ViewProj alone, those whose
    /// constants have another layout, and those without constants in the frame's constant memory.
    u32 world_and_wvp = 0;
    u32 wvp_only = 0;
    /// Items whose constants hold 3 rows of a World, then World * ViewProj (the characters).
    u32 character_layout = 0;
    u32 other_layout = 0;
    u32 no_constants = 0;
    /// Items drawn once with World * ViewProj that are of a mesh class (drawn by FUN_00670750).
    u32 mesh_items = 0;
    /// Items drawn as several instances: all of them, those of another class or whose instance
    /// records hold no World and World * ViewProj, and those past their constants' end, or all of
    /// an item's when its first one's World * ViewProj is not one. Items of the classes whose
    /// records the capture knows from their vertex programs (the glow and leaf classes), however
    /// many instances they draw.
    u32 instanced = 0;
    u32 unknown_instances = 0;
    u32 bad_instances = 0;
    u32 records = 0;
    /// Mesh items whose mesh is not resident, whose index range lies past their mesh's, or that
    /// found the slot full.
    u32 not_resident = 0;
    u32 bad_range = 0;
    u32 overflow = 0;
    /// The cascades the frame's shadow pass draws, 0 when it has none; the light's view-projection
    /// in the game's order (a row vector times it gives the light's clip space, depth from -w to w)
    /// and each cascade's crop of that space, the scales of x and y, then their offsets;
    /// the caster draws, one per instance, and each cascade's commands.
    u32 cascades = 0;
    /// The part of each cascade's layer the casters draw into, from its corner, in texels a side.
    u32 shadow_size = ShadowSize;
    std::array<float, 16> light_view_proj{};
    std::array<std::array<float, 4>, MaxCascades> cascade_crops{};
    /// FrameConstants' own, for the CPU to read.
    std::array<float, 16> character_shadow{};
    std::array<std::array<float, 4>, MaxCascades> cascade_texture{};
    std::array<float, 4> shadow_split{};
    std::array<float, 4> shadow_offset{};
    /// The commands that look the shadow up and whose depth the solid ones' does not hold, and the
    /// leaves': how many numbers of theirs the slot holds, one for each FewDraws of their draws.
    u32 receivers = 0;
    /// And from the end of their room on back, one for each draw with bones.
    u32 skinned_receivers = 0;
    u32 casters = 0;
    std::array<u32, MaxCascades> cascade_commands{};
    std::array<u32, MaxCascades> cascade_triangles{};
    /// A bit per cascade that takes casters, whether one shows in it or not.
    u32 cascades_with_casters = 0;
    /// How many of those are of solid casters, whose depth needs their positions alone. These come
    /// first, and of their instances the slot holds just World, before the others' draws.
    std::array<u32, MaxCascades> solid_casters{};
    /// The casters' depth bias by their slope (frame packet +0x2a30; FUN_00674b30 sets it times
    /// 16 as the polygon offset's scale, with an offset of 1).
    float caster_slope_bias = 0.0f;
    /// Shadow caster items: drawn, skinned ones among them, and ones without a resident mesh, an
    /// affine World or room.
    u32 caster_items = 0;
    u32 skinned_casters = 0;
    u32 lost_casters = 0;
    /// The commands drawn with pipelines of their own: the sky (category 0x27), into the sky's own
    /// target; the clouds (0x44),
    /// blended over the scene after the sky pass; the occluders (0x3d), into depth only before
    /// the rest; the gravity stones (0x30), after the ambient occlusion, which they neither cast
    /// nor take; and their commands not next to the others of their kind, drawn as the rest.
    CommandRange sky;
    CommandRange clouds;
    /// The stand-ins (0x41) without a texture, a fade or a skin, back faces culled.
    CommandRange stand_ins;
    CommandRange occluders;
    CommandRange stones;
    /// Kat's veins (G_CH_Vein, category 0x18), drawn as effects of VeinEffectState after the
    /// depth of field, before the effect list after the transparents.
    CommandRange veins;
    /// The enemies' veins (G_EN_Vein, category 0x38), drawn after Kat's: of VeinEffectState when
    /// hers drew, else of EnemyVeinEffectState.
    CommandRange enemy_veins;
    /// The blended background items (G_BG_Main's Blend programs, category 0x34), which the
    /// transparents draw first (FUN_012d7650): over the scene by their own alpha, the depth
    /// tested, back faces culled.
    CommandRange blended;
    /// The characters' glasses (G_CH_Glasses, category 0x33), which the transparents draw after
    /// the blended items with blend mode 3 (FUN_012d73c0), the depth tested, not written.
    CommandRange glasses;
    /// The enemies' bodies (G_EN_Main, categories 0x24 and 0x26), which the opaque pass draws
    /// with their own programs.
    CommandRange enemies;
    /// The enemies' contour shells (G_EN_Contour, category 0x3f), which the opaque pass draws
    /// after the bodies of category 0x24, their front faces culled.
    CommandRange enemy_contours;
    /// How much of the picture the draw cut by its texture's alpha (category 0x15) that covers the
    /// most of it does, by the boxes of their meshes at rest.
    float cut_cover = 0.0f;
    /// The leaves cut by their texture (category 0x2a), for their time alone.
    CommandRange leaves;
    /// The characters' contour shells (G_CH_Contour, category 0x1e), drawn with their geometry
    /// program where the GPU has geometry shaders.
    CommandRange contours;
    /// The distortion items (G_EF_Distortion), drawn after the particles: category 0x21's with
    /// the half-size copy of the scene the frame before made (FUN_00673a30), then, the scene
    /// copied, category 0x20's and the refraction items of category 0x22 with this frame's
    /// (FUN_00672ea0). Each by its depth mode (FUN_01252a50), which the queue's order keeps
    /// together.
    std::array<std::array<CommandRange, EffectDepthModes>, 3> distortions{};
    /// The frame copies the scene (FUN_00428de0): it holds distortion or refraction items, gravity
    /// stones or distortion particles.
    u32 scene_copy = 0;
    /// What of these but the stones it holds, 0 for none.
    u32 distorts = 0;
    /// What of those but category 0x21's, which can read the scene of the frame before itself.
    u32 reads_copy = 0;
    /// How often the frame draws category 0x21's: twice when it holds refraction items (category
    /// 0x23), for which FUN_00673a30 calls the same walk again.
    u32 first_distortion_draws = 1;
    u32 scattered_commands = 0;
    /// The solid commands, background draws whose program cuts no pixel. Their depth goes before
    /// the colours: from their own commands, those whose back faces are culled from the front on,
    /// the others from the back. The scene's pass then draws them in their places, by their runs.
    u32 culled_solids = 0;
    u32 other_solids = 0;
    u32 solid_runs = 0;
    std::array<SolidRun, MaxSolidRuns> solids{};
    /// The triangles of the queue's draws.
    u64 queue_triangles = 0;
    /// The anti-aliasing after the composite (FUN_00650cb0) runs: the game's 0x19e832c is 2.
    u32 post_aa = 0;
    /// The frame ends in the game's capture target (frame packet +0x4c70, set by FUN_00468c20 as a
    /// comic or menu opens), which the 2D pass draws from while the 3D frame stops
    /// (ScreenTextureHeld).
    u32 capture = 0;
    /// A large solid caster of the far cascades moved: in the last frame's map it shadows itself.
    bool far_caster_moved = false;
    /// The frame draws the sky of another shot, the next frame's: that frame would show the old
    /// shot's sky if the renderer left this one out. Or the auto exposure needs its measure.
    u32 cut = 0;
    /// SSAO (FUN_00652800) runs, 1 or HalfSsao, from the camera-space depth (the game's 0x19e8310
    /// and 0x19e8311 set): the inverse of the projection (frame packet +0xb0) in the game's order
    /// and the projection's [1][1]; the radius and bias (0x19e8318, 0x19e831c); the blur's passes
    /// across and down (0x19e8314) and its edge factor (65535 / 0x19e8328); Apply's strength and
    /// offset (0x19e8320, 0x19e8324).
    u32 ssao = 0;
    /// The depth of field (FUN_00650080) runs (the game's 0x19e8338 set): its focus distance
    /// (0x19e833c) and 1 / its range (0x19e8340, 1 below 1). The inverse projection is captured
    /// when either runs, or something reads the motion.
    u32 dof = 0;
    float dof_focus = 0.0f;
    float dof_inverse_range = 0.0f;
    std::array<float, 16> inverse_projection{};
    float projection_y = 0.0f;
    float ssao_radius = 0.0f;
    float ssao_bias = 0.0f;
    u32 ssao_blurs = 0;
    float ssao_edge = 0.0f;
    float ssao_strength = 0.0f;
    float ssao_offset = 0.0f;
    /// How far along the view the fog leaves nothing of the scene, nor of its occlusion.
    float fog_covers = std::numeric_limits<float>::infinity();
    /// The 2D pass's draws (ScreenDraw, ScreenCall) and the words of 2D data they hold; its draws
    /// left out (01-spectrum-methodology.md section 9); the frame has no 3D scene, only the 2D
    /// pass.
    u32 screen_draws = 0;
    // The 2D draws marked inside are cut off by the screen's 16:9 middle.
    u32 screen_inside = 0;
    u32 screen_words = 0;
    u32 lost_screen_draws = 0;
    u32 screen_only = 0;
    /// The 2D pass draws the captured frame (ScreenTextureHeld).
    u32 screen_held = 0;
    /// The size of the game's back buffer, which its render resolution sets; 0 before it has one.
    std::array<u16, 2> screen_size{};
    /// The sky pass's switches (SkyPass, SkyFog); cloud items left out, the frame's clouds off;
    /// items of a category no pass of the game draws, left out.
    u32 sky_pass = 0;
    u32 clouds_off = 0;
    u32 undrawn = 0;
    /// Commands of the render queue's items; the effect lists' follow, one per effect (effects),
    /// with each one's state (effect_states, by command after queue_commands). Effects left out:
    /// of another class, without their constants, mesh or room.
    u32 queue_commands = 0;
    std::array<CommandRange, EffectLists> effects{};
    std::array<u8, MaxEffects> effect_states{};
    /// The effects and particles may draw at half the scene's size; then how many times over they
    /// cover the screen, about, hidden parts too.
    u32 half_effects = 0;
    float effect_screens = 0.0f;
    u32 lost_effects = 0;
    /// The particles' draws and data words in the slot (ParticleDraw), and draws left out.
    u32 particle_draws = 0;
    u32 particle_words = 0;
    u32 lost_particles = 0;
    /// Pixel rows in the slot, and items whose pixel constants found no room.
    u32 pixel_rows = 0;
    u32 lost_pixel_constants = 0;
    /// Bone rows in the slot; skinned draws, and skinned items whose bones found no room.
    u32 bone_rows = 0;
    u32 skinned_draws = 0;
    u32 lost_bones = 0;
};

/// How much of the screen a triangle covers, 0 to 1, whose corners the rows of matrix, times x, y,
/// z and 1, take to clip space.
inline float ScreenShare(const std::array<float, 16>& matrix,
                         const std::array<std::array<float, 3>, 3>& corners) {
    // Its x, y and w, cut at each edge of the screen in turn, which adds a corner at most.
    std::array<std::array<float, 3>, 7> points;
    u32 count = 0;
    for (const auto& [x, y, z] : corners) {
        const auto clip = [&](u32 column) {
            return matrix[column] * x + matrix[4 + column] * y + matrix[8 + column] * z +
                   matrix[12 + column];
        };
        points[count++] = {clip(0), clip(1), clip(3)};
    }
    for (u32 edge = 0; edge < 4; edge++) {
        const auto inside = [edge](const std::array<float, 3>& p) {
            return edge % 2 == 0 ? p[2] - p[edge / 2] : p[2] + p[edge / 2];
        };
        if (std::all_of(points.begin(), points.begin() + count,
                        [&](const auto& p) { return inside(p) >= 0.0f; })) {
            continue;
        }
        const auto from = points;
        const u32 of = std::exchange(count, 0);
        for (u32 i = 0; i < of; i++) {
            const auto& a = from[i];
            const auto& b = from[(i + 1) % of];
            const float in_a = inside(a);
            const float in_b = inside(b);
            if (in_a >= 0.0f) {
                points[count++] = a;
            }
            if ((in_a >= 0.0f) != (in_b >= 0.0f)) {
                const float t = in_a / (in_a - in_b);
                points[count++] = {a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t,
                                   a[2] + (b[2] - a[2]) * t};
            }
        }
    }
    float area = 0.0f;
    for (u32 i = 0; i < count; i++) {
        const auto& a = points[i];
        const auto& b = points[(i + 1) % count];
        area += (a[0] * b[1] - b[0] * a[1]) / std::max(a[2] * b[2], 1e-12f);
    }
    // Twice the area, of a screen 2 by 2.
    return std::abs(area) / 8.0f;
}

} // namespace GrrPort::Grr::Scene
