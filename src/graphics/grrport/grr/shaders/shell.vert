// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require

// A character's contour shell in the mesh's space, pushed out along its normals
// (G_CH_Contour_Export_vso, G_CH_Contour_Export_Skin_vso), for its geometry program (shell.geom).
// mesh.vert draws one where there are no geometry programs.

layout(location = 0) in vec3 position;
layout(location = 6) in vec4 texcoord;
layout(location = 7) in uvec4 bone_index;
layout(location = 8) in vec4 bone_weight;
layout(location = 11) in vec4 vertex_normal;

#define OF_VERTEX
#include "draw.glsl"
// The draw's queue category and flags, texture descriptor, first bone row and bone count.
uvec4 draw = draws.records[gl_InstanceIndex].material;
// The plane in the mesh's space; the two widths and the cut, as bits.
vec4 contour_plane = draws.records[gl_InstanceIndex].contour_plane;
uvec4 contour = draws.records[gl_InstanceIndex].contour;

#include "skin.glsl"

layout(location = 0) out vec3 model_normal;
layout(location = 1) out vec2 vertex_uv;

void main() {
    vec3 posed = position;
    vec3 normal = vertex_normal.xyz;
    // A draw of a mesh without skin has no bones (Scene::NoBones).
    if (draw.z != 0xffffffffu) {
        SkinWithNormal(posed, normal, bone_index, bone_weight, draw.z, draw.w);
    }
    // Out by the depth past the plane, less the part of it between the two widths.
    const float depth = -Across(contour_plane, posed);
    precise float out_by =
        depth - clamp(depth - uintBitsToFloat(contour.x), 0.0, uintBitsToFloat(contour.y));
    precise vec3 pushed = posed + normal * out_by;
    model_normal = Unit(normal);
    vertex_uv = texcoord.xy;
    // The position's fourth value goes along, which tells the edges that bend.
    gl_Position = vec4(pushed, vertex_normal.w);
}
