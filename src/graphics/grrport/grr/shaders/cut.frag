// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require

// The depth of a background draw cut by its texture (category 0x15, SceneRing::DepthFirst) before
// the scene: cut as mesh.frag cuts it, under the material's own alpha.

#include "textures.glsl"

layout(set = 1, binding = 3, std430) readonly buffer PixelRows {
    vec4 rows[];
} pixel_rows;

// As mesh.vert's with LEAF.
layout(location = 1) in vec2 uv;
layout(location = 2) flat in uvec4 material;

void main() {
    if (texture(Map(material.y), uv).a < pixel_rows.rows[material.z + 1u].w) {
        discard;
    }
}
