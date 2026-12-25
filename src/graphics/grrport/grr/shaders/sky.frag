// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require

// The game's sky pass (FUN_006759f0), over the whole scene after its opaque draws. SKY 0
// (GfxRenderPassSky_fso): the sky's target times the sky's brightness, drawn behind the scene's
// depth. With the fog, SKY 1 (GfxRenderPassSkyFog_fso): from the scene's depth, the distance z
// along the view; the fog's colour, mixed to the sky by how far z is past where the sky shows
// through, blended over the scene by the fog curve of how far z is past where the fog starts. On
// a character the colour is times the characters' tone factor, which the composite divides out.
// SKY 2 (GfxRenderPassSkyContourAlpha_fso): 1 less how far z is past where the ink contours fade,
// which the scene's alpha, the contours' signal, is multiplied by.

layout(set = 0, binding = 0) uniform sampler2D sky;
// SKY 0 draws in the pass that writes the depth, so it reads the scene's size from the mask.
#if SKY != 0
layout(set = 0, binding = 1) uniform sampler2D depth;
#endif
layout(set = 0, binding = 2) uniform sampler2D character_mask;

#define FRAME_SET 0
#define FRAME_BINDING 3
#include "frame.glsl"

layout(location = 0) out vec4 target;

void main() {
    const ivec2 pixel = ivec2(gl_FragCoord.xy);
    const vec2 uv = gl_FragCoord.xy / vec2(textureSize(character_mask, 0));
    // Rows: the starts and the near plane; the reciprocal lengths and 1 - near / far; the fog's
    // colour; the sky's brightness, the characters' tone factor and the fog curve.
    const vec4 starts = frame.sky_constants[0];
    const vec4 lengths = frame.sky_constants[1];
    const vec4 sky_values = frame.sky_constants[3];
#if SKY == 0
    target = sky_values.x * texture(sky, uv);
#else
    const float z = starts.w / (1.0 - texelFetch(depth, pixel, 0).r * lengths.w);
#if SKY == 1
    const float fog = clamp(lengths.x * z - starts.x * lengths.x, 0.0, 1.0);
    const float through = clamp(lengths.y * z - starts.y * lengths.y, 0.0, 1.0);
    const vec3 colour =
        mix(frame.sky_constants[2].rgb, sky_values.x * texture(sky, uv).rgb, through);
    const float alpha = sky_values.w * fog / (fog + sky_values.z);
    if (alpha == 0.0) {
        discard; // the blend would change nothing
    }
    // The mask holds less for an enemy (Scene::EnemyMask).
    const float character = step(0.5, texelFetch(character_mask, pixel, 0).r);
    target = vec4(colour * (1.0 - character * (1.0 - sky_values.y)), alpha);
#else
    const float ink = 1.0 - clamp(lengths.z * z - starts.z * lengths.z, 0.0, 1.0);
    if (ink == 1.0) {
        discard; // the blend would change nothing
    }
    target = vec4(0.0, 0.0, 0.0, ink);
#endif
#endif
}
