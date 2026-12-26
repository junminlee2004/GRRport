// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require

// The depth of field's passes draw the scene's tiles, an instance each, that may hold a pixel past
// the focus or touch one that may: the blur reaches less than a tile. The others are in focus and
// stay 0, as the pass clears them.

#define FARTHEST_BINDING 2
#define FARTHEST_ACCESS readonly
#include "farthest.glsl"

// As in dof.frag. focus.z: a depth just before the focus, under 0 to draw every tile; span.zw: the
// scene's size.
layout(push_constant) uniform Constants {
    vec4 z_column;
    vec4 w_column;
    vec4 focus;
    vec4 step_size;
    vec4 span;
} pc;

void main() {
    const int level = Levels - 1;
    const ivec2 tiles = Tiles(ivec2(pc.span.zw));
    const ivec2 count = tiles >> level;
    const ivec2 tile = ivec2(gl_InstanceIndex % count.x, gl_InstanceIndex / count.x);
    const ivec2 first = max(tile - 1, ivec2(0));
    const ivec2 last = min(tile + 1, count - 1);
    bool drawn = pc.focus.z < 0.0;
    for (int y = first.y; y <= last.y && !drawn; y++) {
        for (int x = first.x; x <= last.x; x++) {
            drawn = drawn || tiles_farthest[TileAt(tiles, level, ivec2(x, y))] >= pc.focus.z;
        }
    }
    const ivec2 corner = tile + ivec2(gl_VertexIndex & 1, gl_VertexIndex >> 1);
    const vec2 at = vec2(corner * (TileSize << level)) / pc.span.zw * 2.0 - 1.0;
    // All four corners in one place draw nothing.
    gl_Position = vec4(drawn ? at : vec2(-1.0), 0.0, 1.0);
}
