// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require

// The geometry programs of the characters (G_CH_Main_2_*gso), their contour shells
// (G_CH_Contour_gso, G_CH_Contour_PT_gso) and the enemies' cores (G_EN_Core_gso): a shell's
// triangle that faces away from its first corner's normal is left out. With the draw's curve
// (Scene::Draw) each triangle becomes four, the new corners on the edges' middles pushed out by the
// corners' normals (by a quarter of the curve), a character's and a shell's only where the two
// corners' fourth position values add up above 0; their other values are the corners' means, but a
// character's shadow lookup point, which slides from the new corner. Without, the triangle goes
// through.

layout(triangles) in;
layout(triangle_strip, max_vertices = 8) out;

layout(location = 0) in vec3 in_from_eye[];
layout(location = 1) in vec2 in_uv[];
layout(location = 2) flat in uvec4 in_material[];
layout(location = 3) in vec3 in_world_normal[];
layout(location = 4) flat in uvec3 in_pixel[];
layout(location = 5) in vec2 in_uv1[];
layout(location = 6) in vec3 in_world_tangent[];
layout(location = 7) in vec3 in_world_binormal[];
layout(location = 8) in vec4 in_colour[];
layout(location = 9) in vec4 in_shadow_point[];
layout(location = 10) in vec4 model_position[];
layout(location = 11) in vec4 model_normal[];
layout(location = 12) flat in uint draw_index[];

layout(location = 0) out vec3 from_eye;
layout(location = 1) out vec2 uv;
layout(location = 2) flat out uvec4 material;
layout(location = 3) out vec3 world_normal;
layout(location = 4) flat out uvec3 pixel;
layout(location = 5) out vec2 uv1;
layout(location = 6) out vec3 world_tangent;
layout(location = 7) out vec3 world_binormal;
layout(location = 8) out vec4 colour;
layout(location = 9) out vec4 shadow_point;

// Scene::DrawContour and Scene::DrawOpaque.
const uint DrawContour = 0x80000000u;
const uint DrawOpaque = 0x40000000u;

// The frame's draws (Scene::Draw).
struct Draw {
    mat4 world_view_proj;
    uvec4 material;
    vec4 contour_plane;
    uvec4 contour;
    uvec4 pixel;
};
layout(set = 1, binding = 6, std430) readonly buffer Draws {
    Draw records[];
} draws;

#define FRAME_SET 1
#define FRAME_BINDING 0
#include "frame.glsl"
#include "transform.glsl"
#include "slide.glsl"

void Corner(int i) {
    from_eye = in_from_eye[i];
    uv = in_uv[i];
    material = in_material[0];
    world_normal = in_world_normal[i];
    pixel = in_pixel[0];
    uv1 = in_uv1[i];
    world_tangent = in_world_tangent[i];
    world_binormal = in_world_binormal[i];
    colour = in_colour[i];
    shadow_point = in_shadow_point[i];
    gl_Position = gl_in[i].gl_Position;
    EmitVertex();
}

// The middle of the edge from corner i to corner j.
void Middle(int i, int j, float curve) {
    const Draw draw = draws.records[draw_index[0]];
    const vec3 p = model_position[i].xyz;
    const vec3 q = model_position[j].xyz;
    const vec3 np = model_normal[i].xyz;
    const vec3 nq = model_normal[j].xyz;
    const bool core = (in_material[0].x & (DrawContour | DrawOpaque)) == 0u;
    const float flat_to = core || model_position[i].w + model_position[j].w > 0.0 ? 1.0 : 0.0;
    const float push = 0.25 * curve * flat_to;
    from_eye = (in_from_eye[i] + in_from_eye[j]) * 0.5 +
               in_world_normal[j] * (push * dot(q - p, nq)) -
               in_world_normal[i] * (push * dot(q - p, np));
    uv = (in_uv[i] + in_uv[j]) * 0.5;
    material = in_material[0];
    world_normal = (in_world_normal[i] + in_world_normal[j]) * 0.5;
    pixel = in_pixel[0];
    uv1 = (in_uv1[i] + in_uv1[j]) * 0.5;
    world_tangent = (in_world_tangent[i] + in_world_tangent[j]) * 0.5;
    world_binormal = (in_world_binormal[i] + in_world_binormal[j]) * 0.5;
    colour = (in_colour[i] + in_colour[j]) * 0.5;
    vec4 clip = Transform(draw.world_view_proj, Middle(p, np, q, nq, flat_to, curve));
    const vec3 place = frame.eye.xyz + from_eye;
    shadow_point = ShadowPoint((in_material[0].x & DrawOpaque) != 0u
                                   ? Slide(place, draw.contour_plane.xyz,
                                           vec3(draw.contour_plane.w,
                                                uintBitsToFloat(draw.contour.xy)))
                                   : place,
                               clip.w);
    // The game's depth runs from -w to w; Vulkan's from 0 to w.
    clip.z = (clip.z + clip.w) * 0.5;
    gl_Position = clip;
    EmitVertex();
}

void main() {
    const vec3 a = model_position[0].xyz;
    if ((in_material[0].x & DrawContour) != 0u &&
        dot(cross(model_position[1].xyz - a, model_position[2].xyz - a), model_normal[0].xyz) <
            0.0) {
        return;
    }
    const float curve = model_normal[0].w;
    if (curve == 0.0) {
        Corner(0);
        Corner(1);
        Corner(2);
        EndPrimitive();
        return;
    }
    Corner(0);
    Middle(0, 1, curve);
    Middle(2, 0, curve);
    Middle(1, 2, curve);
    Corner(2);
    EndPrimitive();
    Middle(0, 1, curve);
    Corner(1);
    Middle(1, 2, curve);
    EndPrimitive();
}
