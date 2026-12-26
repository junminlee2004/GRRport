// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450

// SCALE 0: the screen's target, of the same size, into the window, both the bytes of sRGB. SCALE 1:
// the finished scene in linear light, filtered, into the screen's sRGB target or the window's image,
// of another size, the mean of enough taps of 2 x 2 texels to cover the pixel. One is enough up to
// twice the target's size, where SCALE 0 does the same for less.

layout(set = 0, binding = 0) uniform sampler2D source;

layout(location = 0) in vec2 uv;

layout(location = 0) out vec4 target;

void main() {
#if SCALE
    const vec2 pixel = vec2(dFdx(uv.x), dFdy(uv.y));
    const ivec2 taps = max(ivec2(ceil(pixel * vec2(textureSize(source, 0)) * 0.5 - 0.01)), 1);
    vec3 sum = vec3(0.0);
    for (int y = 0; y < taps.y; y++) {
        for (int x = 0; x < taps.x; x++) {
            const vec2 at = (vec2(x, y) + 0.5) / vec2(taps) - 0.5;
            sum += textureLod(source, uv + at * pixel, 0.0).rgb;
        }
    }
    target = vec4(sum / float(taps.x * taps.y), 1.0);
#else
    target = vec4(texture(source, uv).rgb, 1.0);
#endif
}
