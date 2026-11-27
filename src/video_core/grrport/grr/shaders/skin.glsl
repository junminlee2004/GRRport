// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

// Skinning as the game's skinned vertex shaders do it (G_CH_Main_2_Export_Skin_vso): a vertex
// follows four bones by four weights; a bone is 3 rows of 4 floats that map a column vector.

// The frame's bones (Scene::BonesOffset).
layout(set = 1, binding = 2, std430) readonly buffer Bones {
    vec4 rows[];
} bones;

// The bone of a vertex that follows bone indices index by weight, the draw's bones starting at row
// first with count bones: the weighted sum of the four.
void Blend(uvec4 index, vec4 weight, uint first, uint count, out vec4 row0, out vec4 row1,
           out vec4 row2) {
    row0 = vec4(0.0);
    row1 = vec4(0.0);
    row2 = vec4(0.0);
    // The weights are stored in 255ths; their sum is brought back to 1.
    const float total = max(dot(weight, vec4(1.0)), 1e-4);
    for (int i = 0; i < 4; i++) {
        const uint row = first + min(index[i], count - 1u) * 3u;
        const float w = weight[i] / total;
        row0 += w * bones.rows[row];
        row1 += w * bones.rows[row + 1u];
        row2 += w * bones.rows[row + 2u];
    }
}

// The position p of a vertex that follows bone indices index by weight.
vec3 Skin(vec3 p, uvec4 index, vec4 weight, uint first, uint count) {
    vec4 row0;
    vec4 row1;
    vec4 row2;
    Blend(index, weight, first, count, row0, row1, row2);
    const vec4 q = vec4(p, 1.0);
    return vec3(dot(row0, q), dot(row1, q), dot(row2, q));
}

// The position p and normal n of a vertex that follows bone indices index by weight; the normal
// turns with the bones and keeps the length they give it, as in the game's shaders.
void SkinWithNormal(inout vec3 p, inout vec3 n, uvec4 index, vec4 weight, uint first,
                    uint count) {
    vec4 row0;
    vec4 row1;
    vec4 row2;
    Blend(index, weight, first, count, row0, row1, row2);
    const vec4 q = vec4(p, 1.0);
    p = vec3(dot(row0, q), dot(row1, q), dot(row2, q));
    n = vec3(dot(row0.xyz, n), dot(row1.xyz, n), dot(row2.xyz, n));
}

// The same with the tangent t and binormal b, which turn as the normal does.
void SkinWithFrame(inout vec3 p, inout vec3 n, inout vec3 t, inout vec3 b, uvec4 index,
                   vec4 weight, uint first, uint count) {
    vec4 row0;
    vec4 row1;
    vec4 row2;
    Blend(index, weight, first, count, row0, row1, row2);
    const vec4 q = vec4(p, 1.0);
    p = vec3(dot(row0, q), dot(row1, q), dot(row2, q));
    n = vec3(dot(row0.xyz, n), dot(row1.xyz, n), dot(row2.xyz, n));
    t = vec3(dot(row0.xyz, t), dot(row1.xyz, t), dot(row2.xyz, t));
    b = vec3(dot(row0.xyz, b), dot(row1.xyz, b), dot(row2.xyz, b));
}
