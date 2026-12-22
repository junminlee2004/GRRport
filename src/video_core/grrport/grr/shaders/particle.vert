// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require

// JfParticle_vso on the vertices the draw copied, the draw's index its instance, each quad's
// 4 vertices as the triangles 0 1 2 and 0 2 3 (the game's index buffer). Constants 0 to 15 are
// u_mvp (clip = its columns by (x, y, z, 1)), 16 to 19 u_param0 (the colour's scale, the alpha's,
// the z offset's and an amount added to the colour), 20 to 23 u_zoffset (a direction and a
// distance). The vertex moves along the direction by its z offset times constant 18, at most
// half its distance |direction . p + constant 23|, for its depth alone: x, y and w stay those of
// the vertex where it lies.

#include "particle.glsl"
#include "transform.glsl"

layout(set = 1, binding = 1, std430) readonly buffer Data {
    uint words[];
};

layout(location = 0) out vec2 uv;
layout(location = 1) out vec4 colour;
layout(location = 2) out float added;
layout(location = 3) flat out uint draw_index;
layout(location = 4) flat out float corner_alpha;

const uint VertexWords = 8u;
const uint Corners[6] = uint[6](0u, 1u, 2u, 0u, 2u, 3u);

float Word(uint at) {
    return uintBitsToFloat(words[at]);
}

vec4 Word4(uint at) {
    return vec4(Word(at), Word(at + 1u), Word(at + 2u), Word(at + 3u));
}

void main() {
    const Draw d = draws[gl_InstanceIndex];
    const uint k = uint(gl_VertexIndex);
    const uint at = d.vertices + ((k / 6u) * 4u + Corners[k % 6u]) * VertexWords;
    const vec3 p = vec3(Word(at), Word(at + 1u), Word(at + 2u));
    const uint c = d.constants;
    const mat4 mvp = mat4(Word4(c), Word4(c + 4u), Word4(c + 8u), Word4(c + 12u));
    const vec4 param = Word4(c + 16u);
    const vec4 zoffset = Word4(c + 20u);
    const float push = param.z * Word(at + 3u);
    const float distance = abs(dot(zoffset.xyz, p) + zoffset.w) * 0.5;
    const vec4 moved = Transform(mvp, p + zoffset.xyz * (min(abs(push), distance) * sign(push)));
    vec4 clip = Transform(mvp, p);
    clip.z = clip.w * (moved.z / moved.w);
    // The game's depth runs from -w to w; Vulkan's from 0 to w.
    clip.z = (clip.z + clip.w) * 0.5;
    gl_Position = clip;
    uv = vec2(Word(at + 6u), Word(at + 7u));
    colour = vec4(unpackSnorm2x16(words[at + 4u]), unpackSnorm2x16(words[at + 5u])) * param.xxxy;
    corner_alpha = colour.a;
    added = param.w;
    draw_index = uint(gl_InstanceIndex);
}
