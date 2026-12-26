// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require

// SSAO's small passes, by PASS: 0 CreateCSZ_fso (the camera-space z of each pixel from the scene's
// depth: (x, y, d, 1) through the matrix's third and fourth columns, x and y the pixel's centre);
// 1 Minify_fso (a level from the one above, at SAO's rotated grid 2 p + ((p.y & 1) ^ 1, (p.x & 1) ^
// 1)); 2 Blur_fso (taps 2, 4, 6 and 8 pixels along the axis either side, weighed by distance and by
// how far their depth key lies from the centre's; the key kept); 3 the last of those, down, and
// Apply_fso in one (the occlusion's strength and offset, multiplied into the scene by the blend).
// The game's loads past an image read 0, as the sampler's border.

#include "ssao.glsl"

#if PASS < 2
layout(location = 0) out float target;
#else
layout(location = 0) out vec4 target;
#endif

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

void main() {
    const ivec2 pixel = ivec2(gl_FragCoord.xy);
#if PASS == 0
    const vec4 at = vec4(gl_FragCoord.xy, texelFetch(source, pixel, 0).r, 1.0);
    // A driver that rounds this one way now and another way later makes far walls flicker.
    precise float up = at.x * pc.z_column.x + at.y * pc.z_column.y +
                       at.z * pc.z_column.z + pc.z_column.w;
    precise float below = at.x * pc.w_column.x + at.y * pc.w_column.y +
                          at.z * pc.w_column.z + pc.w_column.w;
    precise float z = up / below;
    target = z;
#elif PASS == 1
    target = texelFetch(source, pixel * 2 + ivec2((pixel.y & 1) ^ 1, (pixel.x & 1) ^ 1), 0).r;
#else
    const vec4 centre = texelFetch(source, pixel, 0);
#if PASS == 2
    if (Key(centre) > pc.scale.w) {
        target = centre;
        return;
    }
    target = vec4(Blur(centre, pc.pass_terms.xy, pc.pass_terms.z), centre.gba);
#else
    if (Key(centre) > pc.scale.w) {
        discard;
    }
    // As the blur's 8-bit target would hold it.
    float occlusion = clamp(Blur(centre, vec2(0.0, 1.0), pc.pass_terms.w), 0.0, 1.0);
    occlusion = round(occlusion * 255.0) / 255.0;
    const float light =
        (clamp(pc.pass_terms.x * (occlusion - 1.0) + 1.0, 0.0, 1.0) + pc.pass_terms.y) *
        pc.pass_terms.z;
    if (light == 1.0) {
        discard; // the blend would change nothing
    }
    target = vec4(light, light, light, 1.0);
#endif
#endif
}
