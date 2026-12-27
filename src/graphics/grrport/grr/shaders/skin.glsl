// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

// Skinning as the game's skinned vertex shaders do it (G_CH_Main_2_Export_Skin_vso): a vertex
// follows four bones by four weights; a bone is 3 rows of 4 floats that map a column vector.

// The frame's bones (Scene::BonesOffset).
layout(set = 1, binding = 2, std430) readonly buffer Bones {
    vec4 rows[];
} bones;

// The game's programs sum a vertex's bones in this order, rounding after each step.
const int Order[4] = int[4](1, 0, 2, 3);

// The bone of a vertex that follows bone indices index by weight, the draw's bones starting at row
// first with count bones: the weighted sum of the four.
void Blend(uvec4 index, vec4 weight, uint first, uint count, precise out vec4 row0,
           precise out vec4 row1, precise out vec4 row2) {
    row0 = vec4(0.0);
    row1 = vec4(0.0);
    row2 = vec4(0.0);
    for (int k = 0; k < 4; k++) {
        const int i = Order[k];
        // Half the bones of the game's vertices have no weight.
        if (weight[i] == 0.0) {
            continue;
        }
        const uint row = first + min(index[i], count - 1u) * 3u;
        row0 += weight[i] * bones.rows[row];
        row1 += weight[i] * bones.rows[row + 1u];
        row2 += weight[i] * bones.rows[row + 2u];
    }
}

// The position p through a matrix's row, or its height over a plane, summed as the game's programs
// do.
float Across(vec4 row, vec3 p) {
    precise float sum = row.x * p.x + row.y * p.y;
    sum = row.z * p.z + sum;
    sum = row.w + sum;
    return sum;
}

// The position p through a bone's rows.
vec3 Place(vec4 row0, vec4 row1, vec4 row2, vec3 p) {
    return vec3(Across(row0, p), Across(row1, p), Across(row2, p));
}

// The direction n through a bone's rows, summed as the game's programs do.
vec3 Turn(vec4 row0, vec4 row1, vec4 row2, vec3 n) {
    precise vec3 sum = vec3(row0.z, row1.z, row2.z) * n.z;
    sum = sum + vec3(row0.y, row1.y, row2.y) * n.y;
    sum = sum + vec3(row0.x, row1.x, row2.x) * n.x;
    return sum;
}

// The normal n as a unit one, as the game's programs make it; none stays none.
vec3 Unit(vec3 n) {
    precise float square = n.z * n.z;
    square = square + n.y * n.y;
    square = square + n.x * n.x;
    precise vec3 unit = n * inversesqrt(max(square, 1e-37));
    return unit;
}

// The position p of a vertex that follows bone indices index by weight.
vec3 Skin(vec3 p, uvec4 index, vec4 weight, uint first, uint count) {
    vec4 row0;
    vec4 row1;
    vec4 row2;
    Blend(index, weight, first, count, row0, row1, row2);
    return Place(row0, row1, row2, p);
}

// The position p and normal n of a vertex that follows bone indices index by weight; the normal
// turns with the bones and keeps the length they give it, as in the game's shaders.
void SkinWithNormal(inout vec3 p, inout vec3 n, uvec4 index, vec4 weight, uint first,
                    uint count) {
    vec4 row0;
    vec4 row1;
    vec4 row2;
    Blend(index, weight, first, count, row0, row1, row2);
    p = Place(row0, row1, row2, p);
    n = Turn(row0, row1, row2, n);
}

// The same with the tangent t and binormal b, which turn as the normal does.
void SkinWithFrame(inout vec3 p, inout vec3 n, inout vec3 t, inout vec3 b, uvec4 index,
                   vec4 weight, uint first, uint count) {
    vec4 row0;
    vec4 row1;
    vec4 row2;
    Blend(index, weight, first, count, row0, row1, row2);
    p = Place(row0, row1, row2, p);
    n = Turn(row0, row1, row2, n);
    t = Turn(row0, row1, row2, t);
    b = Turn(row0, row1, row2, b);
}
