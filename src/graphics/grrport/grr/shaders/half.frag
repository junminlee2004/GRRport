// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450

// The draws of the particles and effects at half the scene's size, after GR2port's
// particle_half.frag. DEPTH: a half pixel's depth, the farthest of the scene's 2x2 pixels under it,
// so that a particle in front of any of them draws. Else the half target over the scene: its colour,
// already multiplied by its cover, and in alpha the share of the scene that shows through. INK: then
// what the scene's alpha loses besides (half_target.glsl), whose own share is in alpha the same way.
layout(set = 0, binding = 0) uniform sampler2D source;

#ifdef DEPTH
void main() {
    const ivec2 last = textureSize(source, 0) - 1;
    const ivec2 corner = 2 * ivec2(gl_FragCoord.xy);
    const float a = texelFetch(source, min(corner, last), 0).r;
    const float b = texelFetch(source, min(corner + ivec2(1, 0), last), 0).r;
    const float c = texelFetch(source, min(corner + ivec2(0, 1), last), 0).r;
    const float d = texelFetch(source, min(corner + ivec2(1, 1), last), 0).r;
    gl_FragDepth = max(max(a, b), max(c, d));
}
#else
layout(location = 0) out vec4 target;

// Filtered by hand from the four texels around the pixel. Where all four still hold the clear
// value the scene keeps its pixel.
void main() {
    const ivec2 last = textureSize(source, 0) - 1;
    const vec2 at = 0.5 * gl_FragCoord.xy - 0.5;
    const ivec2 base = ivec2(floor(at));
    const vec2 weight = at - vec2(base);
    const vec4 c00 = texelFetch(source, clamp(base, ivec2(0), last), 0);
    const vec4 c10 = texelFetch(source, clamp(base + ivec2(1, 0), ivec2(0), last), 0);
    const vec4 c01 = texelFetch(source, clamp(base + ivec2(0, 1), ivec2(0), last), 0);
    const vec4 c11 = texelFetch(source, clamp(base + ivec2(1, 1), ivec2(0), last), 0);
    const vec4 empty = vec4(0.0, 0.0, 0.0, 1.0);
    if (c00 == empty && c10 == empty && c01 == empty && c11 == empty) {
        discard;
    }
    target = mix(mix(c00, c10, weight.x), mix(c01, c11, weight.x), weight.y);
#ifdef INK
    target.a = 1.0 - target.a;
#endif
}
#endif
