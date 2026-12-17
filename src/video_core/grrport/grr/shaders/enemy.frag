// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_EXT_nonuniform_qualifier : require

// The enemies' pixel programs (G_EN_Main_fso, G_EN_Main_Blend_fso): the material's ramp texture
// along its first row, further in the less squarely the surface faces the eye, by the material's
// scale. The opaque program's alpha is how squarely it faces, the ink contours' signal; the Blend
// program's colour is times the item's alpha, which is its alpha. A contour shell's
// (G_CH_Contour_fso, the enemies' too; Scene::DrawContour): its colour times its alpha, alpha 0.

layout(set = 0, binding = 1) uniform sampler linear_sampler;
layout(set = 0, binding = 2) uniform texture2D textures[];
// The pixel constants of the frame's items (Scene::PixelOffset), an enemy's as Scene::EnemyRows.
layout(set = 1, binding = 3, std430) readonly buffer PixelRows {
    vec4 rows[];
} pixel_rows;

layout(location = 0) in vec3 to_eye;
layout(location = 1) in vec3 normal;
// The draw's flags, texture descriptor and first pixel row.
layout(location = 2) flat in uvec3 material;

layout(location = 0) out vec4 colour;
// The scene's mask: the mark of an enemy of category 0x26, which the game draws with stencil 2 and
// the enemies' veins test; category 0x24's draw without stencil.
layout(location = 1) out float mask;

// Scene::DrawBlend and Scene::EnemyMask.
const uint DrawBlend = 1u << 19;
const float EnemyMask = 0.25;
const uint MarkedCategory = 0x26u;
const uint DrawContour = 0x80000000u;

// v scaled to length 1, or 0 for 0, as the game's v_rsq_clamp_f32 makes it.
vec3 Unit(vec3 v) {
    return v * inversesqrt(max(dot(v, v), 1e-37));
}

void main() {
    const vec4 scale = pixel_rows.rows[material.z];
    if ((material.x & DrawContour) != 0u) {
        colour = vec4(scale.rgb * scale.a, 0.0);
        mask = 0.0;
        return;
    }
    const float facing = dot(Unit(to_eye), Unit(normal));
    // The ramp's first row between its end texels' centres at mip 0, as a sampler that clamps reads
    // it (the shared sampler repeats: a wider footprint would wrap to the ramp's other end).
    const ivec2 size =
        textureSize(sampler2D(textures[nonuniformEXT(material.y)], linear_sampler), 0);
    const float edge = 0.5 / float(size.x);
    const vec2 at = vec2(clamp(min(scale.x * (1.0 - facing), 1.0), edge, 1.0 - edge),
                         0.5 / float(size.y));
    const vec3 ramp =
        textureLod(sampler2D(textures[nonuniformEXT(material.y)], linear_sampler), at, 0.0).rgb;
    colour = (material.x & DrawBlend) != 0u ? vec4(ramp * scale.y, scale.y) : vec4(ramp, facing);
    mask = (material.x & 0xffu) == MarkedCategory ? EnemyMask : 0.0;
}
