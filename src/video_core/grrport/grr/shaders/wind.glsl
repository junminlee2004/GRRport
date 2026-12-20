// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

// Scene::DrawWind.
const uint DrawWind = 0x01000000u;

// A leaf the wind bends, as G_BG_Leaf_Wind_vso and G_BG_LeafShadow_Wind_vso do: by the wind's
// direction in the mesh's space across the vertex's normal, and by terms of its height and the
// record's first row; then put back at its distance from the mesh's origin. Rounded after each step
// in the game's order: a leaf may lie on the ground it grows from.
vec3 Wind(vec3 p, vec3 normal, vec4 wind, vec4 terms) {
    precise float across = normal.x * wind.x + normal.y * wind.y;
    across = normal.z * wind.z + across;
    precise float height = p.y * terms.x;
    precise float sway = terms.y * height;
    precise float reach = terms.z + terms.w * height;
    precise vec3 bend = normal * across;
    bend = wind.w * bend;
    bend = height * bend;
    precise vec3 bent = vec3(p.x + normal.x * sway, p.y, p.z + normal.z * sway);
    bent = bent + bend * reach;
    precise float bent_square = bent.z * bent.z;
    bent_square = bent_square + bent.y * bent.y;
    bent_square = bent_square + bent.x * bent.x;
    precise float square = p.z * p.z;
    square = square + p.y * p.y;
    square = square + p.x * p.x;
    precise vec3 unit = bent * inversesqrt(max(bent_square, 1e-37));
    precise vec3 placed = sqrt(square) * unit;
    return placed;
}
