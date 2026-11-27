// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require

// The game's 2D vertex programs on the vertices their draw copied, the draw's index its instance:
// a strip's triangles as a list, each vertex through the draw's indices. Screen2DColor_vso,
// ComicDemo2DColor_vso and MovieTexture_vso pass the position on as clip space;
// ComicDemo3DMap1Color_vso and ComicDemo3D_vso take (x, y, z, 1) times the 4 x 4 of constants 0
// to 15, rows first.
// Screen2DColor_vso's colour is the vertex's times constants 0 to 3; ComicDemo3DMap1Color_vso's
// times 16 to 19, its texture coordinates turned about the centre by (cos, sin) = constants 20 and
// 21, offset by 22 and 23, v then scaled by 25 and offset by 24; ComicDemo3D_vso's colour is white.
// ComicDemo3DMap1ColorSkin_vso is ComicDemo3DMap1Color_vso on the position through the matrix of
// its 4 bones' rows (constant buffer 1) weighted by the vertex's weights, (x, y, z, 1) times it.

#include "screen.glsl"

layout(location = 0) out vec2 uv;
layout(location = 1) out vec4 colour;
layout(location = 2) flat out uint draw_index;

float Word(uint at) {
    return uintBitsToFloat(words[at]);
}

void main() {
    const Draw d = draws[gl_InstanceIndex];
    uint k = uint(gl_VertexIndex);
    if ((d.programs & DrawStrip) != 0u) {
        // A strip's odd triangles take their first two vertices the other way round.
        const uint t = k / 3u;
        const uint corner = k % 3u;
        k = t + ((t & 1u) == 0u || corner == 2u ? corner : 1u - corner);
    }
    uint v = k;
    if ((d.programs & DrawIndexed) != 0u) {
        v = (d.programs & DrawIndex32) != 0u
                ? words[d.indices + k]
                : (words[d.indices + k / 2u] >> (16u * (k & 1u))) & 0xffffu;
    }
    const uint base = d.vertices + v * d.stride;
    const uint at_position = base + (d.attributes & 0xffu);
    const uint uv_word = (d.attributes >> 8) & 0xffu;
    const uint colour_word = (d.attributes >> 16) & 0xffu;
    const vec3 position = vec3(Word(at_position), Word(at_position + 1u), Word(at_position + 2u));
    const vec2 texcoord =
        uv_word != 0xffu ? vec2(Word(base + uv_word), Word(base + uv_word + 1u)) : vec2(0.0);
    const uint at_colour = base + colour_word;
    const vec4 vertex_colour = colour_word != 0xffu
                                   ? vec4(Word(at_colour), Word(at_colour + 1u),
                                          Word(at_colour + 2u), Word(at_colour + 3u))
                                   : vec4(1.0);
    const uint program = d.programs & 0xffu;
    const uint c = d.vertex_constants;
    vec4 clip = vec4(position, 1.0);
    uv = texcoord;
    colour = vertex_colour;
    if (program == VertexScreen) {
        colour = vertex_colour * Constant4(c, 0u);
    } else if (program == Vertex3DMap1Color || program == Vertex3D || program == VertexSkin) {
        vec4 p = vec4(position, 1.0);
        if (program == VertexSkin) {
            const uint at_skin = d.skin + v * 5u;
            const uint indices = words[at_skin];
            const uint bones = d.bones & 0xffffffu;
            const uint last = max(d.bones >> 24, 1u) - 1u;
            vec4 rows[4] = vec4[4](vec4(0.0), vec4(0.0), vec4(0.0), vec4(0.0));
            for (uint i = 0u; i < 4u; i++) {
                const uint bone = min((indices >> (8u * i)) & 0xffu, last);
                const float weight = Word(at_skin + 1u + i);
                for (uint r = 0u; r < 4u; r++) {
                    rows[r] += weight * Constant4(bones, bone * 16u + r * 4u);
                }
            }
            p = position.x * rows[0] + position.y * rows[1] + position.z * rows[2] + rows[3];
        }
        clip = p.x * Constant4(c, 0u) + p.y * Constant4(c, 4u) + p.z * Constant4(c, 8u) +
               p.w * Constant4(c, 12u);
        if (program == Vertex3DMap1Color || program == VertexSkin) {
            const float turn_cos = Constant(c, 20u);
            const float turn_sin = Constant(c, 21u);
            const vec2 centred = texcoord - 0.5;
            uv = vec2(Constant(c, 22u) + turn_cos * centred.x + turn_sin * centred.y,
                      Constant(c, 24u) +
                          Constant(c, 25u) * (Constant(c, 23u) + turn_cos * centred.y -
                                              turn_sin * centred.x));
            colour = vertex_colour * Constant4(c, 16u);
        } else {
            uv = vec2(0.0);
            colour = vec4(1.0);
        }
    }
    // Every 2D draw at one depth, which nothing tests.
    clip.z = 0.5 * clip.w;
    gl_Position = clip;
    draw_index = uint(gl_InstanceIndex);
}
