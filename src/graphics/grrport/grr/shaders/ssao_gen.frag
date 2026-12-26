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
// depth's key (z x the key scale, clamped) in two 8-bit halves.

#include "ssao.glsl"

// The scene's depth, which stands for the first level; source holds the others.
layout(set = 1, binding = 0) uniform sampler2D depth;

layout(location = 0) out vec4 target;

const int Samples = 11;
const float TurnAngle = 43.9600029; // 7 turns, as the game's literal 0x422fd70b.
const int LevelOffset = 3;

// at: a pixel's centre.
vec3 Position(vec2 at, float z) {
    return vec3((at * pc.proj_info.xy + pc.proj_info.zw) * z, z);
}

void main() {
    const ivec2 pixel = ivec2(gl_FragCoord.xy);
    const float z = CameraZ(texelFetch(depth, pixel, 0).r);
    const float depth_key = clamp(z * pc.scale.y, 0.0, 1.0);
    const vec3 c = Position(gl_FragCoord.xy, z);
    const vec3 face = cross(dFdyCoarse(c), dFdxCoarse(c));
    const vec3 n = face * inversesqrt(max(dot(face, face), 1e-30));
    const ivec2 grid = (pixel & 31) + 32;
    const float spin = float((3 * grid.x) ^ (grid.y + grid.x * grid.y)) * 10.0;
    float disk = -pc.scale.x * pc.sample_terms.x / z;
    const float shrink = max(1.0, disk / pc.scale.z);
    disk /= shrink;
    float sum = 0.0;
    // Only whole quads are left out: the filter below lends each pixel the others' occlusion.
    float past = float(depth_key > pc.scale.w);
    past *= 1.0 - abs(dFdxFine(past));
    past *= 1.0 - abs(dFdyFine(past));
    // Under a pixel every sample is the pixel itself, which adds nothing.
    if (disk >= 1.0 && past == 0.0) {
        for (int i = 0; i < Samples; i++) {
            const float alpha = (float(i) + 0.5) / float(Samples);
            const float angle = alpha * TurnAngle + spin;
            const float r = alpha * disk;
            // The float's exponent is floor(log2(r)). Eight steps up, as GPUs whose divisions round
            // down leave r just below the power of two it is at the cap. The sampler keeps to the
            // levels there are.
            const int level = (floatBitsToInt(r) + 8 >> 23) - 127 - LevelOffset;
            const vec2 at = gl_FragCoord.xy + trunc(r * vec2(cos(angle), sin(angle)));
            // The game's load past the image reads 0, as the sampler's border, which it moves to
            // -1e6. At 0, the camera, it lies past the radius as well and adds nothing either.
            float sample_z;
            if (level < 1) {
                sample_z = textureLod(depth, at * intBitsToFloat(pc.extent.zw), 0.0).r;
                sample_z = sample_z == 0.0 ? 0.0 : CameraZ(sample_z);
            } else {
                sample_z = textureLod(source, at * pc.z_column.xy, float(level - 1)).r;
            }
            const vec3 v = (Position(at, sample_z) - c) * shrink;
            const float vv = dot(v, v);
            const float f = max(pc.sample_terms.y - vv, 0.0);
            sum += f * f * f * max((dot(v, n) - pc.sample_terms.w) / (0.01 + vv), 0.0);
        }
    }
    // The quad's box filter, across and then down, as the game's: each derivative is taken
    // outside the branch, the one down after the step across.
    float occlusion =
        max(0.0, 1.0 - sum * pc.sample_terms.z * inversesqrt(shrink) * (5.0 / float(Samples)));
    const float across = dFdxCoarse(occlusion);
    if (abs(dFdxCoarse(z)) < 0.02) {
        occlusion -= across * (float(pixel.x & 1) - 0.5);
    }
    const float down = dFdyCoarse(occlusion);
    if (abs(dFdyCoarse(z)) < 0.02) {
        occlusion -= down * (float(pixel.y & 1) - 0.5);
    }
    const float key = depth_key * 256.0;
    target = vec4(occlusion, floor(key) / 256.0, key - floor(key), 1.0);
}
