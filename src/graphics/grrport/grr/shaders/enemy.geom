// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require

// The enemies' geometry program (G_EN_Main_gso): with the item's split switch it makes four
// triangles of each, the new corners on the edges' middles pushed out by the corners' normals
// (each edge leaves a corner in the plane across that corner's normal, by half the item's curve),
// their normals the corners' means; without it the triangle goes through. Each corner gets its
// place under the item's World * ViewProj, and the way from it to the eye. A contour shell's
// (G_EN_Contour_gso, Scene::DrawContour) leaves out a triangle that faces away from its first
// corner's normal. AMD's compiler keeps the corners on the chip up to 128 values, those of three
// corners in and eight out: 8 and 12 each are 120. Above, they would go through memory.

layout(triangles) in;
layout(triangle_strip, max_vertices = 8) out;

// The pixel constants of the frame's items (Scene::PixelOffset), an enemy's as Scene::EnemyRows.
layout(set = 1, binding = 3, std430) readonly buffer PixelRows {
    vec4 rows[];
} pixel_rows;

#include "draw.glsl"
#include "transform.glsl"

// The vertex in the mesh's space comes as gl_Position.
layout(location = 0) in vec3 model_normal[];

layout(location = 0) out vec3 to_eye;
layout(location = 1) out vec3 normal;

// Scene::DrawContour.
const uint DrawContour = 0x80000000u;

void Emit(vec3 at, vec3 its_normal, vec3 eye) {
    to_eye = eye - at;
    normal = its_normal;
    vec4 clip = Transform(draws.records[command.first_draw].world_view_proj, at);
    // The game's depth runs from -w to w; Vulkan's from 0 to w.
    clip.z = ViewportDepth(clip);
    gl_Position = clip;
    EmitVertex();
}

void main() {
    const uint row = draws.records[command.first_draw].pixel.x;
    const vec3 eye = pixel_rows.rows[row + 4u].xyz;
    const vec4 terms = pixel_rows.rows[row + 5u];
    const vec3 a = gl_in[0].gl_Position.xyz;
    const vec3 b = gl_in[1].gl_Position.xyz;
    const vec3 c = gl_in[2].gl_Position.xyz;
    const vec3 an = model_normal[0];
    const vec3 bn = model_normal[1];
    const vec3 cn = model_normal[2];
    if ((draws.records[command.first_draw].material.x & DrawContour) != 0u &&
        dot(cross(b - a, c - a), an) < 0.0) {
        return;
    }
    if (terms.z == 0.0) {
        Emit(a, an, eye);
        Emit(b, bn, eye);
        Emit(c, cn, eye);
        EndPrimitive();
        return;
    }
    const vec3 ab = Middle(a, an, b, bn, 1.0, terms.y);
    const vec3 bc = Middle(b, bn, c, cn, 1.0, terms.y);
    const vec3 ca = Middle(c, cn, a, an, 1.0, terms.y);
    const vec3 abn = an + (bn - an) * 0.5;
    const vec3 bcn = bn + (cn - bn) * 0.5;
    const vec3 can = cn + (an - cn) * 0.5;
    Emit(a, an, eye);
    Emit(ab, abn, eye);
    Emit(ca, can, eye);
    Emit(bc, bcn, eye);
    Emit(c, cn, eye);
    EndPrimitive();
    Emit(ab, abn, eye);
    Emit(b, bn, eye);
    Emit(bc, bcn, eye);
    EndPrimitive();
}
