// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require

// A character's contour shell: what shell.vert and shell.geom make of it together, without a
// geometry stage (Thread::DrawStaged). A vertex is a corner of the triangle or the middle of an
// edge. CUT, for the shells that their texture cuts, hands its coordinates on.

#define OF_VERTEX
#include "draw.glsl"
mat4 world_view_proj = draws.records[gl_InstanceIndex].world_view_proj;
// The draw's queue category and flags, texture descriptor, first bone row and bone count.
uvec4 draw = draws.records[gl_InstanceIndex].material;
// The plane in the mesh's space; the two widths, the cut and the split's curve, as bits.
vec4 contour_plane = draws.records[gl_InstanceIndex].contour_plane;
uvec4 contour = draws.records[gl_InstanceIndex].contour;

#include "corners.glsl"
#include "skin.glsl"
#include "transform.glsl"

#ifdef CUT
layout(location = 0) out vec2 uv;
#endif

// In the mesh's space, the position with its fourth value, which tells the edges that bend.
struct Corner {
    vec4 position;
    vec3 normal;
    vec2 uv;
};

// The vertex at an index from the first one on, pushed out as in shell.vert.
Corner Load(uint index) {
    const uint vertex = VertexAt(index);
    const uint surface = SurfaceOf(vertex);
    const uint values = ValuesOf(vertex);
    const vec4 vertex_normal = Halves(surface + 4u);
    vec3 posed = PositionOf(vertex);
    vec3 normal = vertex_normal.xyz;
    if (draw.z != 0xffffffffu) {
        SkinWithNormal(posed, normal, BonesOf(values), Floats(values + 1u), draw.z, draw.w);
    }
    const float depth = -Across(contour_plane, posed);
    precise float out_by =
        depth - clamp(depth - uintBitsToFloat(contour.x), 0.0, uintBitsToFloat(contour.y));
    precise vec3 pushed = posed + normal * out_by;
    return Corner(vec4(pushed, vertex_normal.w), Unit(normal), Floats(surface).xy);
}

void main() {
    // A triangle's six: its corners, then the middles from 0 to 1, from 1 to 2 and from 2 to 0.
    const uint first = uint(gl_VertexIndex) / 6u * 3u;
    uint which = uint(gl_VertexIndex) % 6u;
    const Corner corners[3] = Corner[3](Load(first), Load(first + 1u), Load(first + 2u));
    const vec3 p = corners[0].position.xyz;
    // One that faces away from its first corner's normal is left out: all its vertices are one.
    if (dot(cross(corners[1].position.xyz - p, corners[2].position.xyz - p), corners[0].normal) <
        0.0) {
#ifdef CUT
        uv = vec2(0.0);
#endif
        gl_Position = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    const float curve = uintBitsToFloat(contour.w);
    which = curve == 0.0 ? Unsplit(which) : which;
    const Corner a = corners[which % 3u];
    vec3 place = a.position.xyz;
    vec2 at = a.uv;
    if (which >= 3u) {
        const Corner b = corners[(which + 1u) % 3u];
        place = Middle(a.position.xyz, a.normal, b.position.xyz, b.normal,
                       a.position.w + b.position.w > 0.0 ? 1.0 : 0.0, curve);
        at = (a.uv + b.uv) * 0.5;
    }
#ifdef CUT
    uv = at;
#endif
    vec4 clip = Transform(world_view_proj, place);
    // The game's depth runs from -w to w; Vulkan's from 0 to w.
    clip.z = ViewportDepth(clip);
    gl_Position = clip;
}
