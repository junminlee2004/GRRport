// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require

// GfxRenderPassSSAO_GenCSZ_fso, McGuire's Scalable Ambient Obscurance: the pixel's camera-space
// position from its z and projInfo, its face's normal from the quad's coarse derivatives; 11
// samples on a 7-turn spiral, turned per pixel by ((3 X) ^ (Y + X Y)) x 10 (X, Y the pixel mod 32
// plus 32), out to the radius in pixels (projScale x radius / -z, shrunk by s = max(1, it / cap) to
// at most the cap, the game's 64 of its 1080 lines), each read from the level its distance picks
// (floor(log2 r) - 3, 0 to 3), a sample past the image at -1e6; with v its offset from the pixel
// times s, as the game's, each adds
// max(radius^2 - |v|^2, 0)^3 x max((v . n - bias) / (0.01 + |v|^2), 0); the occlusion max(0, 1 -
// sum / (radius^5 sqrt(s)) x 5 / 11), smoothed across the quad where z barely changes, with the
// depth's key (z x the key scale, clamped) in two 8-bit halves.

#include "ssao.glsl"

layout(location = 0) out vec4 target;

const int Samples = 11;
const float TurnAngle = 43.9600029; // 7 turns, as the game's literal 0x422fd70b.
const int MaxLevel = 3;
const int LevelOffset = 3;

float Z(ivec2 at, int level) {
    const ivec2 size = max(pc.extent.xy >> level, 1);
    const ivec2 inside = clamp(at, ivec2(0), size - 1);
    const float z = texelFetch(source, inside, level).r;
    return inside == at ? z : 0.0;
}

vec3 Position(ivec2 at, float z) {
    return vec3(((vec2(at) + 0.5) * pc.proj_info.xy + pc.proj_info.zw) * z, z);
}

void main() {
    const ivec2 pixel = ivec2(gl_FragCoord.xy);
    const float z = Z(pixel, 0);
    const vec3 c = Position(pixel, z);
    const vec3 face = cross(dFdyCoarse(c), dFdxCoarse(c));
    const vec3 n = face * inversesqrt(max(dot(face, face), 1e-30));
    const ivec2 grid = (pixel & 31) + 32;
    const float spin = float(((3 * grid.x) ^ (grid.y + grid.x * grid.y)) * 10);
    float disk = -pc.scale.x * pc.sample_terms.x / z;
    const float shrink = max(1.0, disk / pc.scale.z);
    disk /= shrink;
    float sum = 0.0;
    // Under a pixel every sample is the pixel itself, which adds nothing.
    if (disk >= 1.0) {
        for (int i = 0; i < Samples; i++) {
            const float alpha = (float(i) + 0.5) / float(Samples);
            const float angle = alpha * TurnAngle + spin;
            const float r = alpha * disk;
            const int level = clamp(int(floor(log2(r))) - LevelOffset, 0, MaxLevel);
            const ivec2 at = pixel + ivec2(r * vec2(cos(angle), sin(angle)));
            float sample_z = Z(at >> level, level);
            if (sample_z == 0.0) {
                sample_z = -1000000.0;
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
    const float key = clamp(z * pc.scale.y, 0.0, 1.0) * 256.0;
    target = vec4(occlusion, floor(key) / 256.0, key - floor(key), 1.0);
}
