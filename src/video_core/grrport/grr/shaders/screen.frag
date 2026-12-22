// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require

// The game's 2D pixel programs over the screen's sRGB target, as over its sRGB back buffer:
// ScreenColor_fso (the colour), ScreenTexture_fso and ScreenTextureGamma_fso (the texture, its
// colour raised to 2.2), and the ComicDemo programs, which premultiply their colour: Color (the
// vertex's), Map1 (the texture filtered by a cubic B-spline from four bilinear samples, times the
// colour; constant 4 below 0 sets the alpha to its negation and, with constant 5 at 1, raises the
// colour to 2.2; else it scales the alpha), Ramp (constants 4 to 15 by the stops 16 to 18 along u,
// 1 - v or the distance from the centre, by constant 19, times the colour) and Text (a glyph, with
// an outline of colour 0 to 2 and strength 3 from the 8 neighbours constants 4 and 5 away, its
// alpha raised to 1 / 2.2). Colmat variants put the premultiplied colour through the colour matrix
// (constants 40 to 55, scaled by 56, plus the colour times 57); Masked ones draw only where the
// comic's mask lies between constants 0 and 1 (8 and 9 for text); Scissor ones only within the
// rectangle of constants 12 to 15, in the game's pixels. A movie's texture is its planes; a
// comic's backdrop is the held frame (the frame the game captured).

#include "screen.glsl"

layout(set = 0, binding = 2) uniform texture2D textures[];
layout(set = 1, binding = 2) uniform sampler2D mask;
layout(set = 1, binding = 3) uniform sampler repeat_sampler;
layout(set = 1, binding = 4) uniform sampler clamp_sampler;
layout(set = 1, binding = 6) uniform sampler repeat_point_sampler;
layout(set = 1, binding = 7) uniform sampler clamp_point_sampler;
layout(set = 1, binding = 8) uniform sampler2D held;

// 1 / the target's size, and the game's pixels per target pixel.
layout(push_constant) uniform Constants {
    vec4 pixel;
} pc;

layout(location = 0) in vec2 uv;
layout(location = 1) in vec4 colour;
layout(location = 2) flat in uint draw_index;

layout(location = 0) out vec4 target;

// A texture as the draw's S# reads it: repeated or clamped, filtered or by point, its first level.
vec4 SampleTexture(uint descriptor, uint bits, vec2 at) {
    if (descriptor == TextureHeld) {
        return textureLod(held, at, 0.0);
    }
    switch (bits & (SamplerClamp | SamplerPoint)) {
    case SamplerClamp:
        return textureLod(sampler2D(textures[nonuniformEXT(descriptor)], clamp_sampler), at, 0.0);
    case SamplerPoint:
        return textureLod(sampler2D(textures[nonuniformEXT(descriptor)], repeat_point_sampler), at,
                          0.0);
    case SamplerClamp | SamplerPoint:
        return textureLod(sampler2D(textures[nonuniformEXT(descriptor)], clamp_point_sampler), at,
                          0.0);
    default:
        return textureLod(sampler2D(textures[nonuniformEXT(descriptor)], repeat_sampler), at, 0.0);
    }
}

vec4 Plane(uint descriptor, vec2 at) {
    return textureLod(sampler2D(textures[nonuniformEXT(descriptor)], clamp_sampler), at, 0.0);
}

// A movie's frame as MovieTexture_fso draws it into the texture the game samples: its planes, Y
// (the draw's luma) and Cb, Cr (its texture), video range, into RGB with its rounded BT.601 matrix.
vec4 Movie(Draw d, vec2 at) {
    const vec2 crop = unpackUnorm2x16(d.crop);
    const vec2 plane = vec2(mix(crop.x, crop.y, at.x), at.y);
    const float luma = 1.1643 * Plane(d.luma, plane).r - 1.1643 / 16.0;
    const vec2 chroma = Plane(d.texture, plane).rg - 0.5;
    return clamp(vec4(luma + 1.5958 * chroma.y, luma - 0.39173 * chroma.x - 0.8129 * chroma.y,
                      luma + 2.017 * chroma.x, 1.0),
                 0.0, 1.0);
}

vec4 Sample(Draw d, vec2 at) {
    return d.luma != 0u ? Movie(d, at) : SampleTexture(d.texture, d.sampler_bits, at);
}

vec2 Size(Draw d) {
    if (d.texture == TextureHeld) {
        return vec2(textureSize(held, 0));
    }
    if (d.luma != 0u) {
        const vec2 crop = unpackUnorm2x16(d.crop);
        const ivec2 plane =
            textureSize(sampler2D(textures[nonuniformEXT(d.luma)], clamp_sampler), 0);
        return vec2(plane) * vec2(crop.y - crop.x, 1.0);
    }
    return vec2(textureSize(sampler2D(textures[nonuniformEXT(d.texture)], repeat_sampler), 0));
}

// ComicDemoMap1Bicubic_fso's filter: the B-spline's four weights along each axis paired into two
// bilinear samples.
vec4 Bicubic(Draw d, vec2 at) {
    const vec2 size = Size(d);
    const vec2 texel = at * size;
    const vec2 centre = floor(texel - 0.5) + 0.5;
    const vec2 b = texel - centre;
    const vec2 a = 1.0 - b;
    const vec2 a3 = a * a * a;
    const vec2 b3 = b * b * b;
    const vec2 w1 = (3.0 * b3 - 6.0 * b * b + 4.0) / 6.0;
    const vec2 w2 = (3.0 * a3 - 6.0 * a * a + 4.0) / 6.0;
    const vec2 high = w2 + b3 / 6.0;
    const vec2 low = a3 / 6.0 + w1;
    const vec2 high_at = (centre + 1.0 + (b3 / 6.0) / high) / size;
    const vec2 low_at = (centre - 1.0 + w1 / low) / size;
    const vec4 top = high.x * Sample(d, high_at) + low.x * Sample(d, vec2(low_at.x, high_at.y));
    const vec4 bottom = high.x * Sample(d, vec2(high_at.x, low_at.y)) + low.x * Sample(d, low_at);
    return high.y * top + low.y * bottom;
}

vec4 Ramp(uint c, vec2 at) {
    const float mode = Constant(c, 19u);
    const float t = mode < 2.5 ? at.x : mode < 3.5 ? 1.0 - at.y : length(at - 0.5);
    const vec4 stops = Constant4(c, 16u);
    if (t <= stops.x) {
        return Constant4(c, 4u);
    }
    if (t <= stops.y) {
        return mix(Constant4(c, 4u), Constant4(c, 8u), (t - stops.x) / (stops.y - stops.x));
    }
    if (t <= stops.z) {
        return mix(Constant4(c, 8u), Constant4(c, 12u), (t - stops.y) / (stops.z - stops.y));
    }
    return Constant4(c, 12u);
}

vec4 Text(Draw d, uint c) {
    const vec2 step = vec2(Constant(c, 4u), Constant(c, 5u));
    const float glyph = Sample(d, uv).b;
    vec3 rgb = glyph * colour.rgb;
    float alpha = glyph;
    if (step.x != 0.0 || step.y != 0.0) {
        float outline = 0.0;
        for (int y = -1; y <= 1; y++) {
            for (int x = -1; x <= 1; x++) {
                if (x != 0 || y != 0) {
                    outline += Sample(d, uv + vec2(x, y) * step).b;
                }
            }
        }
        const float strength = Constant(c, 3u) * min(outline, 1.0);
        rgb += vec3(Constant(c, 0u), Constant(c, 1u), Constant(c, 2u)) * strength;
        alpha = min(glyph + strength, 1.0);
    }
    return clamp(vec4(rgb, pow(alpha, 1.0 / 2.2)) * colour.a, 0.0, 1.0);
}

vec4 Colmat(uint c, vec4 p) {
    const mat4 matrix = mat4(Constant4(c, 40u), Constant4(c, 44u), Constant4(c, 48u),
                             Constant4(c, 52u));
    return clamp(Constant(c, 56u) * (matrix * p) + Constant(c, 57u) * p, 0.0, 1.0);
}

void main() {
    const Draw d = draws[draw_index];
    const uint pixel = (d.programs >> 8) & 0xffu;
    const uint kind = pixel & 0xfu;
    const uint c = d.pixel_constants;
    if ((pixel & PixelMasked) != 0u) {
        const float value = texture(mask, gl_FragCoord.xy * pc.pixel.xy).r;
        const uint range = kind == PixelText ? 8u : 0u;
        if (value <= Constant(c, range) || value >= Constant(c, range + 1u)) {
            discard;
        }
    }
    if ((pixel & PixelScissor) != 0u) {
        const vec2 at = gl_FragCoord.xy * pc.pixel.zw;
        const vec4 box = Constant4(c, 12u);
        if (at.x < box.x || at.x > box.x + box.z || at.y < box.y || at.y > box.y + box.w) {
            discard;
        }
    }
    vec4 p;
    switch (kind) {
    case PixelColour:
        target = clamp(colour, 0.0, 1.0);
        return;
    case PixelTexture:
        target = clamp(Sample(d, uv), 0.0, 1.0);
        return;
    case PixelTextureGamma: {
        vec2 at = uv;
        // A movie, 16:9, fills the screen of any shape in the game: here it has bars beside it.
        const float wide = pc.pixel.y / pc.pixel.x * (9.0 / 16.0);
        if (d.luma != 0u && abs(wide - 1.0) > 0.01) {
            at = (uv - 0.5) * vec2(max(wide, 1.0), max(1.0 / wide, 1.0)) + 0.5;
            if (clamp(at, 0.0, 1.0) != at) {
                target = vec4(0.0, 0.0, 0.0, 1.0);
                return;
            }
        }
        const vec4 texel = Sample(d, at);
        target = clamp(vec4(pow(texel.rgb, vec3(2.2)), texel.a), 0.0, 1.0);
        return;
    }
    case PixelText:
        target = Text(d, c);
        return;

    case PixelMap1: {
        vec4 texel = Bicubic(d, uv) * colour;
        const float k = Constant(c, 4u);
        float alpha = k * texel.a;
        if (k < 0.0) {
            alpha = -k;
            if (Constant(c, 5u) == 1.0) {
                texel.rgb = pow(texel.rgb, vec3(2.2));
            }
        }
        p = vec4(texel.rgb * alpha, alpha);
        break;
    }
    case PixelRamp: {
        const vec4 ramp = Ramp(c, uv);
        p = vec4(ramp.rgb * ramp.a, ramp.a) * colour;
        break;
    }
    default:
        p = vec4(colour.rgb * colour.a, colour.a);
        break;
    }
    target = (pixel & PixelColmat) != 0u ? Colmat(c, p) : clamp(p, 0.0, 1.0);
}
