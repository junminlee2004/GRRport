// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450

// The game's composite (GfxRenderPassComposite_*_fso, FUN_00672380), from the scene in high range
// to the window: the ink contours where the scene's alpha changes between the pixel and its right,
// lower and lower right neighbours; the bloom, screened on, scaled where the mask marks a
// character; the exposure; the exposure curve on the luminance, or the characters' own factor; the
// tone curve; the colour correction; then sRGB, as the game's back buffer stores it. What the
// variant leaves out has constants that change nothing.
// GAIN: for an HDR window, the finished scene again, in linear light, with the factor in alpha that
// takes its light to the HDR picture's. TALL: for a scene of more than the game's 1080 lines.

// The scene repeats past its edges, as the game's sampler for the contours does.
layout(set = 0, binding = 0) uniform sampler2D scene;
layout(set = 0, binding = 1) uniform sampler2D character_mask;
// The bloom, at a quarter of the game's lines, filtered.
layout(set = 0, binding = 3) uniform sampler2D bloom;

#ifdef GAIN
layout(set = 1, binding = 0) uniform sampler2D finished;
#endif

// CompositeConstants in renderer.cpp.
layout(push_constant) uniform Constants {
    // The contours' colour times the exposure, and their alpha.
    vec4 ink;
    // The bloom's colour, and its scale on the characters.
    vec4 glow;
    // The correction's columns: what each channel adds to all three, and to itself besides, both
    // times the tone curve's scale.
    vec3 shared_light;
    float strength;
    vec3 own_light;
    float tone;
    // The exposure before the bloom and after it; the characters' factor and the exposure curve's
    // reciprocal squared white, both times the exposure after it.
    float before;
    float after;
    float character;
    float curve;
    // The scene's texel, and how many of its lines one of the game's 1080 takes.
    vec2 texel;
    float reach;
    // The display's peak in paper whites, at least 1.
    float peak;
} pc;

layout(location = 0) out vec4 target;

const vec3 Luma = vec3(0.299, 0.587, 0.114);

vec3 ToSrgb(vec3 linear) {
    return mix(1.055 * pow(linear, vec3(1.0 / 2.4)) - 0.055, linear * 12.92,
               lessThan(linear, vec3(0.0031308)));
}

float Unit(float x) {
    return clamp(x, 0.0, 1.0);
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
        const float w = pc.curve / pc.after;
        const float luminance = dot(colour, Luma) * pc.after;
        const float ratio = Brightest(colour) * pc.after / luminance;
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
    const vec2 uv = gl_FragCoord.xy * pc.texel;
    // Every read first, so that they wait at once.
    const float mask = texelFetch(character_mask, pixel, 0).r;
    const vec4 here = texelFetch(scene, pixel, 0);
#if !defined(TALL) && !defined(GAIN)
    // The alpha here (w), right of here (z), below (x) and below that right one (y).
    const vec4 near = textureGather(scene, uv + 0.5 * pc.texel, 3);
#endif
    const vec3 halo = textureLod(bloom, uv, 0.0).rgb;

    // The alpha one of the game's 1080 lines away: between those four up to 1080 lines, which keeps
    // the ink as thick at every size.
#if defined(TALL) || defined(GAIN)
    const vec2 far = uv + pc.reach * pc.texel;
    const float right = textureLod(scene, vec2(far.x, uv.y), 0.0).a;
    const float below = textureLod(scene, vec2(uv.x, far.y), 0.0).a;
    const float corner = textureLod(scene, far, 0.0).a;
#else
    const float right = mix(near.w, near.z, pc.reach);
    const float below = mix(near.w, near.x, pc.reach);
    const float corner = mix(right, mix(near.x, near.y, pc.reach), pc.reach);
#endif
    const float across = Unit(right) - Unit(below);
    const float down = Unit(here.a) - Unit(corner);
    const float edge = pc.ink.a * Unit(pc.strength * (across * across + down * down));
    vec3 colour = max(here.rgb, 0.0) * (pc.before - pc.before * edge) + pc.ink.rgb * edge;

    const bool character = mask > 0.5;
    const vec3 screened = pc.glow.rgb * halo * (character ? pc.glow.a : 1.0);
    colour += screened * clamp(1.0 - colour, 0.0, 1.0);
    const float luminance = min(dot(colour, Luma) * pc.after, 65504.0);
    const float curved = (pc.after + luminance * pc.curve) / (1.0 + luminance);
    const float factor = character ? pc.character : curved;
#ifdef GAIN
    const float gain = Gain(colour, factor, !character);
#endif
    colour = clamp(colour * factor, 0.0, 1.0);
    colour /= colour + pc.tone;
    colour = dot(colour, pc.shared_light) + colour * pc.own_light;
#ifdef GAIN
    // The gain fades where the finished scene is darker than this pixel's colour: at the edges the
    // anti-aliasing softened and under the effects drawn after it. That scene ends at 1, which the
    // correction can take the colour past.
    const vec3 shown = texelFetch(finished, pixel, 0).rgb;
    const float kept = Brightest(shown) / clamp(Brightest(colour), 1e-4, 1.0);
    target = vec4(shown, mix(1.0, gain, smoothstep(Knee, 1.0, kept)));
#elif defined(POST) && POST
    // Into the anti-aliasing's sRGB source in linear light, with the luma of the colour as the
    // game's 8-bit sRGB back buffer holds it (GfxRenderPassPostAA_FXAA_CopyLuma_fso).
    colour = clamp(colour, 0.0, 1.0);
    const vec3 stored = round(ToSrgb(colour) * 255.0) / 255.0;
    const vec3 decoded = mix(pow((stored + 0.055) / 1.055, vec3(2.4)), stored / 12.92,
                             lessThan(stored, vec3(0.04045)));
    target = vec4(colour, dot(decoded, Luma));
#else
    // Into the screen's sRGB target, which the 2D pass draws over.
    target = vec4(clamp(colour, 0.0, 1.0), 1.0);
#endif
}
