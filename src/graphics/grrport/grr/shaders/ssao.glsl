// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

// SSAO's passes (FUN_00652800): the texture each reads at set 0, binding 0, by texel, and their
// constants (Ssao::Constants): the scales from pixels to every level's texture coordinates, and
// the factor and the term from a depth to 1 / z; SAO's projInfo over the samples' radius; in units
// of that radius the bias and GenCSZ's divisor past the radius, and 1 / the radius; the radius in
// pixels at a z of -1 (projScale x radius), the depth's key scale, the samples' radius cap in
// pixels and the key past which the fog leaves nothing of the pass's work; a pass's own: the
// blur's axis and edge factor, or Apply's strength, offset and 1 / (offset + 1) and its blur's edge
// factor; and 1 / the targets' size, which costs less than asking the texture at every tap.
// HALF: all of them but the scene's depth at half the scene's size, a texel for the first of its
// four pixels.

#ifndef SSAO_SET
#define SSAO_SET 0
#endif

layout(set = SSAO_SET, binding = 0) uniform sampler2D source;

layout(push_constant) uniform Constants {
    vec4 depth_terms;
    vec4 proj_info;
    vec4 sample_terms;
    vec4 scale;
    vec4 pass_terms;
    vec2 texel;
} pc;

// The camera-space z of a pixel from its depth. A driver that rounds this one way now and another
// way later makes far walls flicker.
float CameraZ(float depth) {
    precise float below = depth * pc.depth_terms.z + pc.depth_terms.w;
    precise float z = 1.0 / below;
    return z;
}
