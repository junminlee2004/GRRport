// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

// Scene::DrawWind.
const uint DrawWind = 0x01000000u;

// A leaf the wind bends, as G_BG_Leaf_Wind_vso and G_BG_LeafShadow_Wind_vso do: by the wind's
// direction in the mesh's space across the vertex's normal, and by terms of its height and the
// record's first row; then put back at its distance from the mesh's origin.
vec3 Wind(vec3 p, vec3 normal, vec4 wind, vec4 terms) {
    const float across = dot(wind.xyz, normal);
    const float height = p.y * terms.x;
    const float sway = terms.y * height;
    const float bend = height * wind.w * across * (terms.z + terms.w * height);
    const vec3 bent = p + normal * bend + vec3(normal.x, 0.0, normal.z) * sway;
    return bent * (length(p) * inversesqrt(max(dot(bent, bent), 1e-37)));
}
