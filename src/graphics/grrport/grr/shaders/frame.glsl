// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

// The frame's constants (Scene::FrameConstants), at FRAME_SET and FRAME_BINDING: the matrix in the
// game's order, rows as columns; the composite's variant (Scene::Composite*); the frame's light
// rows (Scene::LightRows), the composite's constants (Scene::CompositeRows), the sky pass's
// (Scene::SkyRows), the point lights' first pixel row and count, and the characters' shadow.
layout(set = FRAME_SET, binding = FRAME_BINDING, std140) uniform Frame {
    vec4 eye;
    uint cascades;
    uint cascades_with_casters;
    uint composite;
    uint shadow_mode;
    vec4 light[9];
    vec4 composite_constants[7];
    vec4 sky_constants[4];
    uvec4 point_lights;
    mat4 character_shadow;
    vec4 shadow_offset;
    vec4 shadow_split;
    vec4 cascade_texture[4];
    vec4 kept_turn;
    uint kept_cascade;
    float cascade_texel;
    uvec4 dither;
} frame;
