// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450

// How far the pixel's surface moved from this frame to the last one drawn, in clip space (x right,
// y up, 2 across the picture), without the jitter. CAMERA: every pixel, as still in the world at
// the scene's depth. Else the pixels of a draw that moves by itself (motion.vert).

layout(set = 0, binding = 2) uniform sampler2D scene_depth;

layout(push_constant) uniform Constants {
    // A clip position's x, y, 1 and w to the last frame's x, y, z and w.
    mat4 reprojection;
    // 1 / w of a depth d from 0 to 1 is x (2 d - 1) + y.
    vec2 inverse_w;
    // In pixels.
    vec2 jitter;
} pc;

layout(location = 0) out vec2 motion;

#ifndef CAMERA
layout(location = 0) in vec3 now;
layout(location = 1) in vec3 last;
#endif

void main() {
    const float depth = texelFetch(scene_depth, ivec2(gl_FragCoord.xy), 0).x;
    const float scene_inverse_w = max(pc.inverse_w.x * (2.0 * depth - 1.0) + pc.inverse_w.y, 1e-7);
#ifdef CAMERA
    vec2 place = (gl_FragCoord.xy - pc.jitter) / vec2(textureSize(scene_depth, 0)) * 2.0 - 1.0;
    place.y = -place.y;
    const float w = 1.0 / scene_inverse_w;
    const vec4 before = pc.reprojection * vec4(place * w, 1.0, w);
    motion = before.w > 0.0 ? before.xy / before.w - place : vec2(0.0);
#else
    // Where another surface shows, or a texture cut the draw: 2 % of the distance takes in what the
    // geometry programs bend.
    if (last.z <= 0.0 || abs(scene_inverse_w / gl_FragCoord.w - 1.0) > 0.02) {
        discard;
    }
    motion = last.xy / last.z - now.xy / now.z;
#endif
}
