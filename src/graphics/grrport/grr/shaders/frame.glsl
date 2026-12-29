// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

// The frame's constants (Scene::FrameConstants), at FRAME_SET and FRAME_BINDING: the matrix in the
// game's order, rows as columns; the frame's light rows (Scene::LightRows), the sky pass's
// constants (Scene::SkyRows), the point lights' first pixel row and count, and the characters'
// shadow.
layout(set = FRAME_SET, binding = FRAME_BINDING, std140) uniform Frame {
    vec4 eye;
    uint cascades;
    uint cascades_with_casters;
    uint shadow_mode;
    uint fog;
    vec4 light[9];
    vec4 sky_constants[4];
    uvec4 point_lights;
    mat4 character_shadow;
    vec4 shadow_offset;
    vec4 shadow_split;
    vec4 cascade_texture[4];
    vec4 kept_turn;
    uint kept_cascade;
    float cascade_texel;
    vec2 pixel;
    vec3 clear_colour;
    uvec4 dither;
    vec4 to_cascades[12];
    vec2 view_slopes;
} frame;

// The distance along the view of a depth, by the near plane and 1 - near / far.
float Along(float depth) {
    return frame.sky_constants[0].w / (1.0 - depth * frame.sky_constants[1].w);
}
