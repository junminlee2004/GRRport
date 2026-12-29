// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require

// The game's sky pass (FUN_006759f0), over the whole scene after its opaque draws. SKY 0
// (GfxRenderPassSky_fso): the sky's target times the sky's brightness, drawn behind the scene's
// depth. The fog (GfxRenderPassSkyFog_fso, fog.glsl) the scene's draws take themselves. SKY 1: the
// fog over the clear colour, where nothing is drawn. SKY 2: the occlusion (ssao.frag's PASS 3),
// which the game lays under the fog, over the scene with the fog in it, in a blend that adds the
// colour to the scene's times the alpha.

layout(set = 0, binding = 0) uniform sampler2D sky;
#if SKY == 2
layout(set = 0, binding = 1) uniform sampler2D depth;
layout(set = 0, binding = 2) uniform sampler2D character_mask;
#endif

#define FRAME_SET 0
#define FRAME_BINDING 3
#include "frame.glsl"
#include "fog.glsl"
#if SKY == 2
#define SSAO_SET 1
// One step of the occlusion's 8 bits shows on no screen, and most open ground holds it.
#define UNSEEN 0.9965
#include "ssao_blur.glsl"
#endif

layout(location = 0) out vec4 target;
#if SKY == 1
layout(location = 1) out float mask;
#endif

void main() {
#if SKY == 0
    target = frame.sky_constants[3].x * textureLod(sky, gl_FragCoord.xy * frame.pixel, 0.0);
#elif SKY == 1
    const vec4 fog = Fog(Along(1.0));
    target = vec4(mix(frame.clear_colour, fog.rgb, fog.a), 0.0);
    mask = 0.0;
#else
    const ivec2 pixel = ivec2(gl_FragCoord.xy);
#ifdef HALF
    const float light = Light(pixel, depth);
    const float drawn = texelFetch(character_mask, pixel, 0).r;
#else
    const float light = Light(texelFetch(source, pixel, 0));
#endif
    if (light > UNSEEN) {
        discard;
    }
#ifndef HALF
    const float drawn = texelFetch(character_mask, pixel, 0).r;
#endif
    const vec4 fog = Fog(Distance(texelFetch(depth, pixel, 0).r));
    const vec3 toned = Toned(fog.rgb, drawn);
    target = vec4(toned * (fog.a * (1.0 - light)), light);
#endif
}
