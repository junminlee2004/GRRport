// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require

// The depth of a draw that no texture cuts and no skin or wind bends, from its positions and its
// matrix alone: a solid draw of the scene where mesh.vert places it, or, with SHADOW, a shadow
// caster in a cascade where shadow.vert does.

#include "transform.glsl"

layout(location = 0) in vec3 position;
layout(location = 1) in vec4 matrix0;
layout(location = 2) in vec4 matrix1;
layout(location = 3) in vec4 matrix2;
layout(location = 4) in vec4 matrix3;

#ifdef SHADOW
layout(push_constant) uniform Constants {
    mat4 light_view_proj;
    vec4 crop;
} pc;
#else
// The colours are tested against this depth.
invariant gl_Position;
#endif

void main() {
    precise vec4 clip = Transform(mat4(matrix0, matrix1, matrix2, matrix3), position);
#ifdef SHADOW
    clip = Transform(pc.light_view_proj, clip.xyz);
    clip.xy = clip.xy * pc.crop.xy + pc.crop.zw;
    clip.z = (clip.z + clip.w) * 0.5;
#else
    clip.z = ViewportDepth(clip);
#endif
    gl_Position = clip;
}
