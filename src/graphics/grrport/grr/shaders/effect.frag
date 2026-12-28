// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require

// Kat's veins (G_CH_Vein_fso, DrawVein; rows as Scene::VeinRows): where the scene's mask holds
// Kat's mark (an enemy's veins: an enemy's), the texture's colour at the second
// coordinates times the colour scale and the texture's alpha at the mesh's coordinates; alpha 1.
// The smoke effect's (G_EF_Smoke_*_Blend0_fso, DrawSmoke; rows as Scene::SmokeRows): the texture
// at the first coordinates, offset by the normal map's xy (2 n - 1) times its strength (Normal),
// times the colour; its alpha faded as G_EF_Main's (Fresnel); where that alpha lies within a band
// of the line's, the line's colour (Line); the alpha stepped at the reference (AS); the colour
// times the colour scale and the alpha.
// A distortion item's (G_EF_Distortion_fso, DrawDistortion; rows as Scene::DistortionRows): the
// scene's half-size copy at the pixel, pushed once and twice by its distortion map's red and green
// (1 - 2 n, times 16 / 9 and half its strength), the two means' colour times the item's; its
// alpha the map's times the item's.
// A refraction item's (G_EF_Refraction_fso, DrawRefraction; rows as Scene::RefractionRows): the
// copy at the coordinates its vertex program made, times the item's colour, whose alpha is its
// alpha.
// The game's effect material's pixel programs (G_EF_Main_*_Blend0_fso), blended over the scene by
// the item's blend mode: the material's colour times the vertex's colour, times the texture at the
// texture coordinates through the item's transform (Tex); its alpha faded in by how squarely the
// surface faces the eye, an ease of |n . v| from the fresnel's low border to its high one
// (Fresnel), or stepped to 1 at the alpha reference and 0 under it (AS); the pixel discarded where
// that alpha is 0, or under the reference with the step (Discard); the colour times the colour
// scale and the alpha.

#include "textures.glsl"
// The pixel constants of the frame's items (Scene::PixelOffset).
layout(set = 1, binding = 3, std430) readonly buffer PixelRows {
    vec4 rows[];
} pixel_rows;
// The scene's mask: 1 where Kat drew, 0.75 another character, 0.25 an enemy (Scene::OwnStencil).
layout(set = 1, binding = 4) uniform texture2D scene_mask;
// The scene's colour at half its size, as the frame's copy left it, or for the first distortion
// items the scene of the frame before itself, as large as the mask.
layout(set = 1, binding = 5) uniform texture2D scene_copy;
#define WHOLE                                                                                      \
    (textureSize(sampler2D(scene_copy, samplers[0]), 0) ==                                         \
     textureSize(sampler2D(scene_mask, samplers[0]), 0))
#include "scene_copy.glsl"

layout(location = 0) in vec3 mesh_position;
layout(location = 1) in vec2 uv;
// The draw's programs and flags, texture descriptor and first pixel row, and a corner's alpha.
layout(location = 2) flat in uvec4 material;
layout(location = 3) in vec3 mesh_normal;
layout(location = 4) in vec4 colour;

#ifdef HALF
#include "half_target.glsl"
vec4 target;
#else
layout(location = 0) out vec4 target;
#endif

// The pixel program's bits in the programs' byte (Scene::DrawEffect).
const uint Tex = 2u;
const uint Fresnel = 4u;
const uint AlphaStep = 8u;
const uint Discard = 16u;
// The depth modes that write the depth, 6 and 7, have both these bits (WritesDepth).
const uint DepthWritten = 192u;
// Scene::DrawSmoke and the smoke's bits.
const uint Smoke = 1u << 21;
const uint SmokeNormal = 2u;
const uint SmokeFresnel = 4u;
const uint SmokeAlphaStep = 8u;
const uint SmokeLine = 16u;
// Scene::DrawVein and Scene::DrawDistortion.
const uint Vein = 1u << 20;
const uint Distortion = 1u << 18;
// Scene::DrawRefraction.
const uint Refraction = 1u << 17;

// v scaled to length 1, or 0 for 0, as the game's v_rsq_clamp_f32 makes it.
vec3 Unit(vec3 v) {
    return v * inversesqrt(max(dot(v, v), 1e-37));
}

// The vertices' colour, with the alpha that the steps compare: where it is the same at a triangle's
// corners the game's GPU gives just that at each pixel, others may miss it by a rounding.
vec4 VertexColour() {
    const float corner = uintBitsToFloat(material.w);
    return vec4(colour.rgb, abs(colour.a - corner) < 1e-5 ? corner : colour.a);
}

float Fade(vec4 eye_row, float low, float high) {
    const vec3 v = Unit(eye_row.yzw - mesh_position);
    float t = (abs(dot(Unit(mesh_normal), v)) - low) / (high - low);
    // Clamped as the game's clamp takes it, NaN to 0.
    t = t > 0.0 ? min(t, 1.0) : 0.0;
    return t * t * (3.0 - 2.0 * t);
}

// With alpha 0 every blend leaves the scene as it is, and a pixel dropped costs no blending. One
// that writes the depth stays. main drops it, where the items' branches have met again: AMD's
// compiler for Vega lets a pixel dropped inside a branch run the other one too, where the smoke
// would read its normal map's descriptor from another item's rows, and the GPU hangs.
bool empty = false;
void DropEmpty(uint programs, float alpha) {
    empty = alpha == 0.0 && (programs & DepthWritten) != DepthWritten;
}

void DrawSmoke(uint programs, uint first) {
    const vec4 constants = pixel_rows.rows[first];
    const vec4 lines = pixel_rows.rows[first + 1u];
    const vec4 line_colour = pixel_rows.rows[first + 2u];
    vec2 at = uv.x * pixel_rows.rows[first + 3u].xy + uv.y * pixel_rows.rows[first + 4u].xy +
              pixel_rows.rows[first + 5u].xy;
    const vec4 eye_row = pixel_rows.rows[first + 7u];
    if ((programs & SmokeNormal) != 0u) {
        const vec2 normal_at = uv.x * pixel_rows.rows[first + 8u].xy +
                               uv.y * pixel_rows.rows[first + 9u].xy +
                               pixel_rows.rows[first + 10u].xy;
        const uint normal_map = floatBitsToUint(eye_row.x);
        const vec2 n =
            texture(Map(normal_map), normal_at).xy;
        at += constants.x * (n * 2.0 - 1.0);
    }
    const vec4 texel = texture(Map(material.y), at);
    const vec4 c = pixel_rows.rows[first + 6u] * VertexColour();
    vec3 rgb = texel.rgb * c.rgb;
    float alpha = texel.a * c.a;
    if ((programs & SmokeFresnel) != 0u) {
        alpha *= Fade(eye_row, constants.z, constants.w);
    }
    if ((programs & SmokeLine) != 0u &&
        (abs(alpha - lines.x) < lines.y || abs(alpha - lines.z) < lines.w)) {
        rgb = line_colour.rgb;
    }
    if ((programs & SmokeAlphaStep) != 0u) {
        alpha = constants.y <= alpha ? 1.0 : 0.0;
    }
    target = vec4(rgb * line_colour.w * alpha, alpha);
    DropEmpty(programs, alpha);
}

// Kat's veins show where the mask marks her own stencil reference (the game's 0x81). An enemy's
// veins (category 0x38 in the flags' low bits) show where the mask marks an enemy (enemy.frag's
// EnemyMask, 0.25, the game's stencil 2).
void DrawVein(uint first, bool enemy) {
    const vec4 u_row = pixel_rows.rows[first + 1u];
    const vec4 v_row = pixel_rows.rows[first + 2u];
    const vec2 at = vec2(dot(u_row.xyw, vec3(uv, 1.0)), dot(v_row.xyw, vec3(uv, 1.0)));
    const vec3 rgb =
        texture(Map(material.y), at).rgb;
    const float alpha =
        texture(Map(material.y), uv).a;
    // After the reads, which take their mip from the pixel's neighbours.
    const float mask =
        texelFetch(sampler2D(scene_mask, samplers[0]), ivec2(gl_FragCoord.xy), 0).r;
    if (enemy ? abs(mask - 0.25) > 0.125 : mask <= 0.875) {
        discard;
    }
    target = vec4(rgb * pixel_rows.rows[first].rgb * alpha, 1.0);
}

// A push at place, a share of the screen, that goes as far across for as far down as on the game's
// 16:9 one. The mask is the scene's size.
vec2 Pushed(vec2 place, vec2 push) {
    const vec2 size = vec2(textureSize(sampler2D(scene_mask, samplers[0]), 0));
    return place + push * vec2((16.0 / 9.0) * size.y / size.x, 1.0);
}

void DrawDistortion(uint first) {
    const vec4 u_row = pixel_rows.rows[first + 1u];
    const vec4 v_row = pixel_rows.rows[first + 2u];
    const vec2 at = vec2(dot(u_row.xyw, vec3(uv, 1.0)), dot(v_row.xyw, vec3(uv, 1.0)));
    const vec4 map = texture(Map(material.y), at);
    const vec2 push = 0.5 * pixel_rows.rows[first].x * (16.0 / 9.0) * (1.0 - 2.0 * map.rg);
    // The game divides by its 1920 by 1080 target.
    const vec2 place = gl_FragCoord.xy / vec2(textureSize(sampler2D(scene_mask, samplers[0]), 0));
    const vec2 once = Pushed(place, push);
    const vec4 c = pixel_rows.rows[first + 3u] * colour;
    target = vec4(0.5 * (Copy(once) + Copy(Pushed(once, push))) * c.rgb, map.a * c.a);
}

void DrawItem() {
    const uint programs = material.x;
    if ((programs & Distortion) != 0u) {
        DrawDistortion(material.z);
        return;
    }
    if ((programs & Refraction) != 0u) {
        const vec4 c = pixel_rows.rows[material.z + 4u] * colour;
        // The vertex program's coordinates: the place on the screen, pushed, times 0.999.
        const vec2 place =
            0.999 * gl_FragCoord.xy / vec2(textureSize(sampler2D(scene_mask, samplers[0]), 0));
        target = vec4(Copy(Pushed(place, uv - place)) * c.rgb, c.a);
        return;
    }
    if ((programs & Vein) != 0u) {
        DrawVein(material.z, (programs & 0xffu) == 0x38u);
        return;
    }
    if ((programs & Smoke) != 0u) {
        DrawSmoke(programs, material.z);
        return;
    }
    // Scene::EffectRows: the alpha reference, the fresnel's borders and the colour scale; the
    // texture coordinates' transform, u's row, v's row and the offset; the colour; the eye.
    const uint first = material.z;
    const vec4 constants = pixel_rows.rows[first];
    vec4 c = pixel_rows.rows[first + 4u] * VertexColour();
    if ((programs & Tex) != 0u) {
        const vec2 at = uv.x * pixel_rows.rows[first + 1u].xy +
                        uv.y * pixel_rows.rows[first + 2u].xy + pixel_rows.rows[first + 3u].xy;
        c *= texture(Map(material.y), at);
    }
    float alpha = c.a;
    if ((programs & Fresnel) != 0u) {
        alpha *= Fade(pixel_rows.rows[first + 5u], constants.y, constants.z);
    }
    if ((programs & AlphaStep) != 0u) {
        if ((programs & Discard) != 0u && !(alpha >= constants.x)) {
            discard;
        }
        alpha = constants.x <= alpha ? 1.0 : 0.0;
    } else if ((programs & Discard) != 0u && alpha == 0.0) {
        discard;
    }
    target = vec4(c.rgb * constants.w * alpha, alpha);
    DropEmpty(programs, alpha);
}

void main() {
    DrawItem();
    if (empty) {
        discard;
    }
#ifdef HALF
    WriteHalf(target);
#endif
}
