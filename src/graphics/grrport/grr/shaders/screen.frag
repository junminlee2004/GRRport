// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require

// The game's 2D pixel programs over the screen's sRGB target, as over its sRGB back buffer:
// ScreenColor_fso (the colour), ScreenTexture_fso and ScreenTextureGamma_fso (the texture, its
// colour raised to 2.2), and the ComicDemo programs, which premultiply their colour: Color (the
// vertex's), Map1 (the texture smoothed, times the colour; constant 4 below 0 sets the alpha to its
// negation and, with constant 5 at 1, raises the colour to 2.2; else it scales the alpha), Ramp
// (constants 4 to 15 by the stops 16 to 18 along u, 1 - v or the distance from the centre, by
// constant 19, times the colour) and Text (a glyph, with an outline of colour 0 to 2 and strength 3
// from the 8 neighbours constants 4 and 5 away, its alpha raised to 1 / 2.2). Colmat variants put
// the premultiplied colour through the colour matrix (constants 40 to 55, scaled by 56, plus the
// colour times 57); Masked ones draw only where the comic's mask lies between constants 0 and 1 (8
// and 9 for text); Scissor ones only within the rectangle of constants 12 to 15, in the game's
// pixels. A movie's texture is its planes; a comic's backdrop is the held frame (the frame the game
// captured).

#include "screen.glsl"

// The program (Scene::ScreenPixel*) and what it samples, or the draw's: a pipeline that does all
// draws stands in while a program's own is made.
const uint OfDraw = 0xffffffffu;
const uint SourceTexture = 0u;
const uint SourceMovie = 1u;
const uint SourceHeld = 2u;
layout(constant_id = 0) const uint FixedProgram = OfDraw;
layout(constant_id = 1) const uint FixedSource = OfDraw;
// Which pixels the draw's blend leaves as they are: none, those of 0, or those of alpha 0.
layout(constant_id = 2) const uint Leaves = 0u;

layout(set = 0, binding = 2) uniform texture2D textures[];
layout(set = 1, binding = 2) uniform sampler2D mask;
// By Scene::ScreenSampler bits: repeated or clamped, filtered or by point.
layout(set = 1, binding = 3) uniform sampler samplers[4];
layout(set = 1, binding = 8) uniform sampler2D held;

// 1 / the target's size and the game's pixels per target pixel; how far beside a pixel Map1 reads;
// and the draw's, which no memory holds: Intel's GPUs would wait for it at each pixel. As inputs
// AMD's and Intel's compilers would loop around each texture.
layout(push_constant) uniform Constants {
    vec4 pixel;
    vec2 spread;
    uint program;
    uint texture_index;
    uint sampler_bits;
    uint luma;
    uint crop;
    // The word of a Colmat program's constants.
    uint colmat;
    float constants[20];
} pc;

layout(location = 0) in vec2 uv;
layout(location = 1) in vec4 colour;

layout(location = 0) out vec4 target;

vec4 Own4(uint i) {
    return vec4(pc.constants[i], pc.constants[i + 1u], pc.constants[i + 2u], pc.constants[i + 3u]);
}

vec4 Plane(uint descriptor, vec2 at) {
    return textureLod(sampler2D(textures[nonuniformEXT(descriptor)], samplers[SamplerClamp]), at,
                      0.0);
}

// A movie's frame as MovieTexture_fso draws it into the texture the game samples: its planes, Y
// (the draw's luma) and Cb, Cr (its texture), video range, into RGB with its rounded BT.601 matrix.
vec4 Movie(vec2 at) {
    const vec2 crop = unpackUnorm2x16(pc.crop);
    const vec2 plane = vec2(mix(crop.x, crop.y, at.x), at.y);
    const float luma = 1.1643 * Plane(pc.luma, plane).r - 1.1643 / 16.0;
    const vec2 chroma = Plane(pc.texture_index, plane).rg - 0.5;
    return clamp(vec4(luma + 1.5958 * chroma.y, luma - 0.39173 * chroma.x - 0.8129 * chroma.y,
                      luma + 2.017 * chroma.x, 1.0),
                 0.0, 1.0);
}

bool Reads(uint source) {
    if (FixedSource != OfDraw) {
        return FixedSource == source;
    }
    return source == (pc.luma != 0u                     ? SourceMovie
                      : pc.texture_index == TextureHeld ? SourceHeld
                                                        : SourceTexture);
}

// The texture as the draw's S# reads it: repeated or clamped, filtered or by point, its first level.
vec4 Sample(vec2 at) {
    if (Reads(SourceMovie)) {
        return Movie(at);
    }
    if (Reads(SourceHeld)) {
        return textureLod(held, at, 0.0);
    }
    return textureLod(sampler2D(textures[nonuniformEXT(pc.texture_index)],
                                samplers[nonuniformEXT(pc.sampler_bits & 3u)]),
                      at, 0.0);
}

// ComicDemoMap1Bicubic_fso smooths with a cubic B-spline from four bilinear samples. Two spread as
// far as it does look the same.
vec4 Smooth(vec2 at) {
    return 0.5 * (Sample(at - pc.spread) + Sample(at + pc.spread));
}

vec4 Ramp(vec2 at) {
    const float mode = pc.constants[19];
    const float t = mode < 2.5 ? at.x : mode < 3.5 ? 1.0 - at.y : length(at - 0.5);
    const vec4 stops = Own4(16u);
    if (t <= stops.x) {
        return Own4(4u);
    }
    if (t <= stops.y) {
        return mix(Own4(4u), Own4(8u), (t - stops.x) / (stops.y - stops.x));
    }
    if (t <= stops.z) {
        return mix(Own4(8u), Own4(12u), (t - stops.y) / (stops.z - stops.y));
    }
    return Own4(12u);
}

vec4 Text() {
    const vec2 step = vec2(pc.constants[4], pc.constants[5]);
    const float glyph = Sample(uv).b;
    vec3 rgb = glyph * colour.rgb;
    float alpha = glyph;
    if (step.x != 0.0 || step.y != 0.0) {
        float outline = 0.0;
        for (int y = -1; y <= 1; y++) {
            for (int x = -1; x <= 1; x++) {
                if (x != 0 || y != 0) {
                    outline += Sample(uv + vec2(x, y) * step).b;
                }
            }
        }
        const float strength = pc.constants[3] * min(outline, 1.0);
        rgb += Own4(0u).rgb * strength;
        alpha = min(glyph + strength, 1.0);
    }
    return clamp(vec4(rgb, pow(alpha, 1.0 / 2.2)) * colour.a, 0.0, 1.0);
}

vec4 Colmat(vec4 p) {
    const uint c = pc.colmat;
    const mat4 matrix = mat4(Constant4(c, 40u), Constant4(c, 44u), Constant4(c, 48u),
                             Constant4(c, 52u));
    return clamp(Constant(c, 56u) * (matrix * p) + Constant(c, 57u) * p, 0.0, 1.0);
}

vec4 Pixel(uint program, uint kind) {
    vec4 p;
    switch (kind) {
    case PixelColour:
        return clamp(colour, 0.0, 1.0);
    case PixelTexture:
        return clamp(Sample(uv), 0.0, 1.0);
    case PixelTextureGamma: {
        vec2 at = uv;
        // A movie, 16:9, fills the screen of any shape in the game: here it has bars beside it.
        const float wide = pc.pixel.y / pc.pixel.x * (9.0 / 16.0);
        if (Reads(SourceMovie) && abs(wide - 1.0) > 0.01) {
            at = (uv - 0.5) * vec2(max(wide, 1.0), max(1.0 / wide, 1.0)) + 0.5;
            if (clamp(at, 0.0, 1.0) != at) {
                return vec4(0.0, 0.0, 0.0, 1.0);
            }
        }
        const vec4 texel = Sample(at);
        return clamp(vec4(pow(texel.rgb, vec3(2.2)), texel.a), 0.0, 1.0);
    }
    case PixelText:
        return Text();
    case PixelMap1: {
        vec4 texel = Smooth(uv) * colour;
        const float k = pc.constants[4];
        float alpha = k * texel.a;
        if (k < 0.0) {
            alpha = -k;
            if (pc.constants[5] == 1.0) {
                texel.rgb = pow(texel.rgb, vec3(2.2));
            }
        }
        p = vec4(texel.rgb * alpha, alpha);
        break;
    }
    case PixelRamp: {
        const vec4 ramp = Ramp(uv);
        p = vec4(ramp.rgb * ramp.a, ramp.a) * colour;
        break;
    }
    default:
        p = vec4(colour.rgb * colour.a, colour.a);
        break;
    }
    return (program & PixelColmat) != 0u ? Colmat(p) : clamp(p, 0.0, 1.0);
}

void main() {
    const uint program = FixedProgram != OfDraw ? FixedProgram : pc.program;
    const uint kind = program & 0xfu;
    if ((program & PixelMasked) != 0u) {
        const float value = texture(mask, gl_FragCoord.xy * pc.pixel.xy).r;
        const uint range = kind == PixelText ? 8u : 0u;
        if (value <= pc.constants[range] || value >= pc.constants[range + 1u]) {
            discard;
        }
    }
    if ((program & PixelScissor) != 0u) {
        const vec2 at = gl_FragCoord.xy * pc.pixel.zw;
        const vec4 box = Own4(12u);
        if (at.x < box.x || at.x > box.x + box.z || at.y < box.y || at.y > box.y + box.w) {
            discard;
        }
    }
    target = Pixel(program, kind);
    if ((Leaves == 1u && target == vec4(0.0)) || (Leaves == 2u && target.a == 0.0)) {
        discard;
    }
}
