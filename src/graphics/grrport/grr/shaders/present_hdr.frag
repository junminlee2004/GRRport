// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require

// The screen's target, of the same size, into an HDR10 window.

#include "hdr.glsl"

layout(set = 0, binding = 0) uniform sampler2D source;
// The scene's colour as the 2D pass found it, and the gain of its light (composite.frag's GAIN).
layout(set = 1, binding = 0) uniform sampler2D world;

layout(push_constant) uniform Constants {
    // The paper white in units of 10000 nits.
    float white;
    // Whether world holds the scene under the 2D pass.
    uint has_world;
} pc;

layout(location = 0) in vec2 uv;

layout(location = 0) out vec4 target;

// Over a scene the screen's alpha holds the share of it that the 2D draws left, and only that part
// of the colour takes the gain. A draw that multiplies the scene leaves the alpha alone, so the
// colour it leaves also caps that part.
void main() {
    const vec4 shown = texture(source, uv);
    vec3 light = shown.rgb;
    if (pc.has_world != 0u) {
        const vec4 drawn = texture(world, uv);
        light += clamp(drawn.rgb * shown.a, vec3(0.0), shown.rgb) * (drawn.a - 1.0);
    }
    target = vec4(Hdr10(light, pc.white), 1.0);
}
