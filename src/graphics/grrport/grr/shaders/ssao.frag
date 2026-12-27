// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require

// SSAO's small passes, by PASS: 1 Minify_fso (a level from the one above, at SAO's rotated grid 2 p
// + ((p.y & 1) ^ 1, (p.x & 1) ^ 1)); 0 the first of them, from the scene's depth, with
// CreateCSZ_fso (the camera-space z of a depth: (x, y, d, 1) through the matrix's third and fourth
// columns); 2 Blur_fso (taps 2, 4, 6 and 8 pixels along the axis either side, weighed by distance
// and by how far their depth key lies from the centre's; the key kept); 3 the last of those, down,
// and Apply_fso in one (the occlusion's strength and offset, multiplied into the scene by the
// blend).
// The game's loads past an image read 0, as the sampler's border.
// HALF: 0 keeps the first of the four pixels, so that the level's texels lie evenly; 2 is every
// blur, and 3 Apply_fso alone.

#include "ssao_blur.glsl"

#if PASS == 3 && defined(HALF)
layout(set = 1, binding = 0) uniform sampler2D depth;
#endif

#if PASS < 2
layout(location = 0) out float target;
#else
layout(location = 0) out vec4 target;
#endif

void main() {
    const ivec2 pixel = ivec2(gl_FragCoord.xy);
#if PASS == 0 && defined(HALF)
    target = CameraZ(texelFetch(source, pixel * 2, 0).r);
#elif PASS < 2
    target = texelFetch(source, pixel * 2 + ivec2((pixel.y & 1) ^ 1, (pixel.x & 1) ^ 1), 0).r;
#if PASS == 0
    target = CameraZ(target);
#endif
#else
#if PASS == 3 && defined(HALF)
    const float light = Light(pixel, texelFetch(depth, pixel, 0).r);
#else
    const vec4 centre = texelFetch(source, pixel, 0);
#endif
#if PASS == 2
    if (Key(centre) > pc.scale.w) {
        target = centre;
        return;
    }
    target = vec4(Blur(centre, pc.pass_terms.xy, pc.pass_terms.z), centre.gba);
#else
#ifndef HALF
    const float light = Light(centre);
#endif
    if (light == 1.0) {
        discard; // the blend would change nothing
    }
    target = vec4(light, light, light, 1.0);
#endif
#endif
}
