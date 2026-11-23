// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450

// Untextured meshes: grey tinted by the item's queue category, lit by one fixed light from the
// face normal.

layout(location = 0) in vec3 world_position;
layout(location = 1) flat in uint draw_category;

layout(location = 0) out vec4 colour;

vec3 CategoryColour(uint category) {
    const float hue = fract(float(category) * 0.618034);
    return clamp(abs(fract(hue + vec3(0.0, 2.0 / 3.0, 1.0 / 3.0)) * 6.0 - 3.0) - 1.0, 0.0, 1.0);
}

void main() {
    const vec3 normal = normalize(cross(dFdx(world_position), dFdy(world_position)));
    const vec3 light = normalize(vec3(0.4, 1.0, 0.3));
    const float lambert = abs(dot(normal, light));
    const vec3 base = mix(vec3(0.8), CategoryColour(draw_category), 0.35);
    colour = vec4(base * (0.25 + 0.75 * lambert), 1.0);
}
