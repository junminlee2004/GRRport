// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450

// The game's depth of field (FUN_00650080), by PASS: 0 GfxRenderPassDOF_fso (the circle of
// confusion from the depth: clamp((-z - focus) / range), z through the pixels-to-view matrix's
// third and fourth columns); 1 DownHz_fso (a quarter across: the mean of 4 texels of the scene's
// colour times their CoC, and of the CoC); 2 DownVt_fso (a quarter down: the mean of 4 texels);
// at our scene's size the mean of the span texels under the pixel, each by the share it covers;
// 3 Blur_fso (taps 0, +-1, +-2, +-3 steps weighted 0.382, 0.242, 0.061, 0.006); 4 Apply_fso (with a
// the CoC and b the blurred quarter target, filtered: rgb = b.rgb a^2 (b.a + 1 - a), alpha = 1 -
// a (b.a + 1 - a)(1 - a + a^2), blended One, SrcAlpha into the scene). Loads past an image read 0,
// as the game's. dof.vert says which pixels passes 0 to 3 draw.

layout(set = 0, binding = 0) uniform sampler2D first;
layout(set = 0, binding = 1) uniform sampler2D second;

// The matrix's third and fourth columns; the focus distance and 1 / the range; the blur's step
// in pixels and 1 / the scene's size; the scene's texels a quarter pixel covers across and down.
// The rest is dof.vert's.
layout(push_constant) uniform Constants {
    vec4 z_column;
    vec4 w_column;
    vec4 focus;
    vec4 step_size;
    vec4 span;
} pc;

layout(location = 0) out vec4 target;

vec4 Load(sampler2D source, ivec2 at) {
    const ivec2 size = textureSize(source, 0);
    if (any(lessThan(at, ivec2(0))) || any(greaterThanEqual(at, size))) {
        return vec4(0.0);
    }
    return texelFetch(source, at, 0);
}

void main() {
    const ivec2 pixel = ivec2(gl_FragCoord.xy);
#if PASS == 0
    const vec4 at = vec4(gl_FragCoord.xy, texelFetch(first, pixel, 0).r, 1.0);
    const float z = dot(at, pc.z_column) / dot(at, pc.w_column);
    target = vec4(clamp((-z - pc.focus.x) * pc.focus.y, 0.0, 1.0));
#elif PASS == 1
    const float start = float(pixel.x) * pc.span.x;
    const float end = start + pc.span.x;
    // 128 texels pass the largest image side over the quarter target's 270 lines.
    const int last = min(min(int(ceil(end)), int(start) + 128), textureSize(first, 0).x);
    vec4 sum = vec4(0.0);
    for (int x = int(start); x < last; x++) {
        const ivec2 at = ivec2(x, pixel.y);
        const float coc = texelFetch(second, at, 0).r;
        // What is in focus adds nothing, and its colour stays unread.
        if (coc > 0.0) {
            sum += (min(float(x + 1), end) - max(float(x), start)) *
                   vec4(texelFetch(first, at, 0).rgb * coc, coc);
        }
    }
    target = sum / pc.span.x;
#elif PASS == 2
    const float start = float(pixel.y) * pc.span.y;
    const float end = start + pc.span.y;
    const int last = min(min(int(ceil(end)), int(start) + 128), textureSize(first, 0).y);
    vec4 sum = vec4(0.0);
    for (int y = int(start); y < last; y++) {
        sum += (min(float(y + 1), end) - max(float(y), start)) *
               texelFetch(first, ivec2(pixel.x, y), 0);
    }
    target = sum / pc.span.y;
#elif PASS == 3
    const float weights[4] = float[4](0.382, 0.242, 0.061, 0.006);
    const ivec2 step = ivec2(pc.step_size.xy);
    vec4 sum = Load(first, pixel) * weights[0];
    for (int i = 1; i < 4; i++) {
        sum += (Load(first, pixel + step * i) + Load(first, pixel - step * i)) * weights[i];
    }
    target = sum;
#else
    const float a = texelFetch(first, pixel, 0).r;
    const vec4 b = texture(second, gl_FragCoord.xy * pc.step_size.zw);
    const float spread = a * (b.a + 1.0 - a);
    target = vec4(b.rgb * a * spread, 1.0 - spread * (1.0 - a + a * a));
#endif
}
