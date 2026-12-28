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

Box Nothing() {
    return Box(vec3(1e30), vec3(-1e30));
}

Box Joined(Box a, Box b) {
    return Box(min(a.low, b.low), max(a.high, b.high));
}

// Where bones put a box: every so manyth of those from the row first on, from the one begin on. A
// vertex lies between the places its bones put it.
Box Skinned(Box box, uint first, uint count, uint begin, uint every) {
    const vec4 middle = vec4(0.5 * (box.low + box.high), 1.0);
    const vec3 half_size = 0.5 * (box.high - box.low);
    Box posed = Nothing();
    for (uint bone = begin; bone < count; bone += every) {
        const vec4 x = bone_rows[first + bone * 3];
        const vec4 y = bone_rows[first + bone * 3 + 1];
        const vec4 z = bone_rows[first + bone * 3 + 2];
        const vec3 at = vec3(dot(x, middle), dot(y, middle), dot(z, middle));
        const vec3 reach = vec3(dot(abs(x.xyz), half_size), dot(abs(y.xyz), half_size),
                                dot(abs(z.xyz), half_size));
        posed = Joined(posed, Box(at - reach, at + reach));
    }
    return posed;
}

// The wind turns a leaf about its mesh's origin (Wind).
Box Bent(Box box) {
    const float radius = length(max(abs(box.low), abs(box.high))) * 1.001;
    return Box(vec3(-radius), vec3(radius));
}
