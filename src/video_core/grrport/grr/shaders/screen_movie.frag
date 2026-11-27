// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require

// MovieTexture_fso into the movie's target: a frame of the movie from its planes, Y (the draw's
// second texture) and Cb, Cr (its first), video range, into RGB with BT.601's matrix. Apart from
// screen.frag, which reads the movie's target.

#include "screen.glsl"

layout(set = 0, binding = 2) uniform texture2D textures[];
layout(set = 1, binding = 3) uniform sampler repeat_sampler;
layout(set = 1, binding = 4) uniform sampler clamp_sampler;
layout(set = 1, binding = 6) uniform sampler repeat_point_sampler;
layout(set = 1, binding = 7) uniform sampler clamp_point_sampler;

// screen.vert's outputs, the colour unread here.
layout(location = 0) in vec2 uv;
layout(location = 1) in vec4 colour;
layout(location = 2) flat in uint draw_index;

layout(location = 0) out vec4 target;

// A plane as the draw's S# reads it: repeated or clamped, filtered or by point.
vec4 Plane(uint descriptor, uint bits) {
    switch (bits & (SamplerClamp | SamplerPoint)) {
    case SamplerClamp:
        return textureLod(sampler2D(textures[nonuniformEXT(descriptor)], clamp_sampler), uv, 0.0);
    case SamplerPoint:
        return textureLod(sampler2D(textures[nonuniformEXT(descriptor)], repeat_point_sampler), uv,
                          0.0);
    case SamplerClamp | SamplerPoint:
        return textureLod(sampler2D(textures[nonuniformEXT(descriptor)], clamp_point_sampler), uv,
                          0.0);
    default:
        return textureLod(sampler2D(textures[nonuniformEXT(descriptor)], repeat_sampler), uv, 0.0);
    }
}

void main() {
    const Draw d = draws[draw_index];
    const float luma = 1.164384 * Plane(d.texture2, d.sampler_bits).r - 0.0730594;
    const vec2 chroma = Plane(d.texture, d.sampler_bits).rg - 0.5;
    target = clamp(vec4(luma + 1.596027 * chroma.y,
                        luma - 0.391762 * chroma.x - 0.812968 * chroma.y,
                        luma + 2.017232 * chroma.x, 1.0),
                   0.0, 1.0);
}
