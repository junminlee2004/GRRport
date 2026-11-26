// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require

// SSAO's small passes, by PASS: 0 CreateCSZ_fso (the camera-space z of each pixel from the scene's
// depth: (x, y, d, 1) through the matrix's third and fourth columns, x and y the pixel's centre);
// 1 Minify_fso (a level from the one above, at SAO's rotated grid 2 p + ((p.y & 1) ^ 1, (p.x & 1) ^
// 1)); 2 Blur_fso (taps 2, 4, 6 and 8 pixels along the axis either side, weighed by distance and by
// how far their depth key lies from the centre's; the key kept); 3 Apply_fso (the occlusion's
// strength and offset, multiplied into the scene by the blend). The game's loads past an image read
// 0, as these do.

#include "ssao.glsl"

#if PASS < 2
layout(location = 0) out float target;
#else
layout(location = 0) out vec4 target;
#endif

vec4 Load(ivec2 at) {
    const ivec2 size = textureSize(source, 0);
    if (any(lessThan(at, ivec2(0))) || any(greaterThanEqual(at, size))) {
        return vec4(0.0);
    }
    return texelFetch(source, at, 0);
}

// The depth key a blurred texel keeps in green and blue.
float Key(vec4 texel) {
    return texel.g * (256.0 / 257.0) + texel.b * (1.0 / 257.0);
}

void main() {
    const ivec2 pixel = ivec2(gl_FragCoord.xy);
#if PASS == 0
    const vec4 at = vec4(gl_FragCoord.xy, Load(pixel).r, 1.0);
    target = dot(at, pc.z_column) / dot(at, pc.w_column);
#elif PASS == 1
    target = Load(pixel * 2 + ivec2((pixel.y & 1) ^ 1, (pixel.x & 1) ^ 1)).r;
#elif PASS == 2
    const float weights[4] = float[4](0.44489, 0.42265, 0.39290, 0.36297);
    const vec4 centre = Load(pixel);
    const float key = Key(centre);
    float sum = centre.r * 0.15317;
    float total = 0.15317;
    for (int r = 1; r <= 4; r++) {
        for (int side = -1; side <= 1; side += 2) {
            const vec4 tap = Load(ivec2(vec2(pixel) + pc.pass_terms.xy * float(2 * r * side)));
            const float edge = min(1.0, pc.pass_terms.z * abs(Key(tap) - key));
            const float weight = weights[r - 1] * (1.0 - edge * edge);
            sum += weight * tap.r;
            total += weight;
        }
    }
    target = vec4(sum / (total + 0.0001), centre.gba);
#else
    const float occlusion = Load(pixel).r;
    const float light =
        (clamp(pc.pass_terms.x * (occlusion - 1.0) + 1.0, 0.0, 1.0) + pc.pass_terms.y) *
        pc.pass_terms.z;
    target = vec4(light, light, light, 1.0);
#endif
}
