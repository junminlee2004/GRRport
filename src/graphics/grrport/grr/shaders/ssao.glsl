// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

// SSAO's passes (FUN_00652800): the texture each reads at set 0, binding 0, by texel, and their
// constants (Ssao::Constants): the third and fourth columns of the matrix from pixels and depth to
// view space, or for GenCSZ the x and y scales from pixels to every level's texture coordinates;
// SAO's projInfo; the radius, its square, 1 / radius^5 and the bias; the scale from view space to
// pixels (projScale), the depth's key scale, the samples' radius cap in pixels and the key past
// which the fog leaves nothing of the pass's work;
// a pass's own: the blur's axis and edge factor, or Apply's strength, offset and 1 / (offset + 1)
// and its blur's edge factor; and the targets' size, which costs less than asking the texture at
// every tap, and 1 / that size as floats' bits.

#ifndef SSAO_SET
#define SSAO_SET 0
#endif

layout(set = SSAO_SET, binding = 0) uniform sampler2D source;

layout(push_constant) uniform Constants {
    vec4 z_column;
    vec4 w_column;
    vec4 proj_info;
    vec4 sample_terms;
    vec4 scale;
    vec4 pass_terms;
    ivec4 extent;
} pc;

// The camera-space z of a pixel from its depth. A driver that rounds this one way now and another
// way later makes far walls flicker.
float CameraZ(vec2 at, float depth) {
    precise float up = at.x * pc.z_column.x + at.y * pc.z_column.y + depth * pc.z_column.z +
                       pc.z_column.w;
    precise float below = at.x * pc.w_column.x + at.y * pc.w_column.y + depth * pc.w_column.z +
                          pc.w_column.w;
    precise float z = up / below;
    return z;
}
