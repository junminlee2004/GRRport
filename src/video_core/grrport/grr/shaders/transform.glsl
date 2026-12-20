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
