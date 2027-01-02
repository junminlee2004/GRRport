// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

// The meshes' vertices for a program that makes a triangle's corners itself (Thread::DrawSplits): it
// reads them from the meshes' buffers, not as attributes.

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

layout(set = 2, binding = 0, std430) readonly buffer Vertices {
    uint words[];
} vertices;
// 16 bits each.
layout(set = 2, binding = 1, std430) readonly buffer Indices {
    uint words[];
} indices;

vec4 Halves(uint at) {
    return vec4(unpackHalf2x16(vertices.words[at]), unpackHalf2x16(vertices.words[at + 1u]));
}

vec4 Floats(uint at) {
    return uintBitsToFloat(uvec4(vertices.words[at], vertices.words[at + 1u],
                                 vertices.words[at + 2u], vertices.words[at + 3u]));
}

// The vertex at an index from the first one on.
uint VertexAt(uint index) {
    index += pc.first_index;
    return uint(pc.first_vertex) +
           bitfieldExtract(indices.words[index >> 1], int(index & 1u) * 16, 16);
}

// A vertex's Meshes::Position, and where its Meshes::Surface and its Meshes::Vertex are.
vec3 PositionOf(uint vertex) {
    const uint place = vertex * 3u;
    return uintBitsToFloat(uvec3(vertices.words[place], vertices.words[place + 1u],
                                 vertices.words[place + 2u]));
}

uint SurfaceOf(uint vertex) {
    return pc.surfaces + vertex * 6u;
}

uint ValuesOf(uint vertex) {
    return pc.surfaces * 3u + vertex * 10u;
}

// The four bones of the vertex with these values; their weights are Floats(values + 1u).
uvec4 BonesOf(uint values) {
    return (uvec4(vertices.words[values]) >> uvec4(0, 8, 16, 24)) & 0xffu;
}

// The corner that takes the place of one of a triangle's six vertices (Scene::SplitPattern) where
// the triangle goes through: the first of the four is then the whole, the others are nothing.
uint Unsplit(uint which) {
    return which < 3u ? which : min(which - 2u, 2u);
}
