// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require

// ComicDemoMask_fso into the comic's 8-bit mask: constant 0, a panel's mask value.

#include "screen.glsl"

// screen.frag's push constants.
layout(push_constant) uniform Constants {
    vec4 pixel;
    uint draw_index;
} pc;

layout(location = 0) out float target;

void main() {
    target = Constant(draws[pc.draw_index].pixel_constants, 0u);
}
