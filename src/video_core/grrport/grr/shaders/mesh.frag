// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_EXT_nonuniform_qualifier : require

// Meshes with their texture, cut where its alpha is under one half, lit by one fixed light from
// the face normal. A draw without a texture samples descriptor 0, white, and shows the tint of its
// queue category.

layout(set = 0, binding = 0) uniform texture2D textures[];
layout(set = 0, binding = 1) uniform sampler linear_sampler;

layout(location = 0) in vec3 world_position;
layout(location = 1) in vec2 uv;
layout(location = 2) flat in uvec2 draw_category_texture;

layout(location = 0) out vec4 colour;

vec3 CategoryColour(uint category) {
    const float hue = fract(float(category) * 0.618034);
    return clamp(abs(fract(hue + vec3(0.0, 2.0 / 3.0, 1.0 / 3.0)) * 6.0 - 3.0) - 1.0, 0.0, 1.0);
}

void main() {
    const uint texture_index = draw_category_texture.y;
    const vec4 base =
        texture(sampler2D(textures[nonuniformEXT(texture_index)], linear_sampler), uv);
    if (base.a < 0.5) {
        discard;
    }
    const vec3 tint = texture_index == 0u
                          ? mix(vec3(0.8), CategoryColour(draw_category_texture.x), 0.35)
                          : vec3(1.0);
    const vec3 normal = normalize(cross(dFdx(world_position), dFdy(world_position)));
    const vec3 light = normalize(vec3(0.4, 1.0, 0.3));
    const float lambert = abs(dot(normal, light));
    colour = vec4(base.rgb * tint * (0.35 + 0.65 * lambert), 1.0);
}
