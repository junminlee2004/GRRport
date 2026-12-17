// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_EXT_nonuniform_qualifier : require

// Kat's veins (G_CH_Vein_fso, DrawVein; rows as Scene::VeinRows): where the scene's mask holds a
// character, the stand-in for the game's stencil test for Kat, the texture's colour at the second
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

layout(set = 0, binding = 2) uniform texture2D textures[];
layout(set = 0, binding = 1) uniform sampler linear_sampler;
// The pixel constants of the frame's items (Scene::PixelOffset).
layout(set = 1, binding = 3, std430) readonly buffer PixelRows {
    vec4 rows[];
} pixel_rows;
// The scene's mask: 1 where a character drew.
layout(set = 1, binding = 4) uniform texture2D scene_mask;
// The scene's colour at half its size, as the frame's copy left it.
layout(set = 1, binding = 5) uniform texture2D scene_copy;

layout(location = 0) in vec3 mesh_position;
layout(location = 1) in vec2 uv;
// The draw's programs and flags, texture descriptor and first pixel row.
layout(location = 2) flat in uvec3 material;
layout(location = 3) in vec3 mesh_normal;
layout(location = 4) in vec4 colour;

layout(location = 0) out vec4 target;

// The pixel program's bits in the programs' byte (Scene::DrawEffect).
const uint Tex = 2u;
const uint Fresnel = 4u;
const uint AlphaStep = 8u;
const uint Discard = 16u;
// Scene::DrawSmoke and the smoke's bits.
const uint Smoke = 1u << 21;
const uint SmokeFresnel = 2u;
const uint SmokeNormal = 4u;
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

float Fade(vec4 eye_row, float low, float high) {
    const vec3 v = Unit(eye_row.yzw - mesh_position);
    float t = (abs(dot(Unit(mesh_normal), v)) - low) / (high - low);
    // Clamped as the game's clamp takes it, NaN to 0.
    t = t > 0.0 ? min(t, 1.0) : 0.0;
    return t * t * (3.0 - 2.0 * t);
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
            texture(sampler2D(textures[nonuniformEXT(normal_map)], linear_sampler), normal_at).xy;
        at += constants.x * (n * 2.0 - 1.0);
    }
    const vec4 texel = texture(sampler2D(textures[nonuniformEXT(material.y)], linear_sampler), at);
    const vec4 c = pixel_rows.rows[first + 6u] * colour;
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
}

// shortcut: any character's pixels stand in for the stencil's Kat (0x81), so veins show on another
// character in front of her; keep the stencil's reference in the mask if one is seen.
// An enemy's veins (category 0x38 in the flags' low bits) show where the mask marks an enemy
// (enemy.frag's EnemyMask, 0.25, the game's stencil 2).
void DrawVein(uint first, bool enemy) {
    const float mask =
        texelFetch(sampler2D(scene_mask, linear_sampler), ivec2(gl_FragCoord.xy), 0).r;
    if (enemy ? abs(mask - 0.25) > 0.125 : mask <= 0.5) {
        discard;
    }
    const vec4 u_row = pixel_rows.rows[first + 1u];
    const vec4 v_row = pixel_rows.rows[first + 2u];
    const vec2 at = vec2(dot(u_row.xyw, vec3(uv, 1.0)), dot(v_row.xyw, vec3(uv, 1.0)));
    const vec3 rgb =
        texture(sampler2D(textures[nonuniformEXT(material.y)], linear_sampler), at).rgb;
    const float alpha =
        texture(sampler2D(textures[nonuniformEXT(material.y)], linear_sampler), uv).a;
    target = vec4(rgb * pixel_rows.rows[first].rgb * alpha, 1.0);
}

// The scene's copy at a place on the screen, the edge's texels past it.
vec3 Copy(vec2 at) {
    const vec2 edge = 0.5 / vec2(textureSize(sampler2D(scene_copy, linear_sampler), 0));
    return textureLod(sampler2D(scene_copy, linear_sampler), clamp(at, edge, 1.0 - edge), 0.0).rgb;
}

void DrawDistortion(uint first) {
    const vec4 u_row = pixel_rows.rows[first + 1u];
    const vec4 v_row = pixel_rows.rows[first + 2u];
    const vec2 at = vec2(dot(u_row.xyw, vec3(uv, 1.0)), dot(v_row.xyw, vec3(uv, 1.0)));
    const vec4 map = texture(sampler2D(textures[nonuniformEXT(material.y)], linear_sampler), at);
    const vec2 push = 0.5 * pixel_rows.rows[first].x * (16.0 / 9.0) * (1.0 - 2.0 * map.rg);
    // The game divides by its 1920 by 1080 target: the mask is the scene's size.
    const vec2 once = gl_FragCoord.xy /
                      vec2(textureSize(sampler2D(scene_mask, linear_sampler), 0)) + push;
    const vec4 c = pixel_rows.rows[first + 3u] * colour;
    target = vec4(0.5 * (Copy(once) + Copy(once + push)) * c.rgb, map.a * c.a);
}

void main() {
    const uint programs = material.x;
    if ((programs & Distortion) != 0u) {
        DrawDistortion(material.z);
        return;
    }
    if ((programs & Refraction) != 0u) {
        const vec4 c = pixel_rows.rows[material.z + 4u] * colour;
        target = vec4(Copy(uv) * c.rgb, c.a);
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
    vec4 c = pixel_rows.rows[first + 4u] * colour;
    if ((programs & Tex) != 0u) {
        const vec2 at = uv.x * pixel_rows.rows[first + 1u].xy +
                        uv.y * pixel_rows.rows[first + 2u].xy + pixel_rows.rows[first + 3u].xy;
        c *= texture(sampler2D(textures[nonuniformEXT(material.y)], linear_sampler), at);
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
}
