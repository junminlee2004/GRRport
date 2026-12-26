// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450

// The game's bloom passes (FUN_00670e20). BLUR 0: a down-sample (GfxRenderPassBloomNew_DownHz_fso,
// _DownVt_fso), the average of the texels under the pixel along step (four at the game's 1920 x
// 1080, span at ours), each by the share the pixel covers, times scale. BLUR 1: a blur
// (GfxRenderPassBloomNew_Blur_fso) of seven texels along step, weighted 0.2 at the middle and
// 0.15, 0.13 and 0.12 out on both sides. Texels outside the source read as 0, as the game's loads
// do.

layout(set = 0, binding = 0) uniform sampler2D source;

layout(push_constant) uniform Constants {
    vec4 scale;
    ivec2 step;
    float span;
} pc;

layout(location = 0) out vec4 target;

vec4 Load(ivec2 texel) {
    const ivec2 size = textureSize(source, 0);
    return all(greaterThanEqual(texel, ivec2(0))) && all(lessThan(texel, size))
               ? texelFetch(source, texel, 0)
               : vec4(0.0);
}

void main() {
    const ivec2 pixel = ivec2(gl_FragCoord.xy);
#if BLUR
    const ivec2 step = pc.step;
    target = 0.2 * Load(pixel) + 0.15 * (Load(pixel + step) + Load(pixel - step)) +
             0.13 * (Load(pixel + 2 * step) + Load(pixel - 2 * step)) +
             0.12 * (Load(pixel + 3 * step) + Load(pixel - 3 * step));
#else
    const bool across = pc.step.x != 0;
    const ivec2 size = textureSize(source, 0);
    const float start = float(across ? pixel.x : pixel.y) * pc.span;
    const float end = start + pc.span;
    // 128 texels pass the largest image side over the bloom's 270 lines.
    const int last = min(min(int(ceil(end)), int(start) + 128), across ? size.x : size.y);
    vec4 sum = vec4(0.0);
    for (int t = int(start); t < last; t++) {
        sum += (min(float(t + 1), end) - max(float(t), start)) *
               texelFetch(source, across ? ivec2(t, pixel.y) : ivec2(pixel.x, t), 0);
    }
    target = pc.scale * sum / pc.span;
#endif
}
