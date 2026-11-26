// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_EXT_nonuniform_qualifier : require

// The game's effect material's pixel programs (G_EF_Main_*_Blend0_fso), blended over the scene by
// the item's blend mode: the material's colour times the vertex's colour, times the texture at the
// texture coordinates through the item's transform (Tex); its alpha faded in by how squarely the
// surface faces the eye, an ease of |n . v| from the fresnel's low border to its high one
// (Fresnel), or stepped to 1 at the alpha reference and 0 under it (AS); the pixel discarded where
// that alpha is 0, or under the reference with the step (Discard); the colour times the colour
// scale and the alpha.

layout(set = 0, binding = 0) uniform texture2D textures[];
layout(set = 0, binding = 1) uniform sampler linear_sampler;
// The pixel constants of the frame's items (Scene::PixelOffset).
layout(set = 1, binding = 3, std430) readonly buffer PixelRows {
    vec4 rows[];
} pixel_rows;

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

// v scaled to length 1, or 0 for 0, as the game's v_rsq_clamp_f32 makes it.
vec3 Unit(vec3 v) {
    return v * inversesqrt(max(dot(v, v), 1e-37));
}

void main() {
    const uint programs = material.x;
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
        const vec3 v = Unit(pixel_rows.rows[first + 5u].yzw - mesh_position);
        float t = (abs(dot(Unit(mesh_normal), v)) - constants.y) / (constants.z - constants.y);
        // Clamped as the game's clamp takes it, NaN to 0.
        t = t > 0.0 ? min(t, 1.0) : 0.0;
        alpha *= t * t * (3.0 - 2.0 * t);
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
