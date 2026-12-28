// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

// What casters.comp, caster_triangles.comp and placed.vert take: a cascade's casters and their
// commands.

// As solid.vert and shadow.vert read them: World alone, or a Scene::Draw of 8 rows.
layout(std430, set = 0, binding = 9) readonly buffer Casters {
    vec4 caster_rows[];
};
const uint CommandWords = 5;
layout(std430, set = 0, binding = 10) readonly buffer Commands {
    uint commands[];
};

layout(push_constant) uniform Constants {
    // Of the frame that began the layer (shadow.vert).
    mat4 light_view_proj;
    vec4 crop;
    // The cascade's commands, the solid ones first, and the number of its first one.
    uint count;
    uint solid;
    uint first;
    uint cascade;
    uint turn;
    // Whether the last frame drew the layer.
    uint kept;
    // The place of the cascade's first chunk.
    uint first_chunk;
    // The sides of the part of the layer that the casters draw into.
    float texels;
} pc;

// Two of the meshes' 16-bit indices each.
layout(std430, set = 0, binding = 12) readonly buffer Indices {
    uint index_pairs[];
};

uint IndexAt(uint i) {
    return (index_pairs[i >> 1] >> ((i & 1) * 16)) & 0xffffu;
}

mat4 WorldAt(uint row) {
    return mat4(caster_rows[row], caster_rows[row + 1], caster_rows[row + 2], caster_rows[row + 3]);
}

// The solid casters that casters.comp hands to caster_triangles.comp, in chunks of as many
// triangles as a group has lanes, and what placed.vert draws of them.

#ifndef CHUNKS_ACCESS
#define CHUNKS_ACCESS
#endif

const uint ChunkTriangles = 64;
// The room for triangles.
const uint MostTriangles = 1 << 20;

struct Chunked {
    // A VkDispatchIndirectCommand: its x the number of chunks.
    uint chunks;
    uint groups_y;
    uint groups_z;
    // The triangles in them.
    uint triangles;
    // A VkDrawIndirectCommand.
    uint vertices;
    uint instances;
    uint first_vertex;
    uint first_instance;
    // The solid commands that casters.comp leaves to be drawn whole, or 0 where it left none.
    uint whole;
};

layout(std430, set = 0, binding = 13) CHUNKS_ACCESS buffer Chunks {
    Chunked cascades[4];
    // The triangles that asked for room.
    uint asked;
    uint unused[3];
    // Each its command, its caster and the first of its indices in the command's.
    uint chunk_words[];
};
// The numbers of the triangles to draw, ChunkTriangles times their chunk's and theirs in it: those
// of a cascade after the room of the cascades before it.
layout(std430, set = 0, binding = 14) CHUNKS_ACCESS buffer Triangles {
    uint triangles[];
};
