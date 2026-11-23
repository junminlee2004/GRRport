// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450

// A mesh of the game drawn with its item's World * ViewProj; the world position, for the face
// normal, comes back through the inverse of the camera's view-projection.

layout(push_constant) uniform Constants {
    // The inverse of the game's view-projection in its order: rows load as columns, as the
    // per-draw World * ViewProj does below.
    mat4 inverse_view_proj;
    vec4 eye;
    uint kind;
} pc;

layout(location = 0) in vec3 position;
layout(location = 1) in vec4 world_view_proj0;
layout(location = 2) in vec4 world_view_proj1;
layout(location = 3) in vec4 world_view_proj2;
layout(location = 4) in vec4 world_view_proj3;
// The draw's queue category and texture descriptor.
layout(location = 5) in uvec2 category_texture;
layout(location = 6) in vec2 texcoord;

layout(location = 0) out vec3 world_position;
layout(location = 1) out vec2 uv;
layout(location = 2) flat out uvec2 draw_category_texture;

void main() {
    const mat4 world_view_proj =
        mat4(world_view_proj0, world_view_proj1, world_view_proj2, world_view_proj3);
    vec4 clip = world_view_proj * vec4(position, 1.0);
    const vec4 world = pc.inverse_view_proj * clip;
    world_position = world.xyz / world.w;
    uv = texcoord;
    draw_category_texture = category_texture;
    // The game's depth runs from -w to w; Vulkan's from 0 to w.
    clip.z = (clip.z + clip.w) * 0.5;
    gl_Position = clip;
}
