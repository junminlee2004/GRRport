// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

// A point p through m as the game's vertex programs sum it, rounding after each step: two surfaces
// that nearly touch then meet where they do in the game, however large m's translation is.
vec4 Transform(mat4 m, vec3 p) {
    precise vec4 sum = m[3] + m[2] * p.z;
    sum = sum + m[1] * p.y;
    sum = sum + m[0] * p.x;
    return sum;
}

// The depth that the game's viewport makes of a clip position, z / w / 2 + 1/2 rounded step by
// step, as its distance from 1: the scene's viewport runs from 1 to 0, so the division by w brings
// that depth back, bit for bit from half a metre on. (z + w) / 2 is a step or two off everywhere,
// which shows where surfaces nearly touch.
float ViewportDepth(vec4 clip) {
    precise float depth = clip.z * (1.0 / clip.w);
    depth = depth * 0.5 + 0.5;
    precise float from_one = 1.0 - depth;
    from_one = from_one * clip.w;
    return abs(clip.z) < clip.w ? from_one : (clip.w - clip.z) * 0.5;
}

// The middle of the edge from a to b as the game's geometry programs place it: each corner goes
// half the curve along the edge, kept in the plane across its normal where flat_to is 1, and the
// middle is between the two. Edges run from corner 0 to 1, 1 to 2 and 2 to 0.
vec3 Middle(vec3 a, vec3 a_normal, vec3 b, vec3 b_normal, float flat_to, float curve) {
    precise vec3 edge = b - a;
    precise float off_a = edge.z * a_normal.z;
    off_a = off_a + edge.y * a_normal.y;
    off_a = off_a + edge.x * a_normal.x;
    precise float off_b = edge.z * b_normal.z;
    off_b = off_b + edge.y * b_normal.y;
    off_b = off_b + edge.x * b_normal.x;
    // flat_to is 1 or 0, so that it may as well take these to 0.
    off_a = flat_to * off_a;
    off_b = flat_to * off_b;
    precise float half_curve = curve * 0.5;
    precise vec3 from_a = edge - a_normal * off_a;
    from_a = a + from_a * half_curve;
    precise vec3 from_b = edge - b_normal * off_b;
    from_b = b - from_b * half_curve;
    precise vec3 middle = from_b - from_a;
    middle = from_a + middle * 0.5;
    return middle;
}
