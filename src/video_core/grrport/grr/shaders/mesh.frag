// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_EXT_nonuniform_qualifier : require

// Meshes with their texture, cut where its alpha is under one half unless the draw is opaque, lit
// by the game's light from the face normal and shadowed by the cascade that holds the point. A
// draw without a texture samples descriptor 0, white, and shows the tint of its queue category. A
// contour shell draws its back faces in its colour where its texture's alpha reaches its cut.

layout(set = 0, binding = 0) uniform texture2D textures[];
layout(set = 0, binding = 1) uniform sampler linear_sampler;

// The frame's constants (Scene::FrameConstants): matrices in the game's order, rows as columns.
layout(set = 1, binding = 0, std140) uniform Frame {
    mat4 cascade_view_proj[4];
    vec4 light_direction;
    vec4 eye;
    uint cascades;
    uint cascades_with_casters;
} frame;
layout(set = 1, binding = 1) uniform sampler2DArrayShadow shadow_map;

layout(location = 0) in vec3 world_position;
layout(location = 1) in vec2 uv;
// The draw's queue category and flags, texture descriptor, and a contour shell's colour (RGBA8) and
// cut.
layout(location = 2) flat in uvec4 material;

// Scene::CategoryBits, Scene::DrawContour and Scene::DrawOpaque.
const uint CategoryBits = 0xffu;
const uint DrawContour = 0x80000000u;
const uint DrawOpaque = 0x40000000u;

layout(location = 0) out vec4 colour;

const float ShadowTexel = 1.0 / 2048.0;
const float ShadowBias = 0.0015;

vec3 CategoryColour(uint category) {
    const float hue = fract(float(category) * 0.618034);
    return clamp(abs(fract(hue + vec3(0.0, 2.0 / 3.0, 1.0 / 3.0)) * 6.0 - 3.0) - 1.0, 0.0, 1.0);
}

// The light reaching the point: 1 when no cascade holds it or the one that does has no casters,
// else the share of four depth comparisons around it that find no caster nearer the light.
float Shadow(vec3 position) {
    for (uint c = 0u; c < frame.cascades; c++) {
        const vec4 clip = frame.cascade_view_proj[c] * vec4(position, 1.0);
        const vec3 ndc = clip.xyz / clip.w;
        if (any(greaterThan(abs(ndc.xy), vec2(0.98))) || abs(ndc.z) > 1.0) {
            continue;
        }
        if (((frame.cascades_with_casters >> c) & 1u) == 0u) {
            return 1.0;
        }
        // The cascades are drawn with a viewport of negative height, as the scene is.
        const vec2 texel = vec2(0.5 + 0.5 * ndc.x, 0.5 - 0.5 * ndc.y);
        const float depth = (ndc.z + 1.0) * 0.5 - ShadowBias;
        float lit = 0.0;
        for (int i = 0; i < 4; i++) {
            const vec2 offset = (vec2(i & 1, i >> 1) - 0.5) * ShadowTexel;
            lit += texture(shadow_map, vec4(texel + offset, float(c), depth));
        }
        return lit * 0.25;
    }
    return 1.0;
}

void main() {
    const uint flags = material.x;
    const uint texture_index = material.y;
    const vec4 base =
        texture(sampler2D(textures[nonuniformEXT(texture_index)], linear_sampler), uv);
    if ((flags & DrawContour) != 0u) {
        if (gl_FrontFacing || base.a < uintBitsToFloat(material.w)) {
            discard;
        }
        colour = vec4(unpackUnorm4x8(material.z).rgb, 1.0);
        return;
    }
    if (base.a < 0.5 && (flags & DrawOpaque) == 0u) {
        discard;
    }
    const vec3 tint = texture_index == 0u
                          ? mix(vec3(0.8), CategoryColour(flags & CategoryBits), 0.35)
                          : vec3(1.0);
    vec3 normal = normalize(cross(dFdx(world_position), dFdy(world_position)));
    if (dot(normal, frame.eye.xyz - world_position) < 0.0) {
        normal = -normal;
    }
    const vec3 to_light =
        frame.cascades != 0u ? -frame.light_direction.xyz : normalize(vec3(0.4, 1.0, 0.3));
    const float lambert = max(dot(normal, to_light), 0.0);
    const float shadow = lambert > 0.0 ? Shadow(world_position) : 1.0;
    colour = vec4(base.rgb * tint * (0.35 + 0.65 * lambert * shadow), 1.0);
}
