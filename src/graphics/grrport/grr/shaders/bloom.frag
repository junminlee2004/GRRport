// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450

// The game's bloom passes (FUN_00670e20), by PASS: 0 and 1 the down-sample across and down
// (GfxRenderPassBloomNew_DownHz_fso, _DownVt_fso), the average of the texels under the pixel along
// that axis (four at the game's 1920 x 1080, span at ours), each by the share the pixel covers,
// times scale; 2 a blur (GfxRenderPassBloomNew_Blur_fso) of seven texels along step, weighted 0.2
// at the middle and 0.15, 0.13 and 0.12 out on both sides; 3 that blur twice, as the game's second
// turn of blurs does the same along an axis after its first; 4 is 0 and 1 at once, for
// at most four texels a pixel along an axis. The sampler filters two neighbours in one load of 2 to
// 4, between them by their weights. Texels outside the source read as 0, as the game's loads do, by
// the sampler's border. Nothing reads the alpha.

layout(set = 0, binding = 0) uniform sampler2D source;

// The blur's texel and the step between those it reads, as parts of the source; the down-sample's
// scale and the source's texels each of its pixels covers (step in 4).
layout(push_constant) uniform Constants {
    vec2 texel;
    vec2 step;
    float scale;
    float span;
} pc;

layout(location = 0) out vec4 target;

#if PASS == 2 || PASS == 3
vec3 Load(float steps) {
    return textureLod(source, gl_FragCoord.xy * pc.texel + steps * pc.step, 0.0).rgb;
}
#elif PASS == 0
#define AXIS x
#define TEXEL(t) ivec2(t, gl_FragCoord.y)
#elif PASS == 1
#define AXIS y
#define TEXEL(t) ivec2(gl_FragCoord.x, t)
#endif

void main() {
#if PASS == 2
    const vec3 sum = 0.25 * Load(-2.0 - 0.12 / 0.25) + 0.35 * Load(-0.15 / 0.35) +
                     0.28 * Load(1.0 + 0.13 / 0.28) + 0.12 * Load(3.0);
    target = vec4(sum, 1.0);
#elif PASS == 3
    // The weights of the blur of the blur, 0.1476 at the middle and 0.1302, 0.1105, 0.087, 0.0529,
    // 0.0312 and 0.0144 out.
    vec3 sum = 0.1476 * Load(0.0);
    sum += 0.2407 * (Load(-1.0 - 0.1105 / 0.2407) + Load(1.0 + 0.1105 / 0.2407));
    sum += 0.1399 * (Load(-3.0 - 0.0529 / 0.1399) + Load(3.0 + 0.0529 / 0.1399));
    sum += 0.0456 * (Load(-5.0 - 0.0144 / 0.0456) + Load(5.0 + 0.0144 / 0.0456));
    // Less what the first blur would put past the source's edges, which its target cuts off.
    const bool down = pc.step.y != 0.0;
    const float place = floor(down ? gl_FragCoord.y : gl_FragCoord.x);
    const float after = 1.0 / (pc.step.x + pc.step.y) - 1.0 - place;
    if (min(place, after) < 2.5) {
        const float weights[4] = float[4](0.2, 0.15, 0.13, 0.12);
        const int edge = int(min(place, after) + 0.5);
        const float inward = place < after ? 1.0 : -1.0;
        for (int past = 1; past + edge < 4; past++) {
            for (int from = 0; from + past < 4; from++) {
                sum -= weights[edge + past] * weights[from + past] *
                       Load(inward * float(from - edge));
            }
        }
    }
    target = vec4(sum, 1.0);
#elif PASS == 4
    // The pixel's shares of four columns and rows. Each row ends at 1, as PASS 0's target does.
    const vec2 start = floor(gl_FragCoord.xy) * pc.step;
    const vec2 corner = floor(start);
    const vec2 past = start - corner;
    const vec2 end = past + pc.step;
    const vec4 places = vec4(0.0, 1.0, 2.0, 3.0);
    const vec4 columns = clamp(end.x - places, 0.0, 1.0) - vec4(past.x, 0.0, 0.0, 0.0);
    const vec4 rows = clamp(end.y - places, 0.0, 1.0) - vec4(past.y, 0.0, 0.0, 0.0);
    const vec2 pairs = columns.xz + columns.yw;
    const vec2 x = (corner.x + vec2(0.5, 2.5) + columns.yw / max(pairs, 1e-6)) * pc.texel.x;
    const vec2 shares = pairs * pc.scale / pc.step.x;
    vec3 sum = vec3(0.0);
    for (int i = 0; i < 4; i++) {
        const float y = (corner.y + float(i) + 0.5) * pc.texel.y;
        const vec3 row = shares.x * textureLod(source, vec2(x.x, y), 0.0).rgb +
                         shares.y * textureLod(source, vec2(x.y, y), 0.0).rgb;
        sum += rows[i] * clamp(row, 0.0, 1.0);
    }
    target = vec4(sum / pc.step.y, 1.0);
#else
    const float start = floor(gl_FragCoord.AXIS) * pc.span;
    const float end = start + pc.span;
    const float last = min(end, float(textureSize(source, 0).AXIS));
    vec3 sum = vec3(0.0);
    // The texels' numbers stay floats, which hold them exactly.
    for (float t = floor(start); t < last; t++) {
        sum += (min(t + 1.0, end) - max(t, start)) * texelFetch(source, TEXEL(t), 0).rgb;
    }
    target = vec4(pc.scale * sum / pc.span, 1.0);
#endif
}
