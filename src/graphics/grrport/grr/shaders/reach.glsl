// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

// The box of a mesh, and what a draw's bones or the wind make of it.

// The meshes' positions; the two before a mesh's first vertex are its box.
layout(std430, set = 0, binding = 3) readonly buffer Positions {
    float positions[];
};
layout(std430, set = 0, binding = 7) readonly buffer Bones {
    vec4 bone_rows[];
};

struct Box {
    vec3 low;
    vec3 high;
};

vec3 PositionAt(int vertex) {
    return vec3(positions[vertex * 3], positions[vertex * 3 + 1], positions[vertex * 3 + 2]);
}

Box BoxOf(int mesh) {
    return Box(PositionAt(mesh - 2), PositionAt(mesh - 1));
}

// A vertex lies between the places its bones put it.
Box Skinned(Box box, uint first, uint count) {
    const vec3 middle = 0.5 * (box.low + box.high);
    const vec3 half_size = 0.5 * (box.high - box.low);
    Box posed = Box(vec3(1e30), vec3(-1e30));
    // Eight at a time, whose rows the GPU then fetches together.
    for (uint bone = 0; bone < count; bone += 8) {
        vec4 rows[24];
        for (uint r = 0; r < 24; r++) {
            rows[r] = bone_rows[first + min(bone + r / 3, count - 1) * 3 + r % 3];
        }
        for (uint r = 0; r < 24; r += 3) {
            const vec3 at = vec3(dot(rows[r], vec4(middle, 1.0)),
                                 dot(rows[r + 1], vec4(middle, 1.0)),
                                 dot(rows[r + 2], vec4(middle, 1.0)));
            const vec3 reach = vec3(dot(abs(rows[r].xyz), half_size),
                                    dot(abs(rows[r + 1].xyz), half_size),
                                    dot(abs(rows[r + 2].xyz), half_size));
            posed.low = min(posed.low, at - reach);
            posed.high = max(posed.high, at + reach);
        }
    }
    return posed;
}

// The wind turns a leaf about its mesh's origin (Wind).
Box Bent(Box box) {
    const float radius = length(max(abs(box.low), abs(box.high))) * 1.001;
    return Box(vec3(-radius), vec3(radius));
}
