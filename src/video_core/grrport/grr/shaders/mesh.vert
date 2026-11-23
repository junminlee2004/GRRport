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
layout(location = 5) in uint category;

layout(location = 0) out vec3 world_position;
layout(location = 1) flat out uint draw_category;

void main() {
    const mat4 world_view_proj =
        mat4(world_view_proj0, world_view_proj1, world_view_proj2, world_view_proj3);
    vec4 clip = world_view_proj * vec4(position, 1.0);
    const vec4 world = pc.inverse_view_proj * clip;
    world_position = world.xyz / world.w;
    draw_category = category;
    // The game's depth runs from -w to w; Vulkan's from 0 to w.
    clip.z = (clip.z + clip.w) * 0.5;
    gl_Position = clip;
}
