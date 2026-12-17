// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450

// The characters' contour shells' geometry programs (G_CH_Contour_gso, G_CH_Contour_PT_gso): a
// triangle that faces away from its first corner's normal is left out. With the draw's curve
// (Scene::Draw) each triangle becomes four, the new corners on the edges' middles pushed out by
// the corners' normals (by a quarter of the curve), only where the two corners' fourth position
// values add up above 0; their other values are the corners' means. Without, the triangle goes
// through. Any other draw goes through as well.

layout(triangles) in;
layout(triangle_strip, max_vertices = 8) out;

layout(location = 0) in vec3 in_world_position[];
layout(location = 1) in vec2 in_uv[];
layout(location = 2) flat in uvec4 in_material[];
layout(location = 3) in vec3 in_world_normal[];
layout(location = 4) flat in uvec3 in_pixel[];
layout(location = 5) in vec2 in_uv1[];
layout(location = 6) in vec3 in_world_tangent[];
layout(location = 7) in vec3 in_world_binormal[];
layout(location = 8) in vec4 in_colour[];
layout(location = 9) in vec4 model_position[];
layout(location = 10) in vec4 model_normal[];
layout(location = 11) flat in mat4 vertex_world_view_proj[];

layout(location = 0) out vec3 world_position;
layout(location = 1) out vec2 uv;
layout(location = 2) flat out uvec4 material;
layout(location = 3) out vec3 world_normal;
layout(location = 4) flat out uvec3 pixel;
layout(location = 5) out vec2 uv1;
layout(location = 6) out vec3 world_tangent;
layout(location = 7) out vec3 world_binormal;
layout(location = 8) out vec4 colour;

// Scene::DrawContour.
const uint DrawContour = 0x80000000u;

void Corner(int i) {
    world_position = in_world_position[i];
    uv = in_uv[i];
    material = in_material[0];
    world_normal = in_world_normal[i];
    pixel = in_pixel[0];
    uv1 = in_uv1[i];
    world_tangent = in_world_tangent[i];
    world_binormal = in_world_binormal[i];
    colour = in_colour[i];
    gl_Position = gl_in[i].gl_Position;
    EmitVertex();
}

// The middle of the edge from corner i to corner j.
void Middle(int i, int j, float curve) {
    const vec3 p = model_position[i].xyz;
    const vec3 q = model_position[j].xyz;
    const vec3 np = normalize(model_normal[i].xyz);
    const vec3 nq = normalize(model_normal[j].xyz);
    const vec3 edge = q - p;
    const float push = model_position[i].w + model_position[j].w > 0.0 ? 0.25 * curve : 0.0;
    const vec3 at = (p + q) * 0.5 + push * (nq * dot(edge, nq) - np * dot(edge, np));
    world_position = (in_world_position[i] + in_world_position[j]) * 0.5;
    uv = (in_uv[i] + in_uv[j]) * 0.5;
    material = in_material[0];
    world_normal = (in_world_normal[i] + in_world_normal[j]) * 0.5;
    pixel = in_pixel[0];
    uv1 = (in_uv1[i] + in_uv1[j]) * 0.5;
    world_tangent = (in_world_tangent[i] + in_world_tangent[j]) * 0.5;
    world_binormal = (in_world_binormal[i] + in_world_binormal[j]) * 0.5;
    colour = (in_colour[i] + in_colour[j]) * 0.5;
    vec4 clip = vertex_world_view_proj[0] * vec4(at, 1.0);
    // The game's depth runs from -w to w; Vulkan's from 0 to w.
    clip.z = (clip.z + clip.w) * 0.5;
    gl_Position = clip;
    EmitVertex();
}

void main() {
    const bool shell = (in_material[0].x & DrawContour) != 0u;
    const vec3 a = model_position[0].xyz;
    if (shell &&
        dot(cross(model_position[1].xyz - a, model_position[2].xyz - a), model_normal[0].xyz) <
            0.0) {
        return;
    }
    const float curve = model_normal[0].w;
    if (!shell || curve == 0.0) {
        Corner(0);
        Corner(1);
        Corner(2);
        EndPrimitive();
        return;
    }
    Corner(0);
    Middle(0, 1, curve);
    Middle(0, 2, curve);
    Middle(1, 2, curve);
    Corner(2);
    EndPrimitive();
    Middle(0, 1, curve);
    Corner(1);
    Middle(1, 2, curve);
    EndPrimitive();
}
