// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450

// The emulator's ImGui draws: the vertex colour times the texture, as its backend draws them. HDR:
// for an HDR10 window, at its paper white.
#ifdef HDR
#extension GL_GOOGLE_include_directive : require
#include "hdr.glsl"

// The paper white in units of 10000 nits.
layout(constant_id = 0) const float White = 0.02;
#endif

layout(set = 0, binding = 0) uniform sampler2D source;

layout(location = 0) in vec2 uv;
layout(location = 1) in vec4 tint;

layout(location = 0) out vec4 target;

void main() {
    target = tint * texture(source, uv);
#ifdef HDR
    const vec3 light = mix(target.rgb / 12.92, pow((target.rgb + 0.055) / 1.055, vec3(2.4)),
                           step(vec3(0.04045), target.rgb));
    target.rgb = Hdr10(light, White);
#endif
}
