// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require

// A shadow caster of the game drawn into one cascade: its World, then the cascade's
// view-projection, both in the game's order. A vegetation caster may bend in the wind
// (G_BG_LeafShadow_Wind_vso), as its leaves do (mesh.vert).

layout(push_constant) uniform Constants {
    // The cascade's view-projection: rows load as columns, as World does below.
    mat4 cascade_view_proj;
    vec4 eye;
    uint kind;
} pc;

layout(location = 0) in vec3 position;
layout(location = 1) in vec4 world0;
layout(location = 2) in vec4 world1;
layout(location = 3) in vec4 world2;
layout(location = 4) in vec4 world3;
// The caster's queue category, texture descriptor, first bone row and bone count.
layout(location = 5) in uvec4 draw;
layout(location = 6) in vec2 texcoord;
layout(location = 7) in uvec4 bone_index;
layout(location = 8) in vec4 bone_weight;
// The wind's direction in the mesh's space and its strength; the record's terms, as bits.
layout(location = 9) in vec4 wind;
layout(location = 10) in uvec4 terms;
layout(location = 11) in vec4 vertex_normal;
layout(location = 12) in uvec4 pixel;

#include "skin.glsl"
#include "wind.glsl"

layout(location = 0) out vec2 uv;
layout(location = 1) flat out uint texture_index;
layout(location = 2) flat out uint leaf;
layout(location = 3) flat out float cut;

// Scene::DrawLeaf: a vegetation caster, its cut in the contour colour's first word.
const uint DrawLeaf = 0x04000000u;

void main() {
    const mat4 world = mat4(world0, world1, world2, world3);
    // A draw of a mesh without skin has no bones (Scene::NoBones).
    vec3 posed = draw.z != 0xffffffffu ? Skin(position, bone_index, bone_weight, draw.z, draw.w)
                                       : position;
    if ((draw.x & DrawWind) != 0u) {
        posed = Wind(posed, vertex_normal.xyz, wind, uintBitsToFloat(terms));
    }
    vec4 clip = pc.cascade_view_proj * (world * vec4(posed, 1.0));
    uv = texcoord;
    texture_index = draw.y;
    leaf = draw.x & DrawLeaf;
    cut = uintBitsToFloat(pixel.z);
    // The game's depth runs from -w to w; Vulkan's from 0 to w.
    clip.z = (clip.z + clip.w) * 0.5;
    gl_Position = clip;
}
