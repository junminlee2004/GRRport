// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_GOOGLE_include_directive : require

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

layout(set = 0, binding = 2) uniform texture2D textures[];
layout(set = 0, binding = 1) uniform sampler linear_sampler;

#define FRAME_SET 1
#define FRAME_BINDING 0
#include "frame.glsl"
layout(set = 1, binding = 1) uniform sampler2DArrayShadow shadow_map;
// The pixel constants of the frame's items (Scene::PixelOffset).
layout(set = 1, binding = 3, std430) readonly buffer PixelRows {
    vec4 rows[];
} pixel_rows;
// The scene's colour at half its size as the frame before copied it (renderer.cpp, CopyScene).
layout(set = 1, binding = 5) uniform texture2D scene_copy;

layout(location = 0) in vec3 world_position;
layout(location = 1) in vec2 uv;
// The draw's queue category and flags, texture descriptor, and a contour shell's colour in four
// half floats.
layout(location = 2) flat in uvec4 material;
// The vertex's normal in the world, zero for a mesh without normals.
layout(location = 3) in vec3 world_normal;
// The first row of the draw's pixel constants in the frame's pixel rows (Scene::NoConstants
// without) and their count, and a contour shell's cut.
layout(location = 4) flat in uvec3 pixel;
// The second texture coordinates, the tangent and binormal as the normal, the vertex's colour.
layout(location = 5) in vec2 uv1;
layout(location = 6) in vec3 world_tangent;
layout(location = 7) in vec3 world_binormal;
layout(location = 8) in vec4 vertex_colour;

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
// A leaf's variant bit Scene::LeafSlide.
const uint LeafSlide = 32u;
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
const uint CutLeafCategory = 0x2au;
const uint CloudCategory = 0x44u;
const uint GStoneCategory = 0x30u;
const uint GStoneBlendCategory = 0x31u;
const uint EnemyCoreCategory = 0x35u;
const uint EnemyCoreBlendCategory = 0x36u;
// G_BG_Occluder's category.
const uint OccluderCategory = 0x3du;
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

bool HasPixelRow(uint row) {
    return pixel.x != 0xffffffffu && row < pixel.y;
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

// A cascade's four taps of the shadow at its coordinates s (Shadow): its
// texture coordinates by its scale and offset, the depth s.z on its layer; around them four
// texels apart by half and one and a half texels, a pattern that moves with each pixel's parity.
float CascadeTaps(float layer, vec4 s) {
    const uint c = uint(layer);
    if (((frame.cascades_with_casters >> c) & 1u) == 0u) {
        return 1.0;
    }
    const vec4 crop = frame.cascade_texture[c];
    const vec2 at = s.xy * crop.xy + crop.zw;
    const vec2 texel = frame.cascade_texel[c].xy;
    const bvec2 odd = greaterThan(fract(gl_FragCoord.xy * 0.5), vec2(0.35));
    float k = float(odd.x) + float(odd.y);
    k = k > 1.1 ? 0.0 : k;
    const vec2 x = odd.x ? vec2(-0.5, 1.5) : vec2(-1.5, 0.5);
    const vec2 y = vec2(k - 1.5, k + 0.5);
    float lit = 0.0;
    for (int i = 0; i < 4; i++) {
        const vec2 offset = vec2(x[i & 1], y[i >> 1]) * texel;
        lit += texture(shadow_map, vec4(at + offset, layer, s.z));
    }
    return 0.25 * lit;
}

// The light reaching the point, as every material's pixel program looks it up (G_BG_Main_fso,
// G_BG_Leaf_*_fso, G_BG_Vblend_fso, G_CH_Main_2_*_fso) from the coordinates its vertex or geometry
// program makes: the world position, moved by the frame's offset times the clip w, through the
// frame's shadow matrix; with four cascades
// (shadow_mode 2) the cascade is picked by the camera's depth in w, z log2(w' y + 1) of w' = (w +
// x) y clamped (the split's x to w), at most 3.5, the next cascade blended in past 0.9 of the
// way; else one tap at the coordinates over w. A cascade no caster drew is lit.
float Shadow(vec3 position) {
    if (frame.cascades == 0u) {
        return 1.0;
    }
    const vec4 s = frame.character_shadow *
                   vec4(position + frame.shadow_offset.xyz / gl_FragCoord.w, 1.0);
    if (frame.shadow_mode != 2u) {
        if ((frame.cascades_with_casters & 1u) == 0u) {
            return 1.0;
        }
        return texture(shadow_map, vec4(s.xy / s.w, 0.0, s.z / s.w));
    }
    const vec4 split = frame.shadow_split;
    const float near = clamp((s.w + split.x) * split.y, 0.0, 1.0);
    const float f = min(split.z * log2(near * split.w + 1.0), 3.5);
    // The layer stays a float: NVIDIA's driver folds float(uint(f)) to f, rounding past .5 up.
    const float layer = floor(f);
    float lit = CascadeTaps(layer, s);
    const float past = fract(f);
    if (past > 0.9) {
        const float t = clamp((past - 0.9) * 9.9999, 0.0, 1.0);
        lit += t * t * (3.0 - 2.0 * t) * (CascadeTaps(layer + 1.0, s) - lit);
    }
    return lit;
}

// The point lights G_BG_Main_PL_fso adds to the fill light: as many as the material's row 4.x
// names, by the indices of its row 5, cycling through the four; each fades by w / (w + 9 (d - 1))
// squared, less 0.01, with d the distance (at least 1) and w its range, and lights by the facing
// toward it. The lights' positions are relative to the eye, as G_BG_Main_vso's position output
// (the world position less the eye) is. An index past the frame's lights reads nothing, as the
// PS4's buffer loads do.
vec4 PointLights(vec3 normal, uint count_row, bool facing) {
    vec4 sum = vec4(0.0);
    const uint first = frame.point_lights.x;
    const uint lights = frame.point_lights.y;
    if (lights == 0u) {
        return sum;
    }
    const int count = floatBitsToInt(PixelRow(count_row, vec4(0.0)).x);
    const ivec4 indices = floatBitsToInt(PixelRow(count_row + 1u, vec4(0.0)));
    // The game's buffer holds at most 33 lights.
    for (int i = 0; i < min(count, 33); i++) {
        const uint index = uint(indices[i & 3]);
        if (index >= lights) {
            continue;
        }
        const vec4 position = pixel_rows.rows[first + index * 2u];
        const vec4 colour = pixel_rows.rows[first + index * 2u + 1u];
        const vec3 to_light = position.xyz - (world_position - frame.eye.xyz);
        const float d = max(length(to_light), 1.0);
        const float fade = position.w / (position.w + 9.0 * (d - 1.0));
        const float lit = max(fade * fade - 0.01, 0.0);
        sum += colour * lit * (facing ? max(dot(normal, normalize(to_light)), 0.0) : 1.0);
    }
    return sum;
}

// The reflection texture (Scene::ReflectionRows, the last of the draw's rows) at the mesh's
// coordinates moved by those rows.
vec4 Reflection() {
    const uint row = pixel.y - 3u;
    const vec4 r0 = PixelRow(row, vec4(0.0));
    const vec4 r1 = PixelRow(row + 1u, vec4(0.0));
    const uint descriptor = floatBitsToUint(PixelRow(row + 2u, vec4(0.0)).x);
    const vec2 at = (uv.x + r1.z) * r0.xy + (uv.y + r1.w) * r0.zw + r1.xy;
    return texture(sampler2D(textures[nonuniformEXT(descriptor)], linear_sampler), at);
}

// A character's colour (G_CH_Main_2_fso) from its texture's: a toon coordinate from the facing
// and the sun's light picks between the material's three colours, each weighted by its shadow
// weight brought to 1 by the sun. With the point lights (G_CH_Main_2_PL_fso) their colour sum
// halves into the first colour and their fourth sum joins the sun's light; with a reflection
// (ReflectionM, ReflectionA) the second texture, weighted as the others, is mixed in or added by
// the material's mask times the texture's alpha.
vec3 Toon(vec4 texel, vec3 normal, float facing, vec3 position, uint flags) {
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
    const float lit = sun_weight != 0.0 ? sun_weight * Shadow(position) : 0.0;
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
// its alpha (all G_EN_Core_Blend_fso adds before its alpha). The game looks the shadow up with
// one tap per cascade; this takes the shared lookup.
vec3 EnemyCore(vec4 texel, bool highlighted) {
    const vec4 m0 = PixelRow(0u, vec4(0.0));
    const vec3 normal = normalize(world_normal);
    const vec3 view = normalize(frame.eye.xyz - world_position);
    const uint ramp_index = material.z;
    const ivec2 size =
        textureSize(sampler2D(textures[nonuniformEXT(ramp_index)], linear_sampler), 0);
    const float edge = 0.5 / float(size.x);
    // Mip 0: the shared sampler repeats, so a filter footprint where u clamps at 1 would wrap to
    // the ramp's bright start (dotted rings on the nevi heads).
    const vec3 ramp = textureLod(sampler2D(textures[nonuniformEXT(ramp_index)], linear_sampler),
                                 vec2(clamp(min(1.0, m0.x * (1.0 - dot(normal, view))), edge,
                                            1.0 - edge),
                                      0.5 / float(size.y)),
                                 0.0)
                          .rgb;
    const vec3 mixed = mix(m0.y * ramp, texel.rgb, texel.a);
    if (!highlighted) {
        return mixed;
    }
    const vec3 from_sun = frame.light[5].xyz;
    const vec3 mirrored = from_sun - normal * (2.0 * dot(normal, from_sun));
    const float towards = max(dot(mirrored, view), 0.0);
    const float highlight = m0.z * (towards > 0.0 ? pow(towards, m0.w) : 0.0);
    return mixed + frame.light[4].rgb * (highlight * Shadow(world_position));
}

// x clamped to 0 to 1 as the game's clamp takes it, then eased in and out.
float Ease(float x) {
    x = clamp(x, 0.0, 1.0);
    return x * x * (3.0 - 2.0 * x);
}

// The Dither programs' cut: a material fading out (fade.x under 1) keeps the pixels the frame's
// pattern, repeated over the screen by the light's ninth row, lets through.
bool DitheredOut(vec4 fade) {
    const float pattern =
        texture(sampler2D(textures[nonuniformEXT(frame.dither.x)], linear_sampler),
                gl_FragCoord.xy * frame.light[8].xy)
            .r;
    return fade.x < 1.0 && (fade.x < pattern ? fade.y : fade.z) <= 0.0;
}

// G_BG_GStone_fso: rows 0 to 3 its material (m0: the normal map's strength, the highlight's
// strength and power, the ramp's reach; m1: where the ramp fades in, its scale, the copy's push,
// where the copy fades in; m2.x the copy's scale; m3 the dither cut), then the view's turn
// (Scene::GStoneViewRows). The ramp is the draw's texture, the normal map contour colour's second
// word. shortcut: the game draws no stone in a frame after one without a copy of the scene; this
// draws them with the copy it holds (black before the first), one frame at most. Alpha is the
// facing. The blended stones (0x31, G_BG_GStone_Blend_fso) draw the ramp's term alone, times m2.y,
// which is their alpha.
vec4 GStone(bool blended) {
    const vec4 m0 = PixelRow(0u, vec4(0.0));
    const vec4 m1 = PixelRow(1u, vec4(0.0));
    const vec4 m2 = PixelRow(2u, vec4(0.0));
    if (DitheredOut(PixelRow(3u, vec4(1.0)))) {
        discard;
    }
    const vec2 lean =
        2.0 * texture(sampler2D(textures[nonuniformEXT(material.w)], linear_sampler), uv).xy -
        1.0;
    const vec3 normal = normalize(world_normal + m0.x * (lean.x * world_tangent +
                                                         lean.y * world_binormal));
    const vec3 view = normalize(world_position - frame.eye.xyz);
    const float facing = max(-dot(normal, view), 0.0);
    const uint row = pixel.y - 3u;
    const vec3 turned = world_normal.x * PixelRow(row, vec4(0.0)).xyz +
                        world_normal.y * PixelRow(row + 1u, vec4(0.0)).xyz +
                        world_normal.z * PixelRow(row + 2u, vec4(0.0)).xyz;
    // The ramp's first row, clamped as the enemies' is (enemy.frag).
    const ivec2 size =
        textureSize(sampler2D(textures[nonuniformEXT(material.y)], linear_sampler), 0);
    const float edge = 0.5 / float(size.x);
    const vec3 ramp = textureLod(sampler2D(textures[nonuniformEXT(material.y)], linear_sampler),
                                 vec2(clamp(min(1.0, m0.w * (1.0 - facing)), edge, 1.0 - edge),
                                      0.5 / float(size.y)),
                                 0.0)
                          .rgb;
    const vec3 lit = ramp * Ease((facing - m1.x) / (1.0 - m1.x)) * m1.y;
    if (blended) {
        return vec4(lit * m2.y, m2.y);
    }
    // The game divides by its 1920 by 1080 target; the copy is half the scene's size.
    const vec2 scene_size = vec2(2 * textureSize(sampler2D(scene_copy, linear_sampler), 0));
    const vec2 at = gl_FragCoord.xy / scene_size + m1.z * (turned.xy + m0.x * lean);
    const vec3 copy = min(textureLod(sampler2D(scene_copy, linear_sampler), at, 0.0).rgb, 10.0);
    const vec3 from_sun = frame.light[5].xyz;
    const vec3 mirrored = from_sun - normal * (2.0 * dot(normal, from_sun));
    const float towards = max(dot(mirrored, view), 0.0);
    return vec4(lit + copy * Ease((1.0 - facing - m1.w) / (1.0 - m1.w)) * m2.x +
                    frame.light[4].rgb * m0.y * (towards > 0.0 ? pow(towards, m0.z) : 0.0),
                facing);
}

void main() {
    const uint flags = material.x;
    // The back faces the game's pass culls (Scene::DrawCull).
    if ((flags & DrawCull) != 0u && !gl_FrontFacing) {
        discard;
    }
    const uint texture_index = material.y;
    const uint category = flags & CategoryBits;
    // An occluder (G_BG_Occluder_fso): a constant, which its pipeline keeps out of the colour.
    if (category == OccluderCategory) {
        colour = vec4(0.0, 1.0, 0.0, 0.3);
        character = 0.0;
        return;
    }
    // A glow's texture coordinates through its transform (Scene::GlowRows).
    const vec2 at = (flags & DrawTransform) != 0u
                        ? uv.x * PixelRow(1u, vec4(0.0)).xy + uv.y * PixelRow(2u, vec4(0.0)).xy +
                              PixelRow(3u, vec4(0.0)).xy
                        : uv;
    const vec4 base =
        texture(sampler2D(textures[nonuniformEXT(texture_index)], linear_sampler), at);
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
            // A ShadowCast leaf's at the point its vertex program slid out of its box.
            const bool slid = ((flags >> DrawVariantShift) & LeafSlide) != 0u;
            light += frame.light[4].rgb * Shadow(slid ? vertex_colour.xyz : world_position);
        }
        colour = vec4(base.rgb * m0.rgb * light, 1.0);
        character = 0.0;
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
        const float shade = m1.x + Shadow(world_position) * (1.0 - m1.x);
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
            texture(sampler2D(textures[nonuniformEXT(texture_index)], linear_sampler), uv * m0.w)
                .rgb;
        const vec3 normal = normalize(world_normal);
        const vec3 view = normalize(world_position - frame.eye.xyz);
        const float facing = max(-dot(normal, view), 0.0);
        const float toward = max(-dot(normal, frame.light[5].xyz), 0.0);
        const float lit = toward > 0.0 ? Shadow(world_position) : 1.0;
        colour = vec4(texel * m0.rgb *
                          (frame.light[3].rgb + frame.light[2].rgb * facing +
                           frame.light[4].rgb * (toward * lit)),
                      facing);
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
        character = 0.0;
        return;
    }
    const bool opaque = (flags & DrawOpaque) != 0u;
    // G_BG_Main's programs cut nothing but the PT ones, under the material's own alpha (its second
    // row's w).
    const bool main_material = category == MainCategory || category == PointLitCategory ||
                               category == CutCategory || category == BlendCategory;
    const bool vblend = category == VblendCategory;
    const bool mblend = category == MblendCategory;
    const uint variant =
        main_material || vblend || mblend || opaque ? (flags >> DrawVariantShift) & 0xffu : 0u;
    // A PT character's programs (G_CH_Main_2_*PT_fso) cut under its cut (Scene::Draw), by the
    // texture's alpha times row 5's w; the other characters' cut is 0.
    if (main_material ? category == CutCategory && base.a < PixelRow(1u, vec4(0.0)).w
        : opaque      ? base.a * PixelRow(5u, vec4(1.0)).w < uintBitsToFloat(pixel.z)
                      : !vblend && !mblend && base.a < 0.5) {
        discard;
    }
    // The Dither programs fade by the fourth row.
    if ((variant & VariantDither) != 0u && DitheredOut(PixelRow(3u, vec4(1.0)))) {
        discard;
    }
    // The side of the surface the camera sees: the face's normal turned to the eye, and the
    // vertex's normal turned with it, as the game turns the normal of a back face.
    const vec3 to_eye = frame.eye.xyz - world_position;
    vec3 face = normalize(cross(dFdx(world_position), dFdy(world_position)));
    if (dot(face, to_eye) < 0.0) {
        face = -face;
    }
    vec3 normal = face;
    if (dot(world_normal, world_normal) > 1e-8) {
        normal = normalize(world_normal);
        if (dot(normal, face) < 0.0) {
            normal = -normal;
        }
    }
    // The Normal programs of G_BG_Main and of the characters (G_CH_Main_2_Normal_*): the normal
    // map's two channels, from -1 to 1 times the material's scale (G_BG_Main's row 1 z, a
    // character's row 4 x), lean the normal along the binormal and the tangent.
    if ((main_material || opaque) && (variant & VariantNormal) != 0u && material.w != 0u) {
        const vec2 lean =
            (2.0 * texture(sampler2D(textures[nonuniformEXT(material.w)], linear_sampler), at).xy -
             1.0) *
            (opaque ? PixelRow(4u, vec4(0.0)).x : PixelRow(1u, vec4(0.0)).z);
        normal = normalize(normal + lean.x * world_binormal + lean.y * world_tangent);
    }
    const float facing = max(dot(normal, normalize(to_eye)), 0.0);
    const vec3 surface = texture_index == 0u
                             ? mix(vec3(0.8), CategoryColour(flags & CategoryBits), 0.35)
                             : base.rgb;
    // A character with its material's constants (9 rows or more).
    if (opaque && HasPixelRow(8u)) {
        colour = vec4(Toon(vec4(surface, base.a), normal, facing, vertex_colour.xyz, flags), 0.0);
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
    if (category == PointLitCategory ||
        (by_category && (category == CutCategory || category == BlendCategory)) ||
        (vblend && (variant & VblendLights) != 0u) || (mblend && (variant & MblendLights) != 0u)) {
        light += PointLights(normal, 4u, true).rgb;
    }
    // G_BG_Vblend: the second texture, at the second coordinates, times the material's second
    // colour, mixed to the first by the vertex's red; each has its highlight's power and
    // strength (the material's third row), the strength from its specular map's green in the
    // Specular and SubSpecular programs.
    const float mixed = vertex_colour.r;
    vec3 tinted = surface * (opaque ? vec3(1.0) : PixelRow(0u, vec4(1.0)).rgb);
    if (vblend) {
        const vec3 second =
            texture(sampler2D(textures[nonuniformEXT(material.z)], linear_sampler), uv1).rgb;
        tinted = mix(second * PixelRow(1u, vec4(1.0)).rgb,
                     base.rgb * PixelRow(0u, vec4(1.0)).rgb, mixed);
    }
    // G_BG_Mblend: the second texture times the material's second colour, mixed in by the green
    // of the mask at the second coordinates.
    const float mask =
        mblend ? texture(sampler2D(textures[nonuniformEXT(material.w)], linear_sampler), uv1).g
               : 0.0;
    if (mblend) {
        const vec3 second =
            texture(sampler2D(textures[nonuniformEXT(material.z)], linear_sampler), at).rgb;
        tinted = mix(base.rgb * PixelRow(0u, vec4(1.0)).rgb, second * PixelRow(1u, vec4(1.0)).rgb,
                     mask);
    }
    vec3 highlight = vec3(0.0);
    if (floatBitsToUint(PixelRow(4u, vec4(0.0)).y) != 0u) {
        const vec4 fade = frame.light[1];
        float lit = fade.z;
        if (!(by_category && category == MainCategory)) {
            const float depth = clamp(dot(frame.light[0].xyz, -to_eye), fade.x, fade.y);
            const float shadow = Shadow(world_position);
            lit = 0.2 * (fade.z * depth - fade.w + shadow * (fade.y - depth));
        }
        const vec3 sun = frame.light[4].rgb * lit;
        const vec3 from_sun = frame.light[5].xyz;
        light += sun * max(-dot(normal, from_sun), 0.0);
        // The Specular programs: the sun mirrored in the surface, towards the eye, to the
        // material's power, by its strength and the specular map's green.
        const vec3 mirrored = from_sun - normal * (2.0 * dot(normal, from_sun));
        const float towards = max(dot(mirrored, normalize(to_eye)), 0.0);
        if (vblend) {
            const vec4 m2 = PixelRow(2u, vec4(0.0));
            const float first_strength =
                (variant & VblendSpecular) != 0u
                    ? texture(sampler2D(textures[nonuniformEXT(material.w)], linear_sampler), at).g
                    : m2.z;
            const float second_strength =
                (variant & VblendSubSpecular) != 0u
                    ? texture(sampler2D(textures[nonuniformEXT(pixel.z)], linear_sampler), at).g
                    : m2.w;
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
                m3.z * texture(sampler2D(textures[nonuniformEXT(maps.x)], linear_sampler), at).g;
            const float second_strength =
                m3.w * texture(sampler2D(textures[nonuniformEXT(maps.y)], linear_sampler), at).g;
            const vec2 powers =
                towards > 0.0 ? vec2(pow(towards, m3.x), pow(towards, m3.y)) : vec2(0.0);
            highlight =
                sun * mix(first_strength * powers.x, second_strength * powers.y, mask);
        } else if ((variant & VariantSpecular) != 0u) {
            const vec4 m1 = PixelRow(1u, vec4(0.0));
            const float gloss =
                texture(sampler2D(textures[nonuniformEXT(material.z)], linear_sampler), at).g;
            highlight = sun * (m1.y * gloss * (towards > 0.0 ? pow(towards, m1.x) : 0.0));
        }
    }
    colour = vec4(highlight + tinted * light, opaque ? 0.0 : facing);
    // The Blend programs: the colour times the material's alpha (its third row's w), which is
    // the alpha.
    if (category == BlendCategory) {
        const float alpha = PixelRow(2u, vec4(1.0)).w;
        colour = vec4(colour.rgb * alpha, alpha);
    }
    character = !opaque ? 0.0 : (variant & VariantOwnStencil) != 0u ? 1.0 : CharacterMask;
}
