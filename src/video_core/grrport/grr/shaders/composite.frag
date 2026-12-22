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
// The bloom, at a quarter of the game's lines, filtered.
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

// The scene's alpha so many of the game's 1080 lines across and down, which keeps the ink as thick
// at every size. The game leaves this texture's sampler repeating: past the edge lies the other
// side.
float Alpha(vec2 lines) {
    const vec2 size = vec2(textureSize(scene, 0));
    const vec2 uv = (gl_FragCoord.xy + lines * size.y / 1080.0) / size;
    return clamp(textureLod(scene, fract(uv), 0.0).a, 0.0, 1.0);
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
        const float across = Alpha(vec2(1.0, 0.0)) - Alpha(vec2(0.0, 1.0));
        const float down = Alpha(vec2(0.0)) - Alpha(vec2(1.0));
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
    // Into the screen's sRGB target, which the 2D pass draws over.
    target = vec4(clamp(colour, 0.0, 1.0), 1.0);
#endif
}
