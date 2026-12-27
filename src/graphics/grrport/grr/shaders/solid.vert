// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require

// The depth of a draw that no texture cuts and no skin or wind bends, from its positions and its
// matrix alone: a solid draw of the scene where mesh.vert places it, or, with SHADOW, a shadow
// caster in a cascade where shadow.vert does.

#include "transform.glsl"

layout(location = 0) in vec3 position;

#ifdef SHADOW
// Of a solid caster the frame holds World alone.
layout(set = 1, binding = 6, std430) readonly buffer Worlds {
    mat4 worlds[];
};
layout(push_constant) uniform Constants {
    mat4 light_view_proj;
    vec4 crop;
} pc;
#else
#define OF_VERTEX
#include "draw.glsl"
// The colours are tested against this depth.
invariant gl_Position;
#endif

void main() {
#ifdef SHADOW
    precise vec4 clip = Transform(worlds[gl_InstanceIndex], position);
    clip = Transform(pc.light_view_proj, clip.xyz);
    clip.xy = clip.xy * pc.crop.xy + pc.crop.zw;
    clip.z = (clip.z + clip.w) * 0.5;
#else
    precise vec4 clip = Transform(draws.records[gl_InstanceIndex].world_view_proj, position);
    clip.z = ViewportDepth(clip);
#endif
    gl_Position = clip;
}
