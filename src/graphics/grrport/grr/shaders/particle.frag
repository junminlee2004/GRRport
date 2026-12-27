// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require

// JfParticle_fso and JfParticle_AS_fso: the texture times the colour, plus the amount the vertex
// program passes, times the colour scale; the alpha the texture's times the colour's, or with the
// alpha step 1 where the texture's reaches the colour's and 0 under it.

#include "particle.glsl"

layout(set = 0, binding = 2) uniform texture2D textures[];
// By Scene::ScreenSampler bits: repeated or clamped, filtered or by point.
layout(set = 1, binding = 2) uniform sampler samplers[4];

layout(location = 0) in vec2 uv;
layout(location = 1) in vec4 colour;
layout(location = 2) in float added;
layout(location = 3) flat in uint draw_index;
layout(location = 4) flat in float corner_alpha;

#ifdef HALF
#include "half_target.glsl"
#else
layout(location = 0) out vec4 target;
#endif

void main() {
    const Draw d = draws[draw_index];
    const vec4 texel =
        texture(sampler2D(textures[nonuniformEXT(d.texture)], samplers[d.sampler_bits & 3u]), uv);
    // The step takes an alpha that is the same at a square's corners as it is there (effect.frag's
    // VertexColour).
    const float reference = abs(colour.a - corner_alpha) < 1e-5 ? corner_alpha : colour.a;
    const float alpha =
        d.program == 1u ? (texel.a >= reference ? 1.0 : 0.0) : texel.a * colour.a;
    // Those of Scene::ParticleBlends that take the source by its alpha, the first three, leave the
    // scene as it is with alpha 0: dropped, such a pixel costs no blending.
    if (alpha == 0.0 && d.blend < 3u) {
        discard;
    }
    const vec3 rgb = (texel.rgb * colour.rgb + added) * d.scale;
#ifdef HALF
    WriteHalf(vec4(rgb * alpha, alpha));
#else
    target = vec4(rgb, alpha);
#endif
}
