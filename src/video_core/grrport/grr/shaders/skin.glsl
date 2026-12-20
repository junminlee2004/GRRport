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
        const uint row = first + min(index[i], count - 1u) * 3u;
        row0 += weight[i] * bones.rows[row];
        row1 += weight[i] * bones.rows[row + 1u];
        row2 += weight[i] * bones.rows[row + 2u];
    }
}

// The position p through a bone's rows, summed as the game's programs do.
vec3 Place(vec4 row0, vec4 row1, vec4 row2, vec3 p) {
    precise vec3 sum =
        vec3(row0.x, row1.x, row2.x) * p.x + vec3(row0.y, row1.y, row2.y) * p.y;
    sum = vec3(row0.z, row1.z, row2.z) * p.z + sum;
    sum = vec3(row0.w, row1.w, row2.w) + sum;
    return sum;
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
    n = vec3(dot(row0.xyz, n), dot(row1.xyz, n), dot(row2.xyz, n));
}

// The same with the tangent t and binormal b, which turn as the normal does.
void SkinWithFrame(inout vec3 p, inout vec3 n, inout vec3 t, inout vec3 b, uvec4 index,
                   vec4 weight, uint first, uint count) {
    vec4 row0;
    vec4 row1;
    vec4 row2;
    Blend(index, weight, first, count, row0, row1, row2);
    p = Place(row0, row1, row2, p);
    n = vec3(dot(row0.xyz, n), dot(row1.xyz, n), dot(row2.xyz, n));
    t = vec3(dot(row0.xyz, t), dot(row1.xyz, t), dot(row2.xyz, t));
    b = vec3(dot(row0.xyz, b), dot(row1.xyz, b), dot(row2.xyz, b));
}
