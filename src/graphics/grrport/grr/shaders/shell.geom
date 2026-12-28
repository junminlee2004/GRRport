// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require

// The geometry programs of the characters' contour shells (G_CH_Contour_gso,
// G_CH_Contour_PT_gso): a triangle that faces away from its first corner's normal is left out. With
// the draw's curve (Scene::Draw) each triangle becomes four, the new corners on the edges' middles
// pushed out by the corners' normals where the two corners' fourth position values add up above 0;
// without, the triangle goes through. AMD's compiler keeps the corners on the chip up to 128
// values, those of three corners in and eight out: 12 and 8 each are 100. Above, they would go
// through memory. CUT, for the shells that their texture cuts, hands its coordinates on.

layout(triangles) in;
layout(triangle_strip, max_vertices = 8) out;

// The vertex in the mesh's space comes as gl_Position, with the fourth value.
layout(location = 0) in vec3 model_normal[];
#ifdef CUT
layout(location = 1) in vec2 vertex_uv[];

layout(location = 0) out vec2 uv;
#endif

#include "draw.glsl"
#include "transform.glsl"

// A place in the mesh's space on the screen.
vec4 Clip(vec3 at) {
    vec4 clip = Transform(draws.records[command.first_draw].world_view_proj, at);
    // The game's depth runs from -w to w; Vulkan's from 0 to w.
    clip.z = ViewportDepth(clip);
    return clip;
}

// The corner i, or the middle of the edge from it to corner j.
void Emit(vec4 clip, int i, int j) {
#ifdef CUT
    uv = (vertex_uv[i] + vertex_uv[j]) * 0.5;
#endif
    gl_Position = clip;
    EmitVertex();
}

// The middle of the edge from corner i to corner j.
vec3 MiddleOf(int i, int j, float curve) {
    const vec4 a = gl_in[i].gl_Position;
    const vec4 b = gl_in[j].gl_Position;
    return Middle(a.xyz, model_normal[i], b.xyz, model_normal[j], a.w + b.w > 0.0 ? 1.0 : 0.0,
                  curve);
}

void main() {
    const vec3 a = gl_in[0].gl_Position.xyz;
    const vec3 b = gl_in[1].gl_Position.xyz;
    const vec3 c = gl_in[2].gl_Position.xyz;
    if (dot(cross(b - a, c - a), model_normal[0]) < 0.0) {
        return;
    }
    const vec4 clip_a = Clip(a);
    const vec4 clip_b = Clip(b);
    const vec4 clip_c = Clip(c);
    const float curve = uintBitsToFloat(draws.records[command.first_draw].contour.w);
    if (curve == 0.0) {
        Emit(clip_a, 0, 0);
        Emit(clip_b, 1, 1);
        Emit(clip_c, 2, 2);
        EndPrimitive();
        return;
    }
    const vec4 ab = Clip(MiddleOf(0, 1, curve));
    const vec4 bc = Clip(MiddleOf(1, 2, curve));
    const vec4 ca = Clip(MiddleOf(2, 0, curve));
    Emit(clip_a, 0, 0);
    Emit(ab, 0, 1);
    Emit(ca, 2, 0);
    Emit(bc, 1, 2);
    Emit(clip_c, 2, 2);
    EndPrimitive();
    Emit(ab, 0, 1);
    Emit(clip_b, 1, 1);
    Emit(bc, 1, 2);
    EndPrimitive();
}
