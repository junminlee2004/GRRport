// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require

// The background's plain stand-ins (G_BG_Dummy_fso, Scene::Header::stand_ins): how far the surface
// faces the eye, in the colour as in the alpha, as mesh.frag gives them. Of a mesh without normals
// the face's, turned to the eye.

#define FRAME_SET 1
#define FRAME_BINDING 0
#include "frame.glsl"
#include "ink.glsl"
#include "fogged.glsl"

// As mesh.vert's.
layout(location = 0) in vec3 from_eye;
layout(location = 3) in vec3 world_normal;

layout(location = 0) out vec4 colour;
layout(location = 1) out float character;

void main() {
    const vec3 to_eye = -from_eye;
    vec3 normal = world_normal;
    if (dot(normal, normal) <= 1e-8) {
        normal = cross(dFdx(from_eye), dFdy(from_eye));
        normal = dot(normal, to_eye) < 0.0 ? -normal : normal;
    }
    const float facing = max(dot(normalize(normal), normalize(to_eye)), 0.0);
    const vec4 fog = DrawnFog();
    colour = vec4(mix(vec3(facing), fog.rgb, fog.a), Ink(facing));
    character = 0.0;
}
