// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

// The enlarged scene (upscale_easu.glsl), drawn.

#version 460
#extension GL_GOOGLE_include_directive : require

#include "upscale_easu.glsl"

// FilterConstants (renderer.cpp).
layout(push_constant) uniform Constants {
    layout(offset = 8) uvec2 size;
};

layout(location = 0) out vec4 target;

void main() {
    target = vec4(Enlarged(uvec2(gl_FragCoord.xy), size), 1.0);
}
