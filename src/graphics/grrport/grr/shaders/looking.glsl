// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

// Marks the cells of the shadow maps (receivers.glsl) in which a part of the scene looks them up,
// as mesh.frag's Shadow does.

#define FRAME_SET 0
#define FRAME_BINDING 1
#include "frame.glsl"
#include "receivers.glsl"

layout(push_constant) uniform Constants {
    // As in mesh.vert.
    mat4 clip_to_world;
    // The parts of the view, by the clip w, that look into each cascade.
    vec4 from;
    vec4 to;
    // A clip w is depth_terms.x / (depth - depth_terms.y).
    vec2 depth_terms;
    ivec2 extent;
    // The reach of a lookup's taps, in cells.
    float taps;
    uint turn;
    uint receivers;
} pc;

// Those from FirstCascade on, each a lane's own: one after another they keep the GPU waiting for
// the longest.
const uint LookedCascades = 3;

bool Drawn(uint cascade) {
    return ((frame.cascades_with_casters >> cascade) & 1u) != 0u;
}

// Something within low and high of a layer looks it up: its cells and the depth.
void Mark(uint cascade, vec3 low, vec3 high, int most) {
    ivec2 from;
    ivec2 to;
    int level;
    if (!CellsWithin(low.xy - pc.taps, high.xy + pc.taps, most, from, to, level)) {
        return;
    }
    const uint first = CellsOf(pc.turn, cascade, level);
    const uint depth = floatBitsToUint(clamp(high.z + DepthSlack, 0.0, 1.0));
    for (int y = from.y; y <= to.y; y++) {
        for (int x = from.x; x <= to.x; x++) {
            atomicMax(cells_farthest[first + uint(y * (Cells >> level) + x)], depth);
        }
    }
}
