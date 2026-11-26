// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require

// The game's composite (GfxRenderPassComposite_*_fso, FUN_00672380), from the scene in high range
// to the window: the ink contours where the scene's alpha changes between the pixel and its right,
// lower and lower right neighbours; the bloom, screened on, scaled where the mask marks a
// character; the exposure; the exposure curve on the luminance, or the characters' own factor; the
// tone curve; the colour correction; then sRGB, as the game's back buffer stores it.

layout(set = 0, binding = 0) uniform sampler2D scene;
layout(set = 0, binding = 1) uniform sampler2D character_mask;
// The bloom at a sixteenth of the scene's size, filtered.
layout(set = 0, binding = 3) uniform sampler2D bloom;

#define FRAME_SET 0
#define FRAME_BINDING 2
#include "frame.glsl"

layout(location = 0) out vec4 target;

// Scene::CompositeContour, Scene::CompositeBloom, Scene::CompositeTone, Scene::CompositeExposure
// and Scene::CompositeCorrection.
const uint CompositeContour = 1u;
const uint CompositeBloom = 2u;
const uint CompositeTone = 4u;
const uint CompositeExposure = 8u;
const uint CompositeCorrection = 0x10u;

float Alpha(ivec2 pixel) {
    return clamp(texelFetch(scene, min(pixel, textureSize(scene, 0) - 1), 0).a, 0.0, 1.0);
}

vec3 ToSrgb(vec3 linear) {
    return mix(linear * 12.92, 1.055 * pow(linear, vec3(1.0 / 2.4)) - 0.055,
               step(vec3(0.0031308), linear));
}

void main() {
    const ivec2 pixel = ivec2(gl_FragCoord.xy);
    const uint variant = frame.composite;
    const vec4 exposure = frame.composite_constants[0];
    const vec4 ink = frame.composite_constants[1];
    const vec4 tone = frame.composite_constants[3];
    const bool character = texelFetch(character_mask, pixel, 0).r > 0.5;
    vec3 colour = max(texelFetch(scene, pixel, 0).rgb, 0.0) * exposure.y;
    if ((variant & CompositeContour) != 0u) {
        const float across = Alpha(pixel + ivec2(1, 0)) - Alpha(pixel + ivec2(0, 1));
        const float down = Alpha(pixel) - Alpha(pixel + ivec2(1, 1));
        const float edge = min(1.0, exposure.z * (across * across + down * down));
        colour = mix(colour, ink.rgb, ink.a * edge);
    }
    if ((variant & CompositeBloom) != 0u) {
        const vec4 glow = frame.composite_constants[2];
        const vec2 uv = (vec2(pixel) + 0.5) / vec2(textureSize(scene, 0));
        const vec3 screened = glow.rgb * texture(bloom, uv).rgb * max(1.0 - colour, 0.0);
        colour += character ? screened * glow.a : screened;
    }
    colour *= exposure.x;
    float factor = character ? tone.z : 1.0;
    if ((variant & CompositeExposure) != 0u && !character) {
        const float luminance = dot(colour, vec3(0.299, 0.587, 0.114));
        factor = (1.0 + luminance * tone.w) / (1.0 + luminance);
    }
    colour = min(colour * factor, 1.0);
    if ((variant & CompositeTone) != 0u) {
        colour = tone.y * colour / (colour + tone.x);
    }
    if ((variant & CompositeCorrection) != 0u) {
        colour = frame.composite_constants[4].rgb * colour.r +
                 frame.composite_constants[5].rgb * colour.g +
                 frame.composite_constants[6].rgb * colour.b;
    }
#if POST
    // Into the anti-aliasing's sRGB source in linear light, with the luma of the colour as the
    // game's 8-bit sRGB back buffer holds it (GfxRenderPassPostAA_FXAA_CopyLuma_fso).
    colour = clamp(colour, 0.0, 1.0);
    const vec3 stored = round(ToSrgb(colour) * 255.0) / 255.0;
    const vec3 decoded = mix(stored / 12.92, pow((stored + 0.055) / 1.055, vec3(2.4)),
                             step(vec3(0.04045), stored));
    target = vec4(colour, dot(decoded, vec3(0.299, 0.587, 0.114)));
#else
    // The 2D pass's fade, blended in linear light as the game's sRGB back buffer blends it.
    colour = mix(clamp(colour, 0.0, 1.0), frame.fade.rgb, frame.fade.a);
    target = vec4(ToSrgb(clamp(colour, 0.0, 1.0)), 1.0);
#endif
}
