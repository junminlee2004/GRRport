// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450

// One triangle that covers the window, at depth DEPTH.

#ifndef DEPTH
#define DEPTH 0.0
#endif

#ifdef UV
layout(location = 0) out vec2 uv;
#endif

void main() {
    const vec2 corner = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
#ifdef UV
    uv = corner;
#endif
    gl_Position = vec4(corner * 2.0 - 1.0, DEPTH, 1.0);
}
