// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

// The upscaled picture sharpened on its sRGB encoding by the RCAS filter of AMD FidelityFX FSR 1
// (MIT license), with its noise removal.

layout(set = 0, binding = 0) uniform sampler2D upscaled;

layout(push_constant) uniform Constants {
    // From above 0 to 1, RCAS's strongest.
    float strength;
};

// The strongest negative lobe that keeps the filter's weights positive.
const float LobeLimit = 0.25 - 1.0 / 16.0;
// Keeps the limiters finite on a ring of pure black or white.
const float Smallest = 1.0 / 65536.0;

vec3 Encoded(vec3 colour) {
    const vec3 light = clamp(colour, 0.0, 1.0);
    return mix(1.055 * pow(light, vec3(1.0 / 2.4)) - 0.055, light * 12.92,
               lessThanEqual(light, vec3(0.0031308)));
}

vec3 Decoded(vec3 encoded) {
    return mix(pow((encoded + 0.055) / 1.055, vec3(2.4)), encoded / 12.92,
               lessThanEqual(encoded, vec3(0.04045)));
}

vec3 Neighbour(ivec2 pixel, ivec2 last) {
    return Encoded(texelFetch(upscaled, clamp(pixel, ivec2(0), last), 0).rgb);
}

// Twice the luma, as RCAS weighs it.
float Luma(vec3 colour) {
    return 0.5 * colour.b + 0.5 * colour.r + colour.g;
}

vec4 Sharpened(ivec2 pixel, ivec2 size) {
    const ivec2 last = size - 1;
    const vec4 colour = texelFetch(upscaled, pixel, 0);
    const vec3 e = Encoded(colour.rgb);
    const vec3 b = Neighbour(pixel + ivec2(0, -1), last);
    const vec3 d = Neighbour(pixel + ivec2(-1, 0), last);
    const vec3 f = Neighbour(pixel + ivec2(1, 0), last);
    const vec3 h = Neighbour(pixel + ivec2(0, 1), last);

    const float b_luma = Luma(b);
    const float d_luma = Luma(d);
    const float e_luma = Luma(e);
    const float f_luma = Luma(f);
    const float h_luma = Luma(h);
    const float high = max(max(max(b_luma, d_luma), e_luma), max(f_luma, h_luma));
    const float low = min(min(min(b_luma, d_luma), e_luma), min(f_luma, h_luma));
    const float noise =
        clamp(abs(0.25 * (b_luma + d_luma + f_luma + h_luma) - e_luma) / max(high - low, Smallest),
              0.0, 1.0);

    const vec3 ring_low = min(min(b, d), min(f, h));
    const vec3 ring_high = max(max(b, d), max(f, h));
    const vec3 hit_low = ring_low / max(4.0 * ring_high, vec3(Smallest));
    const vec3 hit_high = (1.0 - ring_high) / min(4.0 * ring_low - 4.0, vec3(-Smallest));
    const vec3 lobes = max(-hit_low, hit_high);
    const float lobe = max(-LobeLimit, min(max(lobes.r, max(lobes.g, lobes.b)), 0.0)) * strength *
                       (1.0 - 0.5 * noise);

    const vec3 sharpened = (lobe * (b + d + f + h) + e) / (4.0 * lobe + 1.0);
    return vec4(Decoded(clamp(sharpened, 0.0, 1.0)), colour.a);
}
