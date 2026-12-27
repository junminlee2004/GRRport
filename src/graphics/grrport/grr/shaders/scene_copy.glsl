// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

// The scene's half-size copy at a place on the screen, filtered, the edge's texels past it. The
// game's copy holds 0 to 100 (GfxBlitClamp_fso): less, which blends that subtract leave in the
// scene, would come back in every frame a distortion draws with the copy of the one before.
// WHOLE: scene_copy is the scene itself, whose means of four texels the copy holds: one filtered
// read at their common corner.
#ifndef WHOLE
#define WHOLE false
#endif
vec3 CopyTexel(ivec2 texel) {
    if (!WHOLE) {
        return texelFetch(sampler2D(scene_copy, samplers[0]), texel, 0).rgb;
    }
    const vec2 size = vec2(textureSize(sampler2D(scene_copy, samplers[3]), 0));
    return textureLod(sampler2D(scene_copy, samplers[3]), vec2(2 * texel + 1) / size, 0.0).rgb;
}

vec3 Copy(vec2 at) {
    const ivec2 last = textureSize(sampler2D(scene_copy, samplers[0]), 0) / (WHOLE ? 2 : 1) - 1;
    const vec2 place = clamp(at, 0.0, 1.0) * vec2(last + 1) - 0.5;
    const vec2 part = fract(place);
    vec3 sum = vec3(0.0);
    for (int i = 0; i < 4; i++) {
        const ivec2 corner = ivec2(i & 1, i >> 1);
        const ivec2 texel = clamp(ivec2(floor(place)) + corner, ivec2(0), last);
        const vec2 share = mix(1.0 - part, part, vec2(corner));
        sum += share.x * share.y * clamp(CopyTexel(texel), 0.0, 100.0);
    }
    return sum;
}
