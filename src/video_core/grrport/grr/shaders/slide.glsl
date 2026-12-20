// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

// Where a pixel looks the shadow up, made a vertex at a time and rounded after each step as the
// game's vertex and geometry programs do: far from the world's origin the rounding is as large as
// the offset that keeps a surface from shadowing itself.

// p in the world slid along toward to the first face it reaches of the box at corner, so what p
// belongs to does not shadow itself. An axis toward does not move along has no face.
vec3 Slide(vec3 p, vec3 toward, vec3 corner) {
    float t = 3.0e38;
    for (int i = 0; i < 3; i++) {
        if (toward[i] != 0.0) {
            precise const float face = (corner[i] - p[i]) * (1.0 / toward[i]);
            t = min(t, face);
        }
    }
    precise const vec3 slid = p + toward * t;
    return any(notEqual(toward, vec3(0.0))) ? slid : p;
}

// The shadow's coordinates of p in the world, whose clip w is w: moved by the frame's offset times
// w, then through the frame's shadow matrix.
vec4 ShadowPoint(vec3 p, float w) {
    precise const vec3 moved = p + frame.shadow_offset.xyz * w;
    return Transform(frame.character_shadow, moved);
}
