// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

// SSAO's blur, and its last, down, with Apply_fso.

#include "ssao.glsl"

// The depth key a blurred texel keeps in green and blue.
float Key(vec4 texel) {
    return texel.g * (256.0 / 257.0) + texel.b * (1.0 / 257.0);
}

// The centre's occlusion with its taps' along the axis.
float Blur(vec4 centre, vec2 axis, float edge_factor) {
    const float weights[4] = float[4](0.44489, 0.42265, 0.39290, 0.36297);
    const float key = Key(centre);
    float sum = centre.r * 0.15317;
    float total = 0.15317;
    const vec2 texel = intBitsToFloat(pc.extent.zw);
    const vec2 uv = gl_FragCoord.xy * texel;
    const vec2 pixel_along = axis * texel;
    for (int r = 1; r <= 4; r++) {
        for (int side = -1; side <= 1; side += 2) {
            const vec4 tap = textureLod(source, uv + pixel_along * float(2 * r * side), 0.0);
            const float edge = clamp(edge_factor * abs(Key(tap) - key), 0.0, 1.0);
            const float weight = weights[r - 1] * (1.0 - edge * edge);
            sum += weight * tap.r;
            total += weight;
        }
    }
    return sum / (total + 0.0001);
}

// What the scene's colour is multiplied by where the occlusion before its last blur is centre.
float Light(vec4 centre) {
    if (Key(centre) > pc.scale.w) {
        return 1.0;
    }
    // As the blur's 8-bit target would hold it.
    float occlusion = clamp(Blur(centre, vec2(0.0, 1.0), pc.pass_terms.w), 0.0, 1.0);
    occlusion = round(occlusion * 255.0) / 255.0;
    return (clamp(pc.pass_terms.x * (occlusion - 1.0) + 1.0, 0.0, 1.0) + pc.pass_terms.y) *
           pc.pass_terms.z;
}

// Whether something was drawn over the pixel since the occlusion was made: its depth's key is not
// the one centre keeps (ssao_gen.frag), by more than the targets round it.
bool Covered(vec4 centre, float depth) {
    const float key = clamp(CameraZ(gl_FragCoord.xy, depth) * pc.scale.y, 0.0, 1.0) * 256.0;
    const vec2 halves = vec2(floor(key) / 256.0, key - floor(key));
    return any(greaterThan(abs(centre.gb - halves), vec2(0.75 / 255.0)));
}
