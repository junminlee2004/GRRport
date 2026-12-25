// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450

// A draw that moves by itself (Scene::Mover), where this frame places it and where the last frame
// drawn did. The pixels are matched to the scene's by their depth with a tolerance, so the sums
// need not round as mesh.vert's do.

layout(location = 0) in vec3 position;
layout(location = 1) in uvec4 bone_index;
layout(location = 2) in vec4 bone_weight;
layout(location = 3) in vec4 vertex_normal;
// World * ViewProj of this frame and of the last, in the game's order: rows load as columns.
layout(location = 4) in vec4 now0;
layout(location = 5) in vec4 now1;
layout(location = 6) in vec4 now2;
layout(location = 7) in vec4 now3;
layout(location = 8) in vec4 last0;
layout(location = 9) in vec4 last1;
layout(location = 10) in vec4 last2;
layout(location = 11) in vec4 last3;
// A contour shell's plane, and its two widths, both 0 for any other draw.
layout(location = 12) in vec4 contour_plane;
layout(location = 13) in vec2 contour_width;
// The first bone rows of this frame and of the last, and the count of bones, 0 without a skin.
layout(location = 14) in uvec3 bones;

layout(set = 0, binding = 0, std430) readonly buffer Bones {
    vec4 rows[];
} now_bones;
layout(set = 0, binding = 1, std430) readonly buffer LastBones {
    vec4 rows[];
} last_bones;

// The clip positions' x, y and w.
layout(location = 0) out vec3 now;
layout(location = 1) out vec3 last;

vec3 Pushed(vec3 p, vec3 n) {
    if (contour_width == vec2(0.0)) {
        return p;
    }
    const float depth = -dot(contour_plane, vec4(p, 1.0));
    return p + normalize(n) * (depth - clamp(depth - contour_width.x, 0.0, contour_width.y));
}

void main() {
    vec4 here = vec4(position, 1.0);
    vec4 there = here;
    vec3 here_normal = vertex_normal.xyz;
    vec3 there_normal = here_normal;
    if (bones.z != 0u) {
        mat3x4 bone = mat3x4(0.0);
        mat3x4 last_bone = mat3x4(0.0);
        for (int i = 0; i < 4; i++) {
            const uint row = min(bone_index[i], bones.z - 1u) * 3u;
            for (int r = 0; r < 3; r++) {
                bone[r] += bone_weight[i] * now_bones.rows[bones.x + row + r];
                last_bone[r] += bone_weight[i] * last_bones.rows[bones.y + row + r];
            }
        }
        here.xyz = here * bone;
        there.xyz = there * last_bone;
        here_normal = vec4(here_normal, 0.0) * bone;
        there_normal = vec4(there_normal, 0.0) * last_bone;
    }
    here.xyz = Pushed(here.xyz, here_normal);
    there.xyz = Pushed(there.xyz, there_normal);
    vec4 clip = mat4(now0, now1, now2, now3) * here;
    now = clip.xyw;
    last = (mat4(last0, last1, last2, last3) * there).xyw;
    // As the scene's draws: the viewport runs from 1 to 0 (mesh.vert).
    clip.z = (clip.w - clip.z) * 0.5;
    gl_Position = clip;
}
