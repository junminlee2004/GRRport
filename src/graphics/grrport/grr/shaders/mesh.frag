// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_texture_shadow_lod : require

// Meshes into the scene in high range. Most are lit as the game's background material
// (G_BG_Main_fso): the texture times the material's colour, under the frame's ambient light, a fill
// light as strong as the surface faces the camera, and, for a material that takes the sun, the sun
// by Lambert's law with the shadow of the cascade that holds the point, faded to half light with
// distance. Alpha is that facing, which the composite draws the ink contours from; the texture cuts
// where its alpha is under one half. Characters (G_CH_Main_2_fso) take their texture's colour
// through their material's three-colour toon ramp, write alpha 0 and mark the mask, as the game's
// write 0 and stencil 0x80. The glow category (0x28, G_BG_Glow_fso) shines by itself: the
// texture's colour, at the texture coordinates through the glow's transform (G_BG_Glow_vso), times
// the material's colour plus the material's alpha times the texture's alpha; alpha 0. The clouds
// (0x44, G_BG_Cloud_fso) are the texture times the material, blended by that alpha. The sky (0x27,
// G_BG_Sky_fso), drawn into its own target, is the texture's colour times the material's; alpha 0.
// A draw without a texture samples descriptor 0, white, and shows the tint of its queue category.
// A contour shell draws its back faces in its colour where its texture's alpha reaches its cut.
// A character's glasses (0x33, G_CH_Glasses_fso), added over the scene: the texture times the
// material's colour, darkened in the shadow down to the material's second row's x, times its z
// and the texture's alpha, which is the alpha.
// The plain Lambert material (0x05, 0x06; GfxMaterialLambert_fso): the texture at the coordinates
// times the material's fourth value, times its colour, under the ambient light, the fill light as
// the surface faces the eye and the sun by Lambert's law in the shadow; alpha that facing.
// An enemy's core (0x35, G_EN_Core_fso): its ramp along the first row, further in the more the
// surface turns from the eye, times the material's scale, mixed toward its texture by the
// texture's alpha, plus the sun's highlight in the shadow; alpha 0.
// A gravity stone (0x30, G_BG_GStone_fso) is cut as the Dither programs cut; its normal map leans
// the normal; then its ramp along the first row, further in the less squarely it faces the eye,
// faded in by how squarely it faces, plus the scene's half-size copy at the pixel pushed by the
// leaned view normal, faded in by how little it faces, plus the sun's highlight; alpha that facing.
// G_BG_Mblend (0x1a) is lit as G_BG_Main, its texture mixed to a second by a mask, uncut.
// With MAIN, G_BG_Main's plain category or its PL one, the program serves that one's draws alone,
// those that cut nothing and have a texture but no normal map (Scene::SolidRun::main): most of the
// picture, without the others' branches, and the plain ones without the lights' loop, whose
// registers let AMD's GPUs run half as many pixels at once. With LEAF it serves the leaves alone
// (Scene::Header::leaves), with TOON the characters that Scene::Split::toon names.
// With FOGGED the draw takes the fog. STONE: a gravity stone, drawn after the scene.

#include "textures.glsl"

#define FRAME_SET 1
#define FRAME_BINDING 0
#include "frame.glsl"
#include "ink.glsl"
#ifdef FOGGED
#include "fogged.glsl"
#endif
#ifdef STONE
layout(set = 1, binding = 4) uniform texture2D scene_mask;
#endif
layout(set = 1, binding = 1) uniform sampler2DArrayShadow shadow_map;
// The two far cascades', where they have images of their own (Thread::SizeShadows).
layout(set = 1, binding = 7) uniform sampler2DShadow far_shadow_maps[2];
layout(constant_id = 2) const bool FarApart = false;
// The pixel constants of the frame's items (Scene::PixelOffset).
layout(set = 1, binding = 3, std430) readonly buffer PixelRows {
    vec4 rows[];
} pixel_rows;
// The scene's colour at half its size as the frame before copied it (renderer.cpp, CopyScene), or
// for the stones that frame's scene itself.
layout(set = 1, binding = 5) uniform texture2D scene_copy;
#ifdef STONE
#define WHOLE (textureSize(sampler2D(scene_copy, samplers[0]), 0).x * frame.pixel.x > 0.75)
#endif
#include "scene_copy.glsl"
#include "draw.glsl"

// The draw's queue category and flags, texture descriptor, and a contour shell's colour in four
// half floats; then the first row of the draw's pixel constants in the frame's pixel rows
// (Scene::NoConstants without) and their count, and a contour shell's cut. A command's draws share
// these but for what vertex programs alone read. MAIN and LEAF have those they read from theirs,
// as its thousands of commands draw at once: the first three, then the first row.
#ifdef MAIN
layout(location = 2) flat in uvec4 material;
uvec3 pixel = uvec3(material.w, 0u, 0u);
#elif defined(LEAF)
layout(location = 2) flat in uvec4 material;
uvec3 pixel = uvec3(material.zw, 0u);
#else
uvec4 material = uvec4(draws.records[command.first_draw].material.xy,
                       draws.records[command.first_draw].pixel.zw);
uvec3 pixel = uvec3(draws.records[command.first_draw].pixel.xy,
                    draws.records[command.first_draw].contour.z);
#endif

// The world position less the eye's.
layout(location = 0) in vec3 from_eye;
layout(location = 1) in vec2 uv;
// The vertex's normal in the world, zero for a mesh without normals.
#ifndef LEAF
layout(location = 3) in vec3 world_normal;
#endif
// The second texture coordinates, the tangent and binormal as the normal, the vertex's colour.
#ifdef MAIN
layout(early_fragment_tests) in;
const vec2 uv1 = vec2(0.0);
const vec3 world_tangent = vec3(0.0);
const vec3 world_binormal = vec3(0.0);
const vec4 vertex_colour = vec4(0.0);
#elif defined(LEAF)
const vec3 world_normal = vec3(0.0);
const vec2 uv1 = vec2(0.0);
const vec3 world_tangent = vec3(0.0);
const vec3 world_binormal = vec3(0.0);
const vec4 vertex_colour = vec4(0.0);
#else
layout(location = 5) in vec2 uv1;
layout(location = 6) in vec3 world_tangent;
layout(location = 7) in vec3 world_binormal;
layout(location = 8) in vec4 vertex_colour;
#endif
// The shadow's coordinates, made as the game's vertex and geometry programs make them.
layout(location = 9) in vec4 shadow_point;

layout(location = 0) out vec4 colour;
layout(location = 1) out float character;

// Scene::CategoryBits, Scene::DrawContour, Scene::DrawOpaque and Scene::DrawTransform; the sky,
// glow and cloud categories, and the point-lit background (G_BG_Main_PL).
const uint CategoryBits = 0xffu;
// G_BG_Main's categories (the plain programs, PL, PT and Blend) and its variant's bits above the
// category (Scene::DrawVariantShift): Specular, and the one each category reads its own way.
const uint MainCategory = 0x13u;
const uint PointLitCategory = 0x14u;
const uint CutCategory = 0x15u;
const uint BlendCategory = 0x34u;
const uint DrawVariantShift = 8u;
const uint VariantNormal = 2u;
const uint VariantSpecular = 4u;
const uint VariantByCategory = 8u;
const uint VariantDither = 16u;
// A character's (DrawOpaque) variant bits: VariantNormal, Gradation and Scene::OwnStencil, and
// the mask it leaves: 1 with its own stencil reference (Kat), 0.75 without.
const uint VariantGradation = 8u;
const uint VariantOwnStencil = 32u;
const float CharacterMask = 0.75;
// G_BG_Vblend's category and its variant's bits.
const uint VblendCategory = 0x16u;
const uint VblendSpecular = 2u;
const uint VblendSubSpecular = 4u;
const uint VblendLights = 8u;
// G_BG_Mblend's category and its variant's bits.
const uint MblendCategory = 0x1au;
const uint MblendSpecular = 4u;
const uint MblendLights = 8u;
const uint SkyCategory = 0x27u;
const uint GlowCategory = 0x28u;
const uint DummyCategory = 0x41u;
const uint CutLeafCategory = 0x2au;
const uint CloudCategory = 0x44u;
const uint GStoneCategory = 0x30u;
const uint GStoneBlendCategory = 0x31u;
const uint EnemyCoreCategory = 0x35u;
const uint EnemyCoreBlendCategory = 0x36u;
const uint LambertCategory = 0x05u;
const uint GlassesCategory = 0x33u;
const uint LambertSkinCategory = 0x06u;
const uint DrawContour = 0x80000000u;
const uint DrawOpaque = 0x40000000u;
const uint DrawTransform = 0x08000000u;
const uint DrawLeaf = 0x04000000u;
const uint DrawLights = 0x02000000u;
const uint DrawReflection = 0x00800000u;
const uint DrawReflectionAdd = 0x00400000u;
const uint DrawBlend = 0x00080000u;
const uint DrawCull = 0x00010000u;

// A pixel its program cuts, dropped at the end of main: the textures read after the cut take their
// mip from the pixel's neighbours, which the game's GPU keeps running past it.
bool cut = false;

// The capture gives MAIN only draws that hold every row it reads.
bool HasPixelRow(uint row) {
#ifdef TOON
    // It gives TOON only draws of at least these.
    if (row < 9u) {
        return true;
    }
#endif
#ifdef MAIN
    return true;
#else
    return pixel.x != 0xffffffffu && row < pixel.y;
#endif
}

// Row r of the draw's pixel constants, or fallback past them.
vec4 PixelRow(uint row, vec4 fallback) {
    return HasPixelRow(row) ? pixel_rows.rows[pixel.x + row] : fallback;
}

// x clamped to 0 to 1, NaN to 0 as the game's clamp takes it, then eased in and out.
float Smooth(float x) {
    x = x > 0.0 ? min(x, 1.0) : 0.0;
    return x * x * (3.0 - 2.0 * x);
}

vec3 CategoryColour(uint category) {
    const float hue = fract(float(category) * 0.618034);
    return clamp(abs(fract(hue + vec3(0.0, 2.0 / 3.0, 1.0 / 3.0)) * 6.0 - 3.0) - 1.0, 0.0, 1.0);
}

// One compared lookup in the shadow map, which has one level, named: Intel's driver can lose the
// device on an implicit level inside a branch taken by the pixel, as the cascade's is.
float ShadowTap(vec4 at) {
    return textureLod(shadow_map, at, 0.0);
}

// A far cascade's taps in its own image, as CascadeTaps' in a layer.
float FarTaps(sampler2DShadow map, vec2 at, vec2 x, vec2 y, float depth, bool one) {
    if (one) {
        return textureLod(map, vec3(at, depth), 0.0);
    }
    float lit = 0.0;
    for (int i = 0; i < 4; i++) {
        const vec2 offset = vec2(x[i & 1], y[i >> 1]) * frame.cascade_texel;
        lit += textureLod(map, vec3(at + offset, depth), 0.0);
    }
    return 0.25 * lit;
}

// A cascade's four taps of the shadow at its coordinates s (Shadow): its
// texture coordinates by its scale and offset, the depth s.z on its layer; around them four
// texels apart by half and one and a half texels, a pattern that moves with each pixel's parity;
// or the one at them.
float CascadeTaps(float layer, vec4 s, bool one) {
    const uint c = uint(layer);
    if (((frame.cascades_with_casters >> c) & 1u) == 0u) {
        return 1.0;
    }
    const vec4 crop = frame.cascade_texture[c];
    vec2 at = s.xy * crop.xy + crop.zw;
    // 0.25 in an even pixel, 0.75 in an odd one.
    const vec2 parity = fract(gl_FragCoord.xy * 0.5);
    const float left = 2.0 * parity.x - 2.0;
    const float low = 2.0 * abs(parity.x - parity.y) - 1.5;
    const vec2 x = vec2(left, left + 2.0);
    const vec2 y = vec2(low, low + 2.0);
    if (FarApart && c >= 2u) {
        float depth = s.z;
        if (c == frame.kept_cascade) {
            at += s.yx * frame.kept_turn.xy;
            // Past the depths of the frame that drew the map, but within this one's, is light.
            depth = min(s.z * frame.kept_turn.z + frame.kept_turn.w, max(s.z, 0.9999));
        }
        // A branch for each image: AMD's GPUs would loop over an index into them.
        if (c == 2u) {
            return FarTaps(far_shadow_maps[0], at, x, y, depth, one);
        }
        return FarTaps(far_shadow_maps[1], at, x, y, depth, one);
    }
    if (one) {
        return ShadowTap(vec4(at, layer, s.z));
    }
    float lit = 0.0;
    for (int i = 0; i < 4; i++) {
        const vec2 offset = vec2(x[i & 1], y[i >> 1]) * frame.cascade_texel;
        lit += ShadowTap(vec4(at + offset, layer, s.z));
    }
    return 0.25 * lit;
}

// The light reaching the point, as every material's pixel program looks it up (G_BG_Main_fso,
// G_BG_Leaf_*_fso, G_BG_Vblend_fso, G_CH_Main_2_*_fso) from the coordinates its vertex or geometry
// program makes (shadow_point); with four cascades (shadow_mode 2) the cascade is picked by the
// camera's depth in w, z log2(w' y + 1) of w' = (w + x) y clamped (the split's x to w), at most
// 3.5, the next cascade blended in past 0.9 of the way; else one tap at the coordinates over w. A
// cascade no caster drew is lit. one: a single tap in each cascade.
float Shadow(bool one) {
    if (cut || frame.cascades == 0u) {
        return 1.0;
    }
    const vec4 s = shadow_point;
    if (frame.shadow_mode != 2u) {
        if ((frame.cascades_with_casters & 1u) == 0u) {
            return 1.0;
        }
        return ShadowTap(vec4(s.xy / s.w, 0.0, s.z / s.w));
    }
    const vec4 split = frame.shadow_split;
    const float near = clamp((s.w + split.x) * split.y, 0.0, 1.0);
    const float f = min(split.z * log2(near * split.w + 1.0), 3.5);
    // The layer stays a float: NVIDIA's driver folds float(uint(f)) to f, rounding past .5 up.
    const float layer = floor(f);
    float lit = CascadeTaps(layer, s, one);
    const float past = fract(f);
    if (past > 0.9) {
        const float t = clamp((past - 0.9) * 9.9999, 0.0, 1.0);
        lit += t * t * (3.0 - 2.0 * t) * (CascadeTaps(layer + 1.0, s, one) - lit);
    }
    return lit;
}

float Shadow() {
    return Shadow(false);
}

// The point lights G_BG_Main_PL_fso adds to the fill light: as many as the material's row 4.x
// names, by the indices of its row 5, cycling through the four; each fades by w / (w + 9 (d - 1))
// squared, less 0.01, with d the distance (at least 1) and w its range, and lights by the facing
// toward it. The lights' positions are relative to the eye, as G_BG_Main_vso's position output
// (the world position less the eye) is. An index past the frame's lights reads nothing, as the
// PS4's buffer loads do. The Specular PL programs add each light mirrored in the surface to the
// highlight: gloss holds its power and strength, 0 for the others.
vec4 PointLights(vec3 normal, uint count_row, bool facing, vec2 gloss, inout vec3 highlight) {
    vec4 sum = vec4(0.0);
    const uint first = frame.point_lights.x;
    const uint lights = frame.point_lights.y;
    if (cut || lights == 0u) {
        return sum;
    }
    const int count = floatBitsToInt(PixelRow(count_row, vec4(0.0)).x);
    ivec4 indices = floatBitsToInt(PixelRow(count_row + 1u, vec4(0.0)));
    // The game's buffer holds at most 33 lights.
    for (int i = 0; i < min(count, 33); i++) {
        const uint index = uint(indices.x);
        indices = indices.yzwx;
        if (index >= lights) {
            continue;
        }
        const vec4 position = pixel_rows.rows[first + index * 2u];
        const vec3 to_light = position.xyz - from_eye;
        const float d = max(length(to_light), 1.0);
        const float fade = position.w / (position.w + 9.0 * (d - 1.0));
        const float lit = max(fade * fade - 0.01, 0.0);
        if (lit == 0.0) {
            continue;
        }
        const vec4 colour = pixel_rows.rows[first + index * 2u + 1u];
        const vec3 toward = normalize(to_light);
        sum += colour * lit * (facing ? max(dot(normal, toward), 0.0) : 1.0);
        const float mirrored =
            gloss.y != 0.0 ? dot(reflect(toward, normal), normalize(from_eye)) : 0.0;
        highlight += colour.rgb * (mirrored > 0.0 ? lit * gloss.y * pow(mirrored, gloss.x) : 0.0);
    }
    return sum;
}

vec4 PointLights(vec3 normal, uint count_row, bool facing) {
    vec3 highlight = vec3(0.0);
    return PointLights(normal, count_row, facing, vec2(0.0), highlight);
}

// The reflection texture (Scene::ReflectionRows, the last of the draw's rows) at the mesh's
// coordinates moved by those rows.
vec4 Reflection() {
    const uint row = pixel.y - 3u;
    const vec4 r0 = PixelRow(row, vec4(0.0));
    const vec4 r1 = PixelRow(row + 1u, vec4(0.0));
    const uint descriptor = floatBitsToUint(PixelRow(row + 2u, vec4(0.0)).x);
    const vec2 at = (uv.x + r1.z) * r0.xy + (uv.y + r1.w) * r0.zw + r1.xy;
    return texture(Map(descriptor), at);
}

// A character's colour (G_CH_Main_2_fso) from its texture's: a toon coordinate from the facing
// and the sun's light picks between the material's three colours, each weighted by its shadow
// weight brought to 1 by the sun. With the point lights (G_CH_Main_2_PL_fso) their colour sum
// halves into the first colour and their fourth sum joins the sun's light; with a reflection
// (ReflectionM, ReflectionA) the second texture, weighted as the others, is mixed in or added by
// the material's mask times the texture's alpha.
vec3 Toon(vec4 texel, vec3 normal, float facing, uint flags) {
    const vec4 m0 = PixelRow(0u, vec4(0.0));
    const vec4 m1 = PixelRow(1u, vec4(0.0));
    const vec4 m2 = PixelRow(2u, vec4(0.0));
    const vec4 m3 = PixelRow(3u, vec4(0.0));
    const vec4 m4 = PixelRow(4u, vec4(0.0));
    const vec4 m5 = PixelRow(5u, vec4(0.0));
    const vec4 m6 = PixelRow(6u, vec4(0.0));
    // Light row 6's last value weights the sun on characters; constant 33 lets it in.
    const bool sunlit = floatBitsToUint(PixelRow(8u, vec4(0.0)).y) != 0u;
    const float sun_weight = sunlit ? frame.light[6].w : 0.0;
    const float lit = sun_weight != 0.0 ? sun_weight * Shadow() : 0.0;
    const bool lights = (flags & DrawLights) != 0u;
    const vec4 point = lights ? PointLights(normal, 8u, true) : vec4(0.0);
    const float sun = sun_weight * max(-dot(normal, frame.light[5].xyz), 0.0) + point.a;
    const vec4 weights = mix(m6, vec4(1.0), lit);
    const float t = m1.w + m2.w * facing + m0.w * sun;
    const float bright = Smooth((t - m3.y) * (1.0 / (m3.x - m3.y)));
    const float dark = Smooth((t - m3.z) * (1.0 / (m3.w - m3.z)));
    const vec3 first = lights ? 0.5 * (m0.rgb + point.rgb) : m0.rgb * weights.x;
    vec3 ramp = mix(m1.rgb * weights.y, first, bright);
    ramp = mix(ramp, m2.rgb * weights.z, dark);
    // Gradation (G_CH_Main_2_Gradation_*): the texture's alpha, times rows 5's and 7's w, takes
    // the colour to row 7's.
    vec3 tinted = texel.rgb * m5.rgb;
    if (((flags >> DrawVariantShift) & VariantGradation) != 0u) {
        const vec4 m7 = PixelRow(7u, vec4(0.0));
        tinted = mix(tinted, m7.rgb, texel.a * m5.w * m7.w);
    }
    vec3 result = tinted * ramp;
    const float deep = min(1.0, 0.25 * (m1.w + m2.w + m0.w * (sun_weight + point.a)));
    result = mix(result, m2.rgb * weights.z, dark * deep);
    if ((flags & DrawReflection) != 0u) {
        const vec3 reflection = weights.w * Reflection().rgb;
        const float mask = m4.y * texel.a * m5.w;
        result = (flags & DrawReflectionAdd) != 0u ? result + mask * reflection
                                                   : mix(result, reflection, mask);
    }
    return m4.w * result;
}

// G_EN_Core_fso: row 0 of the material: the ramp's reach, its scale, the highlight's strength and
// power. The ramp is contour colour's first word; the texture the draw's, mixed over the ramp by
// its alpha (all G_EN_Core_Blend_fso adds before its alpha).
vec3 EnemyCore(vec4 texel, bool highlighted) {
    const vec4 m0 = PixelRow(0u, vec4(0.0));
    const vec3 normal = normalize(world_normal);
    const vec3 view = normalize(-from_eye);
    const vec3 ramp =
        texture(Map(material.z), vec2(min(1.0, m0.x * (1.0 - dot(normal, view))), 0.0)).rgb;
    const vec3 mixed = mix(m0.y * ramp, texel.rgb, texel.a);
    if (!highlighted) {
        return mixed;
    }
    const vec3 from_sun = frame.light[5].xyz;
    const vec3 mirrored = from_sun - normal * (2.0 * dot(normal, from_sun));
    const float towards = max(dot(mirrored, view), 0.0);
    const float highlight = m0.z * (towards > 0.0 ? pow(towards, m0.w) : 0.0);
    return mixed + frame.light[4].rgb * (highlight * Shadow(true));
}

// x clamped to 0 to 1 as the game's clamp takes it, then eased in and out.
float Ease(float x) {
    x = clamp(x, 0.0, 1.0);
    return x * x * (3.0 - 2.0 * x);
}

// The Dither programs' cut: a material fading out (fade.x under 1) keeps the pixels the frame's
// pattern, repeated over the screen by the light's ninth row, lets through. The game's sampler
// holds the pattern to its first mip.
bool DitheredOut(vec4 fade) {
    const float pattern =
        textureLod(Map(frame.dither.x),
                   gl_FragCoord.xy * frame.light[8].xy, 0.0)
            .r;
    return fade.x < 1.0 && (fade.x < pattern ? fade.y : fade.z) <= 0.0;
}

// G_BG_GStone_fso: rows 0 to 3 its material (m0: the normal map's strength, the highlight's
// strength and power, the ramp's reach; m1: where the ramp fades in, its scale, the copy's push,
// where the copy fades in; m2.x the copy's scale; m3 the dither cut), then the view's turn
// (Scene::GStoneViewRows). The ramp is the draw's texture, the normal map contour colour's second
// word. Alpha is the facing. The blended stones (0x31, G_BG_GStone_Blend_fso) draw the ramp's term
// alone, times m2.y, which is their alpha.
vec4 GStone(bool blended) {
    const vec4 m0 = PixelRow(0u, vec4(0.0));
    const vec4 m1 = PixelRow(1u, vec4(0.0));
    const vec4 m2 = PixelRow(2u, vec4(0.0));
    cut = cut || DitheredOut(PixelRow(3u, vec4(1.0)));
    const vec2 lean =
        2.0 * texture(Map(material.w), uv).xy -
        1.0;
    const vec3 normal = normalize(world_normal + m0.x * (lean.x * world_tangent +
                                                         lean.y * world_binormal));
    const vec3 view = normalize(from_eye);
    const float facing = max(-dot(normal, view), 0.0);
    const uint row = pixel.y - 3u;
    const vec3 turned = world_normal.x * PixelRow(row, vec4(0.0)).xyz +
                        world_normal.y * PixelRow(row + 1u, vec4(0.0)).xyz +
                        world_normal.z * PixelRow(row + 2u, vec4(0.0)).xyz;
    const vec3 ramp =
        texture(Map(material.y), vec2(min(1.0, m0.w * (1.0 - facing)), 0.0)).rgb;
    const vec3 lit = ramp * Ease((facing - m1.x) / (1.0 - m1.x)) * m1.y;
    if (blended) {
        return vec4(lit * m2.y, m2.y);
    }
    // The game divides by its 1920 by 1080 target; the copy is half the scene's size.
    const vec2 scene_size =
        vec2((WHOLE ? 1 : 2) * textureSize(sampler2D(scene_copy, samplers[0]), 0));
    // The push is for a 16:9 scene; the patches for other shapes scale it with the shape.
    const float shape = (16.0 / 9.0) * scene_size.y / scene_size.x;
    const vec2 at =
        gl_FragCoord.xy / scene_size + m1.z * shape * vec2(shape, 1.0) * (turned.xy + m0.x * lean);
    const vec3 copy = min(Copy(at), 10.0);
    const vec3 from_sun = frame.light[5].xyz;
    const vec3 mirrored = from_sun - normal * (2.0 * dot(normal, from_sun));
    const float towards = max(dot(mirrored, view), 0.0);
    return vec4(lit + copy * Ease((1.0 - facing - m1.w) / (1.0 - m1.w)) * m2.x +
                    frame.light[4].rgb * m0.y * (towards > 0.0 ? pow(towards, m0.z) : 0.0),
                Ink(facing));
}

// A leaf, by its texture's texel.
void ShadeLeaf(vec4 base) {
    const uint flags = material.x;
    const uint category = flags & CategoryBits;
    const vec4 m0 = PixelRow(0u, vec4(1.0, 1.0, 1.0, 0.0));
    if ((category == CutLeafCategory && m0.w > base.r + base.g + base.b) ||
        (((flags >> DrawVariantShift) & VariantDither) != 0u &&
         DitheredOut(PixelRow(2u, vec4(1.0))))) {
        discard;
    }
    vec3 light = PixelRow(1u, vec4(1.0)).rgb;
    if ((flags & DrawLights) != 0u) {
        light += PointLights(vec3(0.0), 3u, false).rgb;
    }
    if (floatBitsToUint(PixelRow(3u, vec4(0.0)).y) != 0u) {
        light += frame.light[4].rgb * Shadow();
    }
    colour = vec4(base.rgb * m0.rgb * light, Ink(1.0));
    character = 0.0;
}

#ifdef LEAF
void Shade() {
    ShadeLeaf(texture(Map(material.y), uv));
}
#else
void Shade() {
    const uint flags = material.x;
#if !defined(MAIN) && !defined(TOON)
    // The back faces the game's pass culls (Scene::DrawCull); the main solids' pipeline does.
    // Dropped at the end of main: with a discard here, Intel's Windows driver reads far too coarse
    // mips below on a UHD Graphics.
    if ((flags & DrawCull) != 0u && !gl_FrontFacing) {
        cut = true;
    }
#endif
    const uint texture_index = material.y;
#ifdef MAIN
    const uint category = MAIN;
    const vec2 at = uv;
    const vec4 base = texture(Map(texture_index), at);
    const bool opaque = false;
    const bool main_material = true;
    const bool vblend = false;
    const bool mblend = false;
    const bool stand_in = false;
    const uint variant =
        (flags >> DrawVariantShift) & (0xffu & ~(VariantNormal | VariantDither));
#else
    const uint category = flags & CategoryBits;
#ifdef TOON
    const vec2 at = uv;
#else
    // A glow's texture coordinates through its transform (Scene::GlowRows).
    const vec2 at = (flags & DrawTransform) != 0u
                        ? uv.x * PixelRow(pixel.y - 3u, vec4(0.0)).xy +
                              uv.y * PixelRow(pixel.y - 2u, vec4(0.0)).xy +
                              PixelRow(pixel.y - 1u, vec4(0.0)).xy
                        : uv;
#endif
    const vec4 base =
        texture(Map(texture_index), at);
#ifndef TOON
    if ((flags & DrawContour) != 0u) {
        if (gl_FrontFacing || base.a < uintBitsToFloat(pixel.z)) {
            discard;
        }
        colour = vec4(unpackHalf2x16(material.z), unpackHalf2x16(material.w).x, 0.0);
        character = CharacterMask;
        return;
    }
    // A leaf (G_BG_Leaf_PT_fso, G_BG_Leaf_PT_PL_fso): cut where its texture's sum of colours is
    // under the material's first alpha (the PT ones, category 0x2a, alone; G_BG_Leaf_fso, 0x29, is
    // the same without the cut), then the texture times the material's colour under the
    // material's own light, the point lights whatever their angle, and the sun in its shadow; alpha
    // 1. Its Dither programs (G_BG_Leaf_PT_Dither_fso and the PL one) fade by the third row.
    if ((flags & DrawLeaf) != 0u) {
        ShadeLeaf(base);
        return;
    }
    if (category == CloudCategory) {
        colour = base * PixelRow(0u, vec4(1.0));
        character = 0.0;
        return;
    }
    // G_CH_Glasses_fso: a = m0.a x the texture's alpha; m0.rgb x the texture x a, shaded to m1.x
    // in shadow, x m1.z x a, added over the scene. _Reflection_fso, r = m1.y x the reflection:
    // adds r.rgb x r.a to the colour and the length of r.rgb to the last a, at most 1.
    if (category == GlassesCategory) {
        const vec4 m0 = PixelRow(0u, vec4(1.0));
        const vec4 m1 = PixelRow(1u, vec4(0.0, 0.0, 1.0, 0.0));
        const float shade = m1.x + Shadow() * (1.0 - m1.x);
        const float a = m0.a * base.a;
        vec3 rgb = m0.rgb * base.rgb * a;
        float cover = a;
        if ((flags & DrawReflection) != 0u) {
            const vec4 reflection = m1.y * Reflection();
            rgb += reflection.rgb * reflection.a;
            cover = min(length(reflection.rgb) + a, 1.0);
        }
        colour = vec4(rgb * (shade * m1.z * cover), cover);
        character = 0.0;
        return;
    }
    if (category == LambertCategory || category == LambertSkinCategory) {
        const vec4 m0 = PixelRow(0u, vec4(1.0));
        const vec3 texel =
            texture(Map(texture_index), uv * m0.w)
                .rgb;
        const vec3 normal = normalize(world_normal);
        const vec3 view = normalize(from_eye);
        const float facing = max(-dot(normal, view), 0.0);
        const float toward = max(-dot(normal, frame.light[5].xyz), 0.0);
        const float lit = toward > 0.0 ? Shadow() : 1.0;
        colour = vec4(texel * m0.rgb *
                          (frame.light[3].rgb + frame.light[2].rgb * facing +
                           frame.light[4].rgb * (toward * lit)),
                      Ink(facing));
        character = 0.0;
        return;
    }
    if (category == EnemyCoreCategory) {
        colour = vec4(EnemyCore(base, true), 0.0);
        character = 0.0;
        return;
    }
    // G_EN_Core_Blend_fso: premultiplied by the alpha, the row after the draw's.
    if (category == EnemyCoreBlendCategory) {
        const float alpha = pixel_rows.rows[pixel.x + pixel.y - 1u].x;
        colour = vec4(EnemyCore(base, false) * alpha, alpha);
        character = 0.0;
        return;
    }
    if (category == GStoneCategory || category == GStoneBlendCategory) {
        colour = GStone(category == GStoneBlendCategory);
        character = 0.0;
        return;
    }
    if (category == SkyCategory) {
        colour = vec4(base.rgb * PixelRow(0u, vec4(1.0)).rgb, 0.0);
        character = 0.0;
        return;
    }
    if (category == GlowCategory) {
        const vec4 glow = PixelRow(0u, vec4(1.0, 1.0, 1.0, 0.0));
        colour = vec4(base.rgb * (glow.rgb + glow.a * base.a), 0.0);
        // Its Dither program (G_BG_Glow_Dither_fso) fades by the second row.
        cut = cut || (((flags >> DrawVariantShift) & VariantDither) != 0u &&
                      DitheredOut(PixelRow(1u, vec4(1.0))));
        character = 0.0;
        return;
    }
#endif
#ifdef TOON
    const bool opaque = true;
    const bool main_material = false;
    const bool vblend = false;
    const bool mblend = false;
    const bool stand_in = false;
    const uint variant = (flags >> DrawVariantShift) & 0xffu;
#else
    const bool opaque = (flags & DrawOpaque) != 0u;
    // G_BG_Main's programs cut nothing but the PT ones, under the material's own alpha (its second
    // row's w).
    const bool main_material = category == MainCategory || category == PointLitCategory ||
                               category == CutCategory || category == BlendCategory;
    const bool vblend = category == VblendCategory;
    const bool mblend = category == MblendCategory;
    const bool stand_in = category == DummyCategory;
    const uint variant = main_material || vblend || mblend || opaque || stand_in
                             ? (flags >> DrawVariantShift) & 0xffu
                             : 0u;
#endif
#endif
    // A PT character's programs (G_CH_Main_2_*PT_fso) cut under its cut (Scene::Draw), by the
    // texture's alpha times row 5's w; the other characters' cut is 0.
    if (main_material ? category == CutCategory && base.a < PixelRow(1u, vec4(0.0)).w
        : opaque      ? base.a * PixelRow(5u, vec4(1.0)).w < uintBitsToFloat(pixel.z)
                      : !vblend && !mblend && base.a < 0.5) {
        cut = true;
    }
    // The Dither programs fade by the fourth row, G_BG_Dummy_Dither_fso by the first.
    if ((variant & VariantDither) != 0u && DitheredOut(PixelRow(stand_in ? 0u : 3u, vec4(1.0)))) {
        cut = true;
    }
    // G_BG_Main's programs turn the normal of a back face and make it a unit one, as Vblend's and
    // Mblend's Specular one do without the turn; the characters' and Mblend's other ones take it
    // as it comes; nor do the Normal Specular Dither ones but the PT turn it. A mesh without
    // normals takes its face's, turned to the eye.
    const uint unturned = VariantNormal | VariantSpecular | VariantDither;
#ifdef MAIN
    const bool turned = true;
#else
    const bool turned =
        main_material && (category == CutCategory || (variant & unturned) != unturned);
#endif
    const vec3 to_eye = -from_eye;
    vec3 normal = world_normal;
    const float square = dot(normal, normal);
    if (square <= 1e-8) {
        normal = normalize(cross(dFdx(from_eye), dFdy(from_eye)));
        normal = dot(normal, to_eye) < 0.0 ? -normal : normal;
    } else if (!opaque && (!mblend || (variant & MblendSpecular) != 0u)) {
        const float unit = inversesqrt(square);
        normal *= turned && !gl_FrontFacing ? -unit : unit;
    }
    // The Normal programs of G_BG_Main and of the characters (G_CH_Main_2_Normal_*): the normal
    // map's two channels, from -1 to 1 times the material's scale (G_BG_Main's row 1 z, a
    // character's row 4 x), lean the normal along the tangent and the binormal.
    if ((main_material || opaque) && (variant & VariantNormal) != 0u && material.w != 0u) {
        const vec2 lean =
            (2.0 * texture(Map(material.w), at).xy -
             1.0) *
            (opaque ? PixelRow(4u, vec4(0.0)).x : PixelRow(1u, vec4(0.0)).z);
        normal = normalize(normal + lean.x * world_tangent + lean.y * world_binormal);
    }
    const float facing = max(dot(normal, normalize(to_eye)), 0.0);
    // G_BG_Dummy: how far it faces the eye, in the colour as in the alpha.
    if (stand_in) {
        colour = vec4(vec3(facing), Ink(facing));
        character = 0.0;
        return;
    }
#if defined(MAIN) || defined(TOON)
    const vec3 surface = base.rgb;
#else
    const vec3 surface = texture_index == 0u
                             ? mix(vec3(0.8), CategoryColour(category), 0.35)
                             : base.rgb;
#endif
    // A character with its material's constants (9 rows or more).
    if (opaque && HasPixelRow(8u)) {
        colour = vec4(Toon(vec4(surface, base.a), normal, facing, flags), 0.0);
        // The Blend program (G_CH_Main_2_Blend_fso): the colour times the item's alpha, the last
        // of the draw's rows, which is the alpha.
        if ((flags & DrawBlend) != 0u) {
            const float alpha = pixel_rows.rows[pixel.x + pixel.y - 1u].x;
            colour = vec4(colour.rgb * alpha, alpha);
        }
        character = (variant & VariantOwnStencil) != 0u ? 1.0 : CharacterMask;
        return;
    }
    // Light rows: 0 the camera's forward axis, 1 the shadows' fade (near, far, scale, offset),
    // 2 the fill colour, 3 the ambient colour, 4 the sun's colour, 5 the sun's direction. Pixel
    // constants 0-2 are the material's colour, 4 and 5 the highlight's power and strength, 17 lets
    // the sun in. The variant's bit by category: the PL programs of the PT and Blend categories,
    // the FixedShadow ones of the plain category, which take the fade's scale for the sun's share.
    const bool by_category = (variant & VariantByCategory) != 0u;
    vec3 light = frame.light[3].rgb + frame.light[2].rgb * facing;
    // The Specular programs' highlight: its power, and its strength times the specular map's green.
    vec3 highlight = vec3(0.0);
    vec2 gloss = vec2(0.0);
    if (main_material && (variant & VariantSpecular) != 0u) {
        gloss = PixelRow(1u, vec4(0.0)).xy * vec2(1.0, texture(Map(material.z), at).g);
    }
    if (category == PointLitCategory ||
        (by_category && (category == CutCategory || category == BlendCategory)) ||
        (vblend && (variant & VblendLights) != 0u) || (mblend && (variant & MblendLights) != 0u)) {
        light += PointLights(normal, 4u, true, gloss, highlight).rgb;
    }
    // G_BG_Vblend: the second texture, at the second coordinates, times the material's second
    // colour, mixed to the first by the vertex's red; each has its highlight's power and
    // strength (the material's third row), the strength times its specular map's green in the
    // Specular and SubSpecular programs.
    const float mixed = vertex_colour.r;
    vec3 tinted = surface * (opaque ? vec3(1.0) : PixelRow(0u, vec4(1.0)).rgb);
    if (vblend) {
        const vec3 second =
            texture(Map(material.z), uv1).rgb;
        tinted = mix(second * PixelRow(1u, vec4(1.0)).rgb,
                     base.rgb * PixelRow(0u, vec4(1.0)).rgb, mixed);
    }
    // G_BG_Mblend: the second texture times the material's second colour, mixed in by the green
    // of the mask at the second coordinates.
    const float mask =
        mblend ? texture(Map(material.w), uv1).g
               : 0.0;
    if (mblend) {
        const vec3 second =
            texture(Map(material.z), at).rgb;
        tinted = mix(base.rgb * PixelRow(0u, vec4(1.0)).rgb, second * PixelRow(1u, vec4(1.0)).rgb,
                     mask);
    }
    if (floatBitsToUint(PixelRow(4u, vec4(0.0)).y) != 0u) {
        const vec4 fade = frame.light[1];
        float lit = fade.z;
        const vec3 from_sun = frame.light[5].xyz;
        const float toward = max(-dot(normal, from_sun), 0.0);
        // The programs with a highlight: the sun mirrored in the surface, towards the eye.
        float towards = 0.0;
        if (gloss.y != 0.0 || vblend || mblend) {
            const vec3 mirrored = from_sun - normal * (2.0 * dot(normal, from_sun));
            towards = max(dot(mirrored, normalize(to_eye)), 0.0);
        }
        if (!(by_category && category == MainCategory)) {
            const float depth =
                clamp(dot(frame.light[0].xyz, -to_eye) * Aslant(), fade.x, fade.y);
            // The shadow is looked up only where it counts: before its end and in the sun's light.
            const bool seen = depth < fade.y && (toward > 0.0 || towards > 0.0);
            const float shadow = seen ? Shadow() : 0.0;
            lit = 0.2 * (fade.z * depth - fade.w + shadow * (fade.y - depth));
        }
        const vec3 sun = frame.light[4].rgb * lit;
        light += frame.light[4].rgb * (lit * toward);
        if (vblend) {
            const vec4 m2 = PixelRow(2u, vec4(0.0));
            const float first_strength =
                m2.z * ((variant & VblendSpecular) != 0u ? texture(Map(material.w), at).g : 1.0);
            const float second_strength =
                m2.w * ((variant & VblendSubSpecular) != 0u ? texture(Map(pixel.z), at).g : 1.0);
            const vec2 powers =
                towards > 0.0 ? vec2(pow(towards, m2.x), pow(towards, m2.y)) : vec2(0.0);
            highlight =
                sun * mix(second_strength * powers.y, first_strength * powers.x, mixed);
        } else if (mblend && (variant & MblendSpecular) != 0u) {
            // Each texture's highlight: its power (the material's fourth row's x, y), its strength
            // (z, w) times its specular map's green; the maps' descriptors are the last row.
            const vec4 m3 = PixelRow(3u, vec4(0.0));
            const uvec2 maps = floatBitsToUint(PixelRow(pixel.y - 1u, vec4(0.0)).xy);
            const float first_strength =
                m3.z * texture(Map(maps.x), at).g;
            const float second_strength =
                m3.w * texture(Map(maps.y), at).g;
            const vec2 powers =
                towards > 0.0 ? vec2(pow(towards, m3.x), pow(towards, m3.y)) : vec2(0.0);
            highlight =
                sun * mix(first_strength * powers.x, second_strength * powers.y, mask);
        } else if (towards > 0.0) {
            highlight += sun * (gloss.y * pow(towards, gloss.x));
        }
    }
    colour = vec4(highlight + tinted * light, opaque ? 0.0 : Ink(facing));
    // The Blend programs: the colour times the material's alpha (its first row's w), which is
    // the alpha.
    if (category == BlendCategory) {
        const float alpha = PixelRow(0u, vec4(1.0)).w;
        colour = vec4(colour.rgb * alpha, alpha);
    }
    character = !opaque ? 0.0 : (variant & VariantOwnStencil) != 0u ? 1.0 : CharacterMask;
}
#endif

void main() {
    // Before the shading in the programs that hold few registers then: more would let a GPU run
    // fewer pixels at once.
#ifdef MAIN
    const vec4 fog = DrawnFog();
#endif
    Shade();
#if defined(FOGGED) && !defined(MAIN)
    const vec4 fog = DrawnFog();
#endif
#ifdef STONE
    // It leaves the mask, by which the composite tones it like what is behind.
    const float mask =
        texelFetch(sampler2D(scene_mask, samplers[0]), ivec2(gl_FragCoord.xy), 0).r;
#else
    const float mask = character;
#endif
    if (cut) {
        discard;
    }
#ifdef FOGGED
    colour.rgb = mix(colour.rgb, Toned(fog.rgb, mask), fog.a);
#endif
}
