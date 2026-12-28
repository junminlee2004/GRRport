// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

// The depths of the solid draws in tiles of 16 by 16 pixels, row by row: from x to y those of the
// nearer things in it and from z to w those of the farther ones. A part without any ends before it
// begins.

const int SpanSize = 16;

#ifndef SPANS_BINDING
#define SPANS_BINDING 5
#endif

layout(std430, set = 0, binding = SPANS_BINDING) buffer Spans {
    vec4 spans[];
};

// As many as fill the groups of farthest.comp.
ivec2 SpanTiles(ivec2 extent) {
    return (extent + 63) / 64 * 4;
}

int SpanAt(ivec2 extent, ivec2 tile) {
    return tile.y * SpanTiles(extent).x + tile.x;
}
