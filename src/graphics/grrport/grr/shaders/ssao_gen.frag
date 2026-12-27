// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require

// GfxRenderPassSSAO_GenCSZ_fso, McGuire's Scalable Ambient Obscurance: the pixel's camera-space
// position from its z and projInfo, its face's normal from the quad's coarse derivatives; 11
// samples on a 7-turn spiral, turned per pixel by ((3 X) ^ (Y + X Y)) x 10 (X, Y the pixel mod 32
// plus 32), out to the radius in pixels (projScale x radius / -z, shrunk by s = max(1, it / cap) to
// at most the cap, the game's 64 of its 1080 lines), each read from the level its distance picks
// (floor(log2 r) - 3, 0 to 3); with v its offset from the pixel times s, as the game's, each adds
// max(radius^2 - |v|^2, 0)^3 x max((v . n - bias) / (0.01 + |v|^2), 0); the occlusion max(0, 1 -
// sum / (radius^5 sqrt(s)) x 5 / 11), smoothed across the quad where z barely changes, with the
// depth's key (z x the key scale, clamped) in two 8-bit halves. Here a quad shares its first
// pixel's turn, half a turn on in its second row, and each pixel takes every other sample, its
// neighbour across the rest: against a sum of 704 samples as close as the game's, at half the
// reads.
// HALF: at half the size, a pixel's own depth the first of source's levels, the nearest samples'
// too, and the key in a 16-bit float.

#include "ssao.glsl"

// The scene's depth, which stands for the first level; source holds the others. Past the image it
// reads 1, the far plane.
#ifndef HALF
layout(set = 1, binding = 0) uniform sampler2D depth;
#endif

layout(location = 0) out vec4 target;

const int Samples = 11;
const int Share = 6; // The first pixel's; the second's last lies past the spiral and is left out.
const float TurnAngle = 43.9600029; // 7 turns, as the game's literal 0x422fd70b.
// The cosine and the sine of the turn between two samples of a pixel, 2 / 11 of all 7.
const float StepAngle = TurnAngle * 2.0 / float(Samples);
const vec2 Step = vec2(cos(StepAngle), sin(StepAngle));
const int LevelOffset = 3;
// The level source's first is: HALF's pixels are twice as large, the first level's own.
#ifdef HALF
const int FirstLevel = 0;
#else
const int FirstLevel = 1;
#endif
// Eight of a float's steps below 16, from where on a sample reads a further level.
const float FirstLevelEnd = 15.9999924;
// How far apart in z, in radii, two pixels of one surface lie at most.
const float Near = 0.25;

void main() {
    const ivec2 pixel = ivec2(gl_FragCoord.xy);
#ifdef HALF
    const float z = texelFetch(source, pixel, 0).r;
#else
    const float z = CameraZ(texelFetch(depth, pixel, 0).r);
#endif
    const float depth_key = clamp(z * pc.scale.y, 0.0, 1.0);
    // A position in units of the radius: its pixel's slope times its z.
    const vec2 slope = gl_FragCoord.xy * pc.proj_info.xy + pc.proj_info.zw;
    const vec3 c = vec3(slope * z, z * pc.sample_terms.z);
    const vec3 face = cross(dFdyCoarse(c), dFdxCoarse(c));
    float disk = -pc.scale.x / z;
    // Only whole quads are left out: the filter below lends each pixel the others' occlusion.
    float past = float(depth_key > pc.scale.w);
    past *= 1.0 - abs(dFdxFine(past));
    past *= 1.0 - abs(dFdyFine(past));
    float dark = 0.0;
    // Under a pixel every sample is the pixel itself, which adds nothing.
    if (disk >= 1.0 && past == 0.0) {
        const vec3 n = face * inversesqrt(max(dot(face, face), 1e-30));
        const ivec2 grid = (pixel & 30) + 32;
        const float spin = float((3 * grid.x) ^ (grid.y + grid.x * grid.y)) * 10.0 +
                           float(pixel.y & 1) * 3.14159265;
        const float first = float((pixel.x ^ pixel.y) & 1) + 0.5;
        const float start = first / float(Samples) * TurnAngle + spin;
        vec2 way = vec2(cos(start), sin(start));
        const float shrink = max(1.0, disk / pc.scale.z);
        disk /= shrink;
        const vec2 texel = pc.texel;
        const vec2 uv = gl_FragCoord.xy * texel;
        const vec2 level_uv = gl_FragCoord.xy * pc.depth_terms.xy;
        // Each v stays without its s, which the lengths it meets are divided by instead. The
        // samples' fractions are added as one, with a single division after the last.
        const float square = shrink * shrink;
        const float inverse = 1.0 / shrink;
        const float reach = inverse * inverse;
        const float bias = pc.sample_terms.x * inverse;
        float sum = 0.0;
        float divisor = 1.0;
        for (int i = 0; i < Share; i++) {
            const float alpha = (float(2 * i) + first) / float(Samples);
            const float r = alpha * disk;
            const vec2 offset = trunc(r * way);
            way = vec2(way.x * Step.x - way.y * Step.y, way.x * Step.y + way.y * Step.x);
            // The game's load past the image reads 0, which it moves to -1e6. The far plane lies
            // past the radius as well and adds nothing either, nor does the further levels' 0, the
            // camera.
            float sample_z;
#ifndef HALF
            if (r < FirstLevelEnd) {
                sample_z = CameraZ(textureLod(depth, fma(offset, texel, uv), 0.0).r);
            } else
#endif
            {
                // The float's exponent is floor(log2(r)). Eight steps up, as GPUs whose divisions
                // round down leave r just below the power of two it is at the cap. The sampler
                // keeps to the levels there are.
                const int level = (floatBitsToInt(r) + 8 >> 23) - 127 - LevelOffset;
                sample_z = textureLod(source, fma(offset, pc.depth_terms.xy, level_uv),
                                      float(level - FirstLevel))
                               .r;
            }
            const vec3 v = vec3((offset * pc.proj_info.xy + slope) * sample_z - c.xy,
                                sample_z * pc.sample_terms.z - c.z);
            // Within the radius neither is above 1: a clamp to it is free where a max is not.
            const float f = i < Share - 1 || first < 1.0
                                ? clamp(reach - v.x * v.x - v.y * v.y - v.z * v.z, 0.0, 1.0)
                                : 0.0;
            const float rise = clamp(v.x * n.x - bias + v.y * n.y + v.z * n.z, 0.0, 1.0);
            const float below = pc.sample_terms.y - f * square;
            sum = sum * below + f * f * f * rise * divisor;
            divisor *= below;
        }
        dark = sum / divisor * (square * square * square) * sqrt(shrink) * (5.0 / float(Samples));
    }
    // The neighbour's samples, or on another surface the pixel's own again. Each derivative is
    // taken outside the branch.
    const float across = dFdxFine(dark) * (1.0 - 2.0 * float(pixel.x & 1));
    dark += abs(dFdxFine(c.z)) < Near ? dark + across : dark;
    float occlusion = max(0.0, 1.0 - dark);
    // The quad's box filter, as the game's. Across, the pair has one sum already.
    const float down = dFdyCoarse(occlusion);
    if (abs(dFdyCoarse(z)) < 0.02) {
        occlusion -= down * (float(pixel.y & 1) - 0.5);
    }
#ifdef HALF
    target = vec4(occlusion, depth_key, 0.0, 1.0);
#else
    const float key = depth_key * 256.0;
    target = vec4(occlusion, floor(key) / 256.0, key - floor(key), 1.0);
#endif
}
