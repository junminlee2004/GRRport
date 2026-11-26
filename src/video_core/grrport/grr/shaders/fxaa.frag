// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450

// The game's anti-aliasing after the composite (FUN_00650cb0, GfxRenderPassPostAA_FXAA_fso), from
// the composite's colour in sRGB with its luma in alpha (GfxRenderPassPostAA_FXAA_CopyLuma_fso),
// read in linear light: the edge's direction from the lumas of a 2 x 2 footprint three quarters of
// a texel up and left, at most 8 texels long; the colour averaged along it at a sixth and at half
// its length either side, the narrower average kept where the wider one's luma leaves the
// footprint's range; then, under the 2D pass's fade, into the window in sRGB, as the game's sRGB
// back buffer stores it.

layout(set = 0, binding = 0) uniform sampler2D source;

// The 2D pass's fade (Scene::Header::fade), blended in linear light.
layout(push_constant) uniform Constants {
    vec4 fade;
} pc;

layout(location = 0) out vec4 target;

// The luma weights FUN_00650cb0 writes into the programs' constants.
const vec3 LumaWeights = vec3(0.299, 0.587, 0.114);

vec3 ToSrgb(vec3 linear) {
    return mix(linear * 12.92, 1.055 * pow(linear, vec3(1.0 / 2.4)) - 0.055,
               step(vec3(0.0031308), linear));
}

void main() {
    const vec2 texel = 1.0 / vec2(textureSize(source, 0));
    const vec2 at = gl_FragCoord.xy * texel;
    const vec2 corner = at - 0.75 * texel;
    const float nw = textureLod(source, corner, 0.0).a;
    const float ne = textureLodOffset(source, corner, 0.0, ivec2(1, 0)).a;
    const float sw = textureLodOffset(source, corner, 0.0, ivec2(0, 1)).a;
    const float se = textureLodOffset(source, corner, 0.0, ivec2(1, 1)).a;
    const float middle = textureLod(source, at, 0.0).a;
    vec2 direction = vec2((sw + se) - (nw + ne), (nw + sw) - (ne + se));
    const float reduce = max((nw + ne + sw + se) * (1.0 / 32.0), 1.0 / 128.0);
    const float scale = 1.0 / (min(abs(direction.x), abs(direction.y)) + reduce);
    direction = clamp(direction * scale, -8.0, 8.0) * texel;
    const vec3 narrow = 0.5 * (textureLod(source, at - direction / 6.0, 0.0).rgb +
                               textureLod(source, at + direction / 6.0, 0.0).rgb);
    const vec3 wide = 0.5 * narrow + 0.25 * (textureLod(source, at - direction * 0.5, 0.0).rgb +
                                             textureLod(source, at + direction * 0.5, 0.0).rgb);
    const float wide_luma = dot(wide, LumaWeights);
    const float lowest = min(middle, min(min(nw, ne), min(sw, se)));
    const float highest = max(middle, max(max(nw, ne), max(sw, se)));
    // The game's test: the wide average where its luma is at least the lowest and under the
    // highest.
    const float inside = (wide_luma >= lowest ? 1.0 : 0.0) - (wide_luma >= highest ? 1.0 : 0.0);
    const vec3 colour = clamp(narrow + inside * (wide - narrow), 0.0, 1.0);
    target = vec4(ToSrgb(mix(colour, pc.fade.rgb, pc.fade.a)), 1.0);
}
