// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450

// The screen's sRGB target, read as linear light, into the window in sRGB.

layout(set = 0, binding = 0) uniform sampler2D source;

layout(location = 0) out vec4 target;

vec3 ToSrgb(vec3 linear) {
    return mix(linear * 12.92, 1.055 * pow(linear, vec3(1.0 / 2.4)) - 0.055,
               step(vec3(0.0031308), linear));
}

void main() {
    target = vec4(ToSrgb(texelFetch(source, ivec2(gl_FragCoord.xy), 0).rgb), 1.0);
}
