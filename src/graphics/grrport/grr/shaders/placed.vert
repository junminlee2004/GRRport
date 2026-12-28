// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require

// The triangles of solid casters that caster_triangles.comp lists, where solid.vert places them.

#define CHUNKS_ACCESS readonly
#include "reach.glsl"
#include "chunks.glsl"
#include "transform.glsl"
#include "cascade.glsl"

void main() {
    const uint corner = uint(gl_VertexIndex) % 3;
    const uint triangle = triangles[uint(gl_VertexIndex) / 3];
    const uint word = triangle / ChunkTriangles * 3;
    const uint command = chunk_words[word] * CommandWords;
    const uint index = commands[command + 2] + chunk_words[word + 2] +
                       triangle % ChunkTriangles * 3 + corner;
    const vec3 position = PositionAt(int(commands[command + 3]) + int(IndexAt(index)));
    gl_Position = InCascade(WorldAt(chunk_words[word + 1] * 4), position, pc.light_view_proj,
                            pc.crop);
}
