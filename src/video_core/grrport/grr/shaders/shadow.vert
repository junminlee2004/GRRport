// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require

// A shadow caster of the game drawn into one cascade: its World, the light's view-projection, then
// the cascade's crop, each rounded as the game's programs do (an enemy's matrix holds the first
// two). A vegetation caster may bend in the wind
// (G_BG_LeafShadow_Wind_vso), as its leaves do (mesh.vert); an enemy's moves along its normal by
// its displacement map first (G_EN_Main_Shadow_vso), as its body does (enemy.vert).

layout(push_constant) uniform Constants {
    // The light's view-projection: rows load as columns, as World does below.
    mat4 light_view_proj;
    // Of the light's clip space the cascade's scales of x and y, then their offsets.
    vec4 crop;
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
// The wind's direction in the mesh's space and its strength; the record's terms, as bits. An
// enemy's: its displacement map's coordinates along u and along v; their origin and the scale.
layout(location = 9) in vec4 wind;
layout(location = 10) in uvec4 terms;
layout(location = 11) in vec4 vertex_normal;
// A vegetation caster's cut as its third word, an enemy's displacement map as its fourth.
layout(location = 12) in uvec4 pixel;
layout(location = 13) in vec4 vertex_colour;

#include "skin.glsl"
#include "textures.glsl"
#include "transform.glsl"
#include "wind.glsl"

layout(location = 0) out vec2 uv;
layout(location = 1) flat out uint texture_index;
layout(location = 2) flat out uint leaf;
layout(location = 3) flat out float cut;

// Scene::DrawLeaf: a vegetation caster, its cut in the contour colour's first word.
const uint DrawLeaf = 0x04000000u;
const uint EnemyCategory = 0x25u;

void main() {
    const mat4 world = mat4(world0, world1, world2, world3);
    vec3 posed = position;
    if ((draw.x & 0xffu) == EnemyCategory) {
        const vec3 origin = uintBitsToFloat(terms.xyz);
        precise vec2 at = origin.xy + wind.zw * texcoord.y;
        at = at + wind.xy * texcoord.x;
        precise float out_by = 2.0 * textureLod(Map(pixel.w), at, 0.0).z - 1.0;
        out_by = origin.z * (vertex_colour.r * out_by);
        precise vec3 pushed = position + vertex_normal.xyz * out_by;
        posed = pushed;
    }
    // A draw of a mesh without skin has no bones (Scene::NoBones).
    if (draw.z != 0xffffffffu) {
        posed = Skin(posed, bone_index, bone_weight, draw.z, draw.w);
    }
    if ((draw.x & DrawWind) != 0u) {
        posed = Wind(posed, vertex_normal.xyz, wind, uintBitsToFloat(terms));
        // Unlike the leaf's own program, a caster's puts it back at that distance in the world.
        posed *= length(posed) / max(length(mat3(world) * posed), 1e-37);
    }
    precise vec4 clip = Transform(world, posed);
    if ((draw.x & 0xffu) != EnemyCategory) {
        clip = Transform(pc.light_view_proj, clip.xyz);
    }
    clip.xy = clip.xy * pc.crop.xy + pc.crop.zw;
    uv = texcoord;
    texture_index = draw.y;
    leaf = draw.x & DrawLeaf;
    cut = uintBitsToFloat(pixel.z);
    // The game's depth runs from -w to w; Vulkan's from 0 to w.
    clip.z = (clip.z + clip.w) * 0.5;
    gl_Position = clip;
}
