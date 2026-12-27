// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

// The sharpened picture (upscale_sharpen.glsl), drawn.

#version 460
#extension GL_GOOGLE_include_directive : require

#include "upscale_sharpen.glsl"

layout(location = 0) out vec4 target;

void main() {
    target = vec4(Sharpened(ivec2(gl_FragCoord.xy), textureSize(upscaled, 0)).rgb, 1.0);
}
