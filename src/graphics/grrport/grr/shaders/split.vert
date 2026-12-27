// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require

// The characters (G_CH_Main_2) and the enemies' cores (G_EN_Core) whose geometry programs split
// each triangle in four: what mesh.vert and contour.geom make of them together, without a geometry
// stage, whose corners AMD's hardware takes through memory. A vertex is a corner of the triangle
// or the middle of an edge, and reads the corners it needs from the meshes' buffers
// (Thread::DrawSplits).

layout(push_constant) uniform Constants {
    // As in mesh.vert.
    mat4 clip_to_world;
    vec4 eye;
    uint kind;
    // The first index of the draw, or of its whole mesh with Scene::Split::first_split; the draw's
    // first vertex; and where the vertices' surfaces begin in the buffer, in words: behind the
    // positions, 3 words each, and before the rest.
    uint first_index;
    int first_vertex;
    uint surfaces;
} pc;

// As in mesh.vert.
layout(location = 1) in vec4 world_view_proj0;
layout(location = 2) in vec4 world_view_proj1;
layout(location = 3) in vec4 world_view_proj2;
layout(location = 4) in vec4 world_view_proj3;
layout(location = 5) in uvec4 draw;
// The shadow box's direction and its corner, and the split's curve as the last word.
layout(location = 9) in vec4 contour_plane;
layout(location = 10) in uvec4 contour;

layout(set = 2, binding = 0, std430) readonly buffer Vertices {
    uint words[];
} vertices;
// 16 bits each.
layout(set = 2, binding = 1, std430) readonly buffer Indices {
    uint words[];
} indices;

#define FRAME_SET 1
#define FRAME_BINDING 0
#include "frame.glsl"
#include "skin.glsl"
#include "transform.glsl"
#include "slide.glsl"

layout(location = 0) out vec3 from_eye;
layout(location = 1) out vec2 uv;
layout(location = 3) out vec3 world_normal;
layout(location = 5) out vec2 uv1;
layout(location = 6) out vec3 world_tangent;
layout(location = 7) out vec3 world_binormal;
layout(location = 8) out vec4 colour;
layout(location = 9) out vec4 shadow_point;

// Scene::DrawOpaque.
const uint DrawOpaque = 0x40000000u;

struct Corner {
    vec3 from_eye;
    vec4 uvs;
    vec3 world_normal;
    vec3 world_tangent;
    vec3 world_binormal;
    vec4 colour;
    // In the mesh's space, the position with its fourth value.
    vec4 position;
    vec3 normal;
    vec4 clip;
};

vec4 Halves(uint at) {
    return vec4(unpackHalf2x16(vertices.words[at]), unpackHalf2x16(vertices.words[at + 1u]));
}

vec4 Floats(uint at) {
    return uintBitsToFloat(uvec4(vertices.words[at], vertices.words[at + 1u],
                                 vertices.words[at + 2u], vertices.words[at + 3u]));
}

// The vertex at an index from the first one on, a Meshes::Position, a Meshes::Surface and a
// Meshes::Vertex.
Corner Load(uint index, mat4 world_view_proj) {
    index += pc.first_index;
    const uint vertex = uint(pc.first_vertex) +
                        bitfieldExtract(indices.words[index >> 1], int(index & 1u) * 16, 16);
    const uint place = vertex * 3u;
    const uint surface = pc.surfaces + vertex * 6u;
    const uint values = pc.surfaces * 3u + vertex * 10u;
    vec3 posed = uintBitsToFloat(uvec3(vertices.words[place], vertices.words[place + 1u],
                                       vertices.words[place + 2u]));
    const uvec4 four_bones = (uvec4(vertices.words[values]) >> uvec4(0, 8, 16, 24)) & 0xffu;
    const vec4 vertex_normal = Halves(surface + 4u);
    vec3 normal = vertex_normal.xyz;
    vec3 tangent = Halves(values + 6u).xyz;
    vec3 binormal = Halves(values + 8u).xyz;
    if (draw.z != 0xffffffffu) {
        SkinWithFrame(posed, normal, tangent, binormal, four_bones, Floats(values + 1u), draw.z,
                      draw.w);
    }
    if ((draw.x & DrawOpaque) != 0u) {
        normal = Unit(normal);
    }
    Corner c;
    c.position = vec4(posed, vertex_normal.w);
    c.normal = normal;
    c.clip = Transform(world_view_proj, posed);
    c.from_eye = (pc.clip_to_world * c.clip).xyz;
    c.uvs = Floats(surface);
    c.colour = unpackUnorm4x8(vertices.words[values + 5u]);
    c.world_normal = dot(normal, normal) > 0.0
                         ? (pc.clip_to_world * (world_view_proj * vec4(normal, 0.0))).xyz
                         : vec3(0.0);
    c.world_tangent = (pc.clip_to_world * (world_view_proj * vec4(tangent, 0.0))).xyz;
    c.world_binormal = (pc.clip_to_world * (world_view_proj * vec4(binormal, 0.0))).xyz;
    return c;
}

void main() {
    const mat4 world_view_proj =
        mat4(world_view_proj0, world_view_proj1, world_view_proj2, world_view_proj3);
    const bool opaque = (draw.x & DrawOpaque) != 0u;
    // A triangle's six: its corners, then the middles from 0 to 1, from 1 to 2 and from 2 to 0.
    const uint first = uint(gl_VertexIndex) / 6u * 3u;
    const uint which = uint(gl_VertexIndex) % 6u;
    Corner c = Load(first + which % 3u, world_view_proj);
    if (which >= 3u) {
        const Corner b = Load(first + (which + 1u) % 3u, world_view_proj);
        const float curve = uintBitsToFloat(contour.w);
        const vec3 edge = b.position.xyz - c.position.xyz;
        const float flat_to = !opaque || c.position.w + b.position.w > 0.0 ? 1.0 : 0.0;
        const float push = 0.25 * curve * flat_to;
        c.from_eye = (c.from_eye + b.from_eye) * 0.5 +
                     b.world_normal * (push * dot(edge, b.normal)) -
                     c.world_normal * (push * dot(edge, c.normal));
        c.clip = Transform(world_view_proj, Middle(c.position.xyz, c.normal, b.position.xyz,
                                                   b.normal, flat_to, curve));
        c.uvs = (c.uvs + b.uvs) * 0.5;
        c.world_normal = (c.world_normal + b.world_normal) * 0.5;
        c.world_tangent = (c.world_tangent + b.world_tangent) * 0.5;
        c.world_binormal = (c.world_binormal + b.world_binormal) * 0.5;
        c.colour = (c.colour + b.colour) * 0.5;
    }
    from_eye = c.from_eye;
    uv = c.uvs.xy;
    uv1 = c.uvs.zw;
    world_normal = c.world_normal;
    world_tangent = c.world_tangent;
    world_binormal = c.world_binormal;
    colour = c.colour;
    // A character's shadow lookup slides from the vertex to its box (G_CH_Main_2_gso).
    const vec3 place = pc.eye.xyz + from_eye;
    shadow_point = ShadowPoint(opaque ? Slide(place, contour_plane.xyz,
                                              vec3(contour_plane.w, uintBitsToFloat(contour.xy)))
                                      : place,
                               c.clip.w);
    // The game's depth runs from -w to w; Vulkan's from 0 to w.
    c.clip.z = ViewportDepth(c.clip);
    gl_Position = c.clip;
}
