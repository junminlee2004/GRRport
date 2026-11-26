// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require

// An item of the game's effect material (G_EF_Main_vso and its Tex, Fresnel and Skin variants):
// its mesh by its World * ViewProj, skinned first for a skinned draw. On to the pixel program: the
// vertex's colour, its texture coordinates as the mesh holds them, and its position and normal in
// the mesh's space, which the game's programs turn and take from the eye per vertex and the pixel
// program does per pixel, the same affine terms.

layout(location = 0) in vec3 position;
layout(location = 1) in vec4 world_view_proj0;
layout(location = 2) in vec4 world_view_proj1;
layout(location = 3) in vec4 world_view_proj2;
layout(location = 4) in vec4 world_view_proj3;
// The draw's programs and flags, texture descriptor, first bone row and bone count.
layout(location = 5) in uvec4 draw;
layout(location = 6) in vec2 texcoord;
layout(location = 7) in uvec4 bone_index;
layout(location = 8) in vec4 bone_weight;
layout(location = 11) in vec4 vertex_normal;
// The first row of the draw's pixel constants in the frame's pixel rows and their count.
layout(location = 12) in uvec4 draw_pixel;
layout(location = 13) in vec4 vertex_colour;

#include "skin.glsl"

layout(location = 0) out vec3 mesh_position;
layout(location = 1) out vec2 uv;
// The draw's programs and flags, texture descriptor and first pixel row.
layout(location = 2) flat out uvec3 material;
layout(location = 3) out vec3 mesh_normal;
layout(location = 4) out vec4 colour;

void main() {
    const mat4 world_view_proj =
        mat4(world_view_proj0, world_view_proj1, world_view_proj2, world_view_proj3);
    vec3 posed = position;
    vec3 normal = vertex_normal.xyz;
    // A draw of a mesh without skin has no bones (Scene::NoBones).
    if (draw.z != 0xffffffffu) {
        SkinWithNormal(posed, normal, bone_index, bone_weight, draw.z, draw.w);
    }
    vec4 clip = world_view_proj * vec4(posed, 1.0);
    mesh_position = posed;
    mesh_normal = normal;
    uv = texcoord;
    colour = vertex_colour;
    material = uvec3(draw.xy, draw_pixel.x);
    // The game's depth runs from -w to w; Vulkan's from 0 to w.
    clip.z = (clip.z + clip.w) * 0.5;
    gl_Position = clip;
}
