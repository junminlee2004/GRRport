// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require

// An enemy's body or its contour shell: what enemy.vert and enemy.geom make of it together, without
// a geometry stage (Thread::DrawStaged). A vertex is a corner of the triangle or the middle of an
// edge.

#include "textures.glsl"
// The pixel constants of the frame's items (Scene::PixelOffset), an enemy's as Scene::EnemyRows.
layout(set = 1, binding = 3, std430) readonly buffer PixelRows {
    vec4 rows[];
} pixel_rows;

#define OF_VERTEX
#include "draw.glsl"
// The draw's queue category and flags, texture descriptor, first bone row and bone count.
uvec4 draw = draws.records[gl_InstanceIndex].material;

#include "corners.glsl"
#include "skin.glsl"
#include "transform.glsl"

layout(location = 0) out vec3 to_eye;
layout(location = 1) out vec3 normal;

// Scene::DrawContour.
const uint DrawContour = 0x80000000u;

// As in enemy.vert.
uint row = draws.records[gl_InstanceIndex].pixel.x;
vec4 across = pixel_rows.rows[row + 1u];
vec4 down = pixel_rows.rows[row + 2u];
vec4 origin = pixel_rows.rows[row + 3u];
vec4 eye = pixel_rows.rows[row + 4u];
vec4 terms = pixel_rows.rows[row + 5u];
bool shell = (draw.x & DrawContour) != 0u;

// In the mesh's space.
struct Corner {
    vec3 position;
    vec3 normal;
};

// The vertex at an index from the first one on, moved as in enemy.vert.
Corner Load(uint index) {
    const uint vertex = VertexAt(index);
    const uint surface = SurfaceOf(vertex);
    const uint values = ValuesOf(vertex);
    const vec2 texcoord = Floats(surface).xy;
    const vec3 vertex_normal = Halves(surface + 4u).xyz;
    precise vec2 at = origin.xy + down.xy * texcoord.y;
    at = at + across.xy * texcoord.x;
    precise vec3 moved = (2.0 * textureLod(Map(floatBitsToUint(terms.w)), at, 0.0).xyz - 1.0) *
                         unpackUnorm4x8(vertices.words[values + 5u]).r;
    precise float out_by = (shell ? terms.x : eye.w) * moved.z;
    precise vec3 posed = PositionOf(vertex) + vertex_normal * out_by;
    vec3 leaned = vertex_normal;
    if (draw.z != 0xffffffffu) {
        SkinWithNormal(posed, leaned, BonesOf(values), Floats(values + 1u), draw.z, draw.w);
    }
    if (shell) {
        posed = posed - leaned * Across(eye, posed);
    } else {
        precise vec2 lean = eye.w * moved.xy;
        lean = leaned.xy + terms.x * lean;
        leaned.xy = lean;
    }
    return Corner(posed, Unit(leaned));
}

void main() {
    // A triangle's six: its corners, then the middles from 0 to 1, from 1 to 2 and from 2 to 0.
    const uint first = uint(gl_VertexIndex) / 6u * 3u;
    uint which = uint(gl_VertexIndex) % 6u;
    const Corner corners[3] = Corner[3](Load(first), Load(first + 1u), Load(first + 2u));
    const vec3 p = corners[0].position;
    // A shell's that faces away from its first corner's normal is left out: all its vertices are
    // one.
    if (shell && dot(cross(corners[1].position - p, corners[2].position - p), corners[0].normal) <
                     0.0) {
        to_eye = vec3(0.0);
        normal = vec3(0.0);
        gl_Position = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    which = terms.z == 0.0 ? Unsplit(which) : which;
    Corner c = corners[which % 3u];
    if (which >= 3u) {
        const Corner b = corners[(which + 1u) % 3u];
        c.position = Middle(c.position, c.normal, b.position, b.normal, 1.0, terms.y);
        c.normal = c.normal + (b.normal - c.normal) * 0.5;
    }
    to_eye = eye.xyz - c.position;
    normal = c.normal;
    vec4 clip = Transform(draws.records[gl_InstanceIndex].world_view_proj, c.position);
    // The game's depth runs from -w to w; Vulkan's from 0 to w.
    clip.z = ViewportDepth(clip);
    gl_Position = clip;
}
