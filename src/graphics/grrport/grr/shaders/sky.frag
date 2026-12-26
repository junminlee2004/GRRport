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
// SKY 2: the occlusion (ssao.frag's PASS 3) and the fog over it in one blend, which adds the colour
// to the scene's times the alpha.

layout(set = 0, binding = 0) uniform sampler2D sky;
// SKY 0 draws in the pass that writes the depth, so it reads the scene's size from the mask.
#if SKY != 0
layout(set = 0, binding = 1) uniform sampler2D depth;
#endif
layout(set = 0, binding = 2) uniform sampler2D character_mask;

#define FRAME_SET 0
#define FRAME_BINDING 3
#include "frame.glsl"
#if SKY == 2
#define SSAO_SET 1
#include "ssao_blur.glsl"
#endif

layout(location = 0) out vec4 target;

void main() {
    const ivec2 pixel = ivec2(gl_FragCoord.xy);
#if SKY == 2
    const vec2 uv = gl_FragCoord.xy / vec2(pc.extent.xy);
#else
    const vec2 uv = gl_FragCoord.xy / vec2(textureSize(character_mask, 0));
#endif
    // Rows: the starts and the near plane; the reciprocal lengths and 1 - near / far; the fog's
    // colour; the sky's brightness, the characters' tone factor and the fog curve.
    const vec4 starts = frame.sky_constants[0];
    const vec4 lengths = frame.sky_constants[1];
    const vec4 sky_values = frame.sky_constants[3];
#if SKY == 0
    target = sky_values.x * texture(sky, uv);
#else
    const float at = texelFetch(depth, pixel, 0).r;
    const float z = starts.w / (1.0 - at * lengths.w);
    const float fog = clamp(lengths.x * z - starts.x * lengths.x, 0.0, 1.0);
    const float through = clamp(lengths.y * z - starts.y * lengths.y, 0.0, 1.0);
    const vec3 colour =
        mix(frame.sky_constants[2].rgb, sky_values.x * texture(sky, uv).rgb, through);
    const float alpha = sky_values.w * fog / (fog + sky_values.z);
#if SKY == 2
    // The gravity stones, drawn after the occlusion, take none.
    const vec4 centre = texelFetch(source, pixel, 0);
    const float light = Covered(centre, at) ? 1.0 : Light(centre);
#else
    const float light = 1.0;
#endif
    if (alpha == 0.0 && light == 1.0) {
        discard; // the blend would change nothing
    }
    // The mask holds less for an enemy (Scene::EnemyMask).
    const float character = step(0.5, texelFetch(character_mask, pixel, 0).r);
    const vec3 toned = colour * (1.0 - character * (1.0 - sky_values.y));
#if SKY == 2
    target = vec4(toned * alpha, light * (1.0 - alpha));
#else
    target = vec4(toned, alpha);
#endif
#endif
}
