// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require

// The enemies' vertex programs (G_EN_Main_Export_vso and its Skin variant): a vertex moves along
// its normal by the blue of the material's displacement map, from -1 to 1, times the vertex
// colour's red and the material's scale; the map's red and green lean the normal. The map is read
// at the mesh's texture coordinates through the item's transform. With GEOMETRY the geometry
// program takes the vertex in the mesh's space (enemy.geom); without, this one ends the work as
// the game's geometry program does for a triangle it does not split. A contour shell's
// (G_EN_Contour_Export_vso, Scene::DrawContour) moves by the map's blue alone, then back along its
// normal by its height over the item's plane.

layout(push_constant) uniform Constants {
    mat4 clip_to_world;
    vec4 eye;
    uint kind;
} pc;

#include "textures.glsl"
// The pixel constants of the frame's items (Scene::PixelOffset), an enemy's as Scene::EnemyRows.
layout(set = 1, binding = 3, std430) readonly buffer PixelRows {
    vec4 rows[];
} pixel_rows;

layout(location = 0) in vec3 position;
layout(location = 1) in vec4 world_view_proj0;
layout(location = 2) in vec4 world_view_proj1;
layout(location = 3) in vec4 world_view_proj2;
layout(location = 4) in vec4 world_view_proj3;
// The draw's queue category and flags, texture descriptor, first bone row and bone count.
layout(location = 5) in uvec4 draw;
layout(location = 6) in vec4 texcoord;
layout(location = 7) in uvec4 bone_index;
layout(location = 8) in vec4 bone_weight;
layout(location = 11) in vec4 vertex_normal;
// The first row of the draw's pixel constants.
layout(location = 12) in uvec4 draw_pixel;
layout(location = 13) in vec4 vertex_colour;

#include "skin.glsl"
#include "transform.glsl"

// Scene::DrawContour.
const uint DrawContour = 0x80000000u;

#ifdef GEOMETRY
layout(location = 0) out vec3 model_position;
layout(location = 1) out vec3 model_normal;
// The draw's flags, texture descriptor and first pixel row.
layout(location = 2) flat out uvec3 vertex_material;
layout(location = 3) flat out mat4 vertex_world_view_proj;
#else
// From the vertex to the eye and the normal, in the mesh's space.
layout(location = 0) out vec3 to_eye;
layout(location = 1) out vec3 normal;
layout(location = 2) flat out uvec3 material;
#endif

void main() {
    const uint row = draw_pixel.x;
    const vec4 across = pixel_rows.rows[row + 1u];
    const vec4 down = pixel_rows.rows[row + 2u];
    const vec4 origin = pixel_rows.rows[row + 3u];
    // The eye in the mesh's space and the displacement's scale; the normal's lean, the split's
    // curve and switch, and the displacement map's descriptor. A contour shell's: its plane; the
    // displacement's scale in the lean's place.
    const vec4 eye = pixel_rows.rows[row + 4u];
    const vec4 terms = pixel_rows.rows[row + 5u];
    precise vec2 at = origin.xy + down.xy * texcoord.y;
    at = at + across.xy * texcoord.x;
    precise vec3 moved =
        (2.0 * textureLod(Map(floatBitsToUint(terms.w)),
                          at, 0.0)
                   .xyz -
         1.0) *
        vertex_colour.r;
    const bool shell = (draw.x & DrawContour) != 0u;
    // Pushed out first, then moved by the bones, in the game's order for the last bit.
    precise float out_by = (shell ? terms.x : eye.w) * moved.z;
    precise vec3 posed = position + vertex_normal.xyz * out_by;
    vec3 leaned = vertex_normal.xyz;
    // A draw of a mesh without skin has no bones (Scene::NoBones).
    if (draw.z != 0xffffffffu) {
        SkinWithNormal(posed, leaned, bone_index, bone_weight, draw.z, draw.w);
    }
    if (shell) {
        posed = posed - leaned * Across(eye, posed);
    } else {
        precise vec2 lean = eye.w * moved.xy;
        lean = leaned.xy + terms.x * lean;
        leaned.xy = lean;
    }
    leaned = Unit(leaned);
    const mat4 world_view_proj =
        mat4(world_view_proj0, world_view_proj1, world_view_proj2, world_view_proj3);
#ifdef GEOMETRY
    model_position = posed;
    model_normal = leaned;
    vertex_material = uvec3(draw.xy, row);
    vertex_world_view_proj = world_view_proj;
    gl_Position = vec4(posed, 1.0);
#else
    to_eye = eye.xyz - posed;
    normal = leaned;
    material = uvec3(draw.xy, row);
    vec4 clip = Transform(world_view_proj, posed);
    // The game's depth runs from -w to w; Vulkan's from 0 to w.
    clip.z = (clip.z + clip.w) * 0.5;
    gl_Position = clip;
#endif
}
