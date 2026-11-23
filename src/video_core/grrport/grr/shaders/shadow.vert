// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require

// A shadow caster of the game drawn into one cascade: its World, then the cascade's
// view-projection, both in the game's order.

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

#include "skin.glsl"

layout(location = 0) out vec2 uv;
layout(location = 1) flat out uint texture_index;

void main() {
    const mat4 world = mat4(world0, world1, world2, world3);
    // A draw of a mesh without skin has no bones (Scene::NoBones).
    const vec3 posed = draw.z != 0xffffffffu
                           ? Skin(position, bone_index, bone_weight, draw.z, draw.w)
                           : position;
    vec4 clip = pc.cascade_view_proj * (world * vec4(posed, 1.0));
    uv = texcoord;
    texture_index = draw.y;
    // The game's depth runs from -w to w; Vulkan's from 0 to w.
    clip.z = (clip.z + clip.w) * 0.5;
    gl_Position = clip;
}
