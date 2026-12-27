// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450

// The game's anti-aliasing after the composite (FUN_00650cb0, GfxRenderPassPostAA_FXAA_fso), from
// the composite's colour in sRGB with its luma in alpha (GfxRenderPassPostAA_FXAA_CopyLuma_fso),
// read in linear light: the edge's direction from the lumas of a 2 x 2 footprint three quarters of
// a texel up and left, at most 8 texels long; the colour averaged along it at a sixth and at half
// its length either side, the narrower average kept where the wider one's luma leaves the
// footprint's range; then into the screen's sRGB target, as the game's sRGB back buffer, which the
// 2D pass draws over.
// QUAD: for NVIDIA's GPUs, the pixels of a quad share their lumas, a gather each, and filter them as
// those GPUs do: 5 reads a pixel, not 9.

layout(set = 0, binding = 0) uniform sampler2D source;

layout(location = 0) out vec4 target;

// The luma weights FUN_00650cb0 writes into the programs' constants.
const vec3 LumaWeights = vec3(0.299, 0.587, 0.114);

#ifdef QUAD
// What NVIDIA's filter returns for sums of 8-bit texels by weights in 16ths: the nearest 16-bit
// value, as a number from 0 to 1 (n / 65535, to the last bit).
vec4 Filtered(vec4 sums) {
    const vec4 n = floor(sums * (257.0 / 16.0) + 0.5);
    return fma(n, vec4(1.0 / 4294967296.0 + 1.0 / 281474976710656.0), n * (1.0 / 65536.0));
}
#endif

void main() {
    const vec2 texel = 1.0 / vec2(textureSize(source, 0));
    const vec2 at = gl_FragCoord.xy * texel;
#ifdef QUAD
    // The lumas of the pixel's row and column on the quad's outer side, in 255ths.
    const vec2 cell = floor(gl_FragCoord.xy);
    const bvec2 odd = equal(ivec2(cell) & 1, ivec2(1));
    const vec4 near = round(255.0 * textureGather(source, (cell + vec2(odd)) * texel, 3));
    // Of its upper and its lower row: the pixel's column, the outer one, and the inner one, which
    // is the neighbour's own.
    const vec2 inward = 1.0 - 2.0 * vec2(odd);
    const vec2 own = odd.x ? near.wx : near.zy;
    const vec2 outer = odd.x ? near.zy : near.wx;
    const vec2 inner = own + inward.x * dFdxFine(own);
    // Across, three parts of one texel to one of the next: on the pixel's left and on its right.
    const vec2 left = 3.0 * (odd.x ? inner : outer) + own;
    const vec2 right = 3.0 * own + (odd.x ? outer : inner);
    // The same of the rows: the pixel's own, the outer and the inner one.
    const vec2 upper = vec2(left.x, right.x);
    const vec2 lower = vec2(left.y, right.y);
    const vec2 row = odd.y ? upper : lower;
    const vec2 outer_row = odd.y ? lower : upper;
    const vec2 inner_row = row + inward.y * dFdyFine(row);
    const vec4 lumas = Filtered(vec4(3.0 * (odd.y ? inner_row : outer_row) + row,
                                     3.0 * row + (odd.y ? outer_row : inner_row)));
    const float nw = lumas.x;
    const float ne = lumas.y;
    const float sw = lumas.z;
    const float se = lumas.w;
    const float middle = Filtered(vec4((odd.y ? own.x : own.y) * 16.0)).x;
#else
    const vec2 corner = at - 0.75 * texel;
    const float nw = textureLod(source, corner, 0.0).a;
    const float ne = textureLodOffset(source, corner, 0.0, ivec2(1, 0)).a;
    const float sw = textureLodOffset(source, corner, 0.0, ivec2(0, 1)).a;
    const float se = textureLodOffset(source, corner, 0.0, ivec2(1, 1)).a;
    const float middle = textureLod(source, at, 0.0).a;
#endif
    vec2 direction = vec2((sw + se) - (nw + ne), (nw + sw) - (ne + se));
    // Without a direction every average is the pixel itself.
    if (direction == vec2(0.0)) {
        target = vec4(textureLod(source, at, 0.0).rgb, 1.0);
        return;
    }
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
    target = vec4(clamp(narrow + inside * (wide - narrow), 0.0, 1.0), 1.0);
}
