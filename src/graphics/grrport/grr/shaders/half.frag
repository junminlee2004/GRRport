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

// Filtered by the sampler. Where the texels around the pixel still hold the clear value the scene
// keeps its pixel.
void main() {
    target = textureLod(source, 0.5 * gl_FragCoord.xy / vec2(textureSize(source, 0)), 0.0);
    if (target == vec4(0.0, 0.0, 0.0, 1.0)) {
        discard;
    }
#ifdef INK
    target.a = 1.0 - target.a;
#endif
}
#endif
