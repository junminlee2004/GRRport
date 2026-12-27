// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

// SSAO's blur, and its last, down, with Apply_fso.

#include "ssao.glsl"

// The depth key a blurred texel keeps, in green and blue; HALF in a 16-bit float.
float Key(vec4 texel) {
#ifdef HALF
    return texel.g;
#else
    return texel.g * (256.0 / 257.0) + texel.b * (1.0 / 257.0);
#endif
}

// The scene's pixels between two taps, in texels.
#ifdef HALF
const float TapStep = 1.0;
#else
const float TapStep = 2.0;
#endif

// The centre's occlusion with its taps' along the axis.
float Blur(vec4 centre, vec2 axis, float edge_factor) {
    const float weights[4] = float[4](0.44489, 0.42265, 0.39290, 0.36297);
    const float key = Key(centre);
    float sum = centre.r * 0.15317;
    float total = 0.15317;
    const vec2 texel = pc.texel;
    const vec2 uv = gl_FragCoord.xy * texel;
    const vec2 pixel_along = axis * texel;
    for (int r = 1; r <= 4; r++) {
        for (int side = -1; side <= 1; side += 2) {
            const float along = TapStep * float(r * side);
            const vec4 tap = textureLod(source, uv + pixel_along * along, 0.0);
            const float edge = clamp(edge_factor * abs(Key(tap) - key), 0.0, 1.0);
            const float weight = weights[r - 1] * (1.0 - edge * edge);
            sum += weight * tap.r;
            total += weight;
        }
    }
    return sum / (total + 0.0001);
}

#ifndef UNSEEN
// The light above which the blend changes nothing.
#define UNSEEN 0.9999999
#endif

// What the scene's colour is multiplied by for an occlusion.
float Apply(float occlusion) {
    return (clamp(pc.pass_terms.x * (occlusion - 1.0) + 1.0, 0.0, 1.0) + pc.pass_terms.y) *
           pc.pass_terms.z;
}

#ifdef HALF
// What the pixel's colour is multiplied by, from the four texels about it: their bilinear filter,
// each weighed by how near its depth's key lies to the pixel's, as the blur's taps. A pixel it
// leaves as it is ends here.
float Light(ivec2 pixel, sampler2D depth) {
    const vec2 corner = vec2((pixel >> 1) + 1) * pc.texel;
    const vec4 occlusion = textureGather(source, corner, 0);
    // The filter lies between the four: where the darkest is not seen, no depth makes it so.
    const vec2 darker = min(occlusion.xy, occlusion.zw);
    if (Apply(min(darker.x, darker.y)) > UNSEEN) {
        discard;
    }
    // No further test before the reads: each would have the next one wait for the one before.
    const vec4 keys = textureGather(source, corner, 1);
    const float key = clamp(CameraZ(texelFetch(depth, pixel, 0).r) * pc.scale.y, 0.0, 1.0);
    const vec4 edge = clamp(pc.pass_terms.w * abs(keys - key), 0.0, 1.0);
    // An even pixel is a texel's own; an odd one lies between two.
    const vec2 past = vec2(pixel & 1) * 0.5;
    const vec4 weights = vec4(1.0 - past.x, past.x, past.x, 1.0 - past.x) *
                         vec4(past.y, past.y, 1.0 - past.y, 1.0 - past.y) * (1.0001 - edge * edge);
    return key > pc.scale.w ? 1.0 : Apply(dot(weights, occlusion) / dot(weights, vec4(1.0)));
}
#else
// What the scene's colour is multiplied by where the occlusion before its last blur is centre.
float Light(vec4 centre) {
    if (Key(centre) > pc.scale.w) {
        return 1.0;
    }
    // As the blur's 8-bit target would hold it.
    float occlusion = clamp(Blur(centre, vec2(0.0, 1.0), pc.pass_terms.w), 0.0, 1.0);
    occlusion = round(occlusion * 255.0) / 255.0;
    return Apply(occlusion);
}
#endif
