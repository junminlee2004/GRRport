// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require

// The game's composite (GfxRenderPassComposite_*_fso, FUN_00672380), from the scene in high range
// to the window: the ink contours where the scene's alpha changes between the pixel and its right,
// lower and lower right neighbours; the bloom, screened on, scaled where the mask marks a
// character; the exposure; the exposure curve on the luminance, or the characters' own factor; the
// tone curve; the colour correction; then sRGB, as the game's back buffer stores it.
// GAIN: for an HDR window, the finished scene again, in linear light, with the factor in alpha that
// takes its light to the HDR picture's.

layout(set = 0, binding = 0) uniform sampler2D scene;
layout(set = 0, binding = 1) uniform sampler2D character_mask;
// The bloom, at a quarter of the game's lines, filtered.
layout(set = 0, binding = 3) uniform sampler2D bloom;

#define FRAME_SET 0
#define FRAME_BINDING 2
#include "frame.glsl"

#ifdef GAIN
layout(set = 1, binding = 0) uniform sampler2D finished;

layout(push_constant) uniform Constants {
    // The display's peak in paper whites, at least 1.
    float peak;
} pc;
#endif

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
    return mix(1.055 * pow(linear, vec3(1.0 / 2.4)) - 0.055, linear * 12.92,
               lessThan(linear, vec3(0.0031308)));
}

#ifdef GAIN
// Below the knee the HDR picture is the SDR one.
const float Knee = 0.8;

float Brightest(vec3 c) {
    return max(max(c.r, c.g), c.b);
}

// The gain of a scene colour before the exposure curve, which scales it by factor. From the knee
// on, its brightest channel goes on towards the peak at the curve's slope there, where the game's
// flattens and ends at 1.
float Gain(vec3 colour, float factor, bool curved) {
    const float toned = Brightest(colour) * factor;
    if (toned <= Knee) {
        return 1.0;
    }
    float rise = toned - Knee;
    if (curved) {
        // The curve (l + w l^2) / (1 + l) of the luminance l, solved for the knee.
        const float w = frame.composite_constants[3].w;
        const float luminance = dot(colour, vec3(0.299, 0.587, 0.114));
        const float ratio = Brightest(colour) / luminance;
        const float k = Knee / ratio;
        const float knee = 2.0 * k / (1.0 - k + sqrt((1.0 - k) * (1.0 - k) + 4.0 * w * k));
        const float slope =
            ratio * (1.0 + w * knee * (2.0 + knee)) / ((1.0 + knee) * (1.0 + knee));
        rise = slope * (luminance - knee);
    }
    const float room = pc.peak - Knee;
    return max((Knee + room * (1.0 - exp(-rise / room))) / min(toned, 1.0), 1.0);
}
#endif

void main() {
    const ivec2 pixel = ivec2(gl_FragCoord.xy);
    const uint variant = frame.composite;
    const vec4 exposure = frame.composite_constants[0];
    const vec4 ink = frame.composite_constants[1];
    const vec4 tone = frame.composite_constants[3];
    const bool character = texelFetch(character_mask, pixel, 0).r > 0.5;
    const vec4 here = texelFetch(scene, pixel, 0);
    vec3 colour = max(here.rgb, 0.0) * exposure.y;
    if ((variant & CompositeContour) != 0u) {
        const float across = Alpha(vec2(1.0, 0.0)) - Alpha(vec2(0.0, 1.0));
        const float down = clamp(here.a, 0.0, 1.0) - Alpha(vec2(1.0));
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
#ifdef GAIN
    const float gain =
        Gain(colour, factor, (variant & CompositeExposure) != 0u && !character);
#endif
    colour = min(colour * factor, 1.0);
    if ((variant & CompositeTone) != 0u) {
        colour = tone.y * colour / (colour + tone.x);
    }
    if ((variant & CompositeCorrection) != 0u) {
        colour = frame.composite_constants[4].rgb * colour.r +
                 frame.composite_constants[5].rgb * colour.g +
                 frame.composite_constants[6].rgb * colour.b;
    }
#ifdef GAIN
    // The gain fades where the finished scene is darker than this pixel's colour: at the edges the
    // anti-aliasing softened and under the effects drawn after it. That scene ends at 1, which the
    // correction can take the colour past.
    const vec3 shown = texelFetch(finished, pixel, 0).rgb;
    const float kept = Brightest(shown) / clamp(Brightest(colour), 1e-4, 1.0);
    target = vec4(shown, mix(1.0, gain, smoothstep(Knee, 1.0, kept)));
#elif POST
    // Into the anti-aliasing's sRGB source in linear light, with the luma of the colour as the
    // game's 8-bit sRGB back buffer holds it (GfxRenderPassPostAA_FXAA_CopyLuma_fso).
    colour = clamp(colour, 0.0, 1.0);
    const vec3 stored = round(ToSrgb(colour) * 255.0) / 255.0;
    const vec3 decoded = mix(pow((stored + 0.055) / 1.055, vec3(2.4)), stored / 12.92,
                             lessThan(stored, vec3(0.04045)));
    target = vec4(colour, dot(decoded, vec3(0.299, 0.587, 0.114)));
#else
    // Into the screen's sRGB target, which the 2D pass draws over.
    target = vec4(clamp(colour, 0.0, 1.0), 1.0);
#endif
}
