// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require

// ComicDemoMask_fso into the comic's 8-bit mask: constant 0, a panel's mask value.

#include "screen.glsl"

// screen.vert's outputs, the first two unread here.
layout(location = 0) in vec2 uv;
layout(location = 1) in vec4 colour;
layout(location = 2) flat in uint draw_index;

layout(location = 0) out float target;

void main() {
    target = Constant(draws[draw_index].pixel_constants, 0u);
}
