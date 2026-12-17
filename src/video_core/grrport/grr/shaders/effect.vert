// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require

// An item of the game's effect material (G_EF_Main_vso and its Tex, Fresnel and Skin variants):
// its mesh by its World * ViewProj, skinned first for a skinned draw. On to the pixel program: the
// vertex's colour, its texture coordinates as the mesh holds them, and its position and normal in
// the mesh's space, which the game's programs turn and take from the eye per vertex and the pixel
// program does per pixel, the same affine terms. A refraction item's (G_EF_Refraction_vso,
// Scene::DrawRefraction; rows as Scene::RefractionRows) takes for its texture coordinates the
// vertex's place on the screen, pushed by its normal's x and y in the view times the item's
// strength, 16 / 9 of it down, and scaled as the game scales it. A deform item's
// (G_EF_Deform_vso, G_EF_Deform_Skin_vso; Scene::DrawDeform, rows as Scene::DeformRows) is first
// pushed along its normal by its deform map's red (2 r - 1, the map's top level at the second
// coordinates through rows 6 to 8) times the scale and the vertex colour's red; its colour takes
// only the vertex colour's alpha.

layout(location = 0) in vec3 position;
layout(location = 1) in vec4 world_view_proj0;
layout(location = 2) in vec4 world_view_proj1;
layout(location = 3) in vec4 world_view_proj2;
layout(location = 4) in vec4 world_view_proj3;
// The draw's programs and flags, texture descriptor, first bone row and bone count.
layout(location = 5) in uvec4 draw;
// The first texture coordinates, then the second.
layout(location = 6) in vec4 texcoord;
layout(location = 7) in uvec4 bone_index;
layout(location = 8) in vec4 bone_weight;
layout(location = 11) in vec4 vertex_normal;
// The first row of the draw's pixel constants in the frame's pixel rows and their count.
layout(location = 12) in uvec4 draw_pixel;
layout(location = 13) in vec4 vertex_colour;

#include "skin.glsl"

layout(set = 0, binding = 1) uniform sampler linear_sampler;
layout(set = 0, binding = 2) uniform texture2D textures[];

// The pixel constants of the frame's items (Scene::PixelOffset).
layout(set = 1, binding = 3, std430) readonly buffer PixelRows {
    vec4 rows[];
} pixel_rows;

// Scene::DrawRefraction and Scene::DrawDeform.
const uint Refraction = 1u << 17;
const uint Deform = 1u << 8;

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
    colour = vertex_colour;
    if ((draw.x & Deform) != 0u) {
        const uint row = draw_pixel.x;
        const vec4 terms = pixel_rows.rows[row + 9u];
        const vec2 at = texcoord.z * pixel_rows.rows[row + 6u].xy +
                        texcoord.w * pixel_rows.rows[row + 7u].xy + pixel_rows.rows[row + 8u].xy;
        const float red =
            textureLod(sampler2D(textures[nonuniformEXT(floatBitsToUint(terms.y))], linear_sampler),
                       at, 0.0)
                .r;
        posed += normal * ((2.0 * red - 1.0) * terms.x * vertex_colour.r);
        colour = vec4(1.0, 1.0, 1.0, vertex_colour.a);
    }
    vec4 clip = world_view_proj * vec4(posed, 1.0);
    mesh_position = posed;
    mesh_normal = normal;
    uv = texcoord.xy;
    if ((draw.x & Refraction) != 0u) {
        const uint row = draw_pixel.x;
        const vec2 turned = normal.x * pixel_rows.rows[row + 1u].xy +
                            normal.y * pixel_rows.rows[row + 2u].xy +
                            normal.z * pixel_rows.rows[row + 3u].xy;
        uv = (vec2(0.5, -0.5) * (clip.xy / clip.w) + 0.5 +
              pixel_rows.rows[row].x * vec2(turned.x, -(16.0 / 9.0) * turned.y)) *
             0.999;
    }
    material = uvec3(draw.xy, draw_pixel.x);
    // The game's depth runs from -w to w; Vulkan's from 0 to w.
    clip.z = (clip.z + clip.w) * 0.5;
    gl_Position = clip;
}
