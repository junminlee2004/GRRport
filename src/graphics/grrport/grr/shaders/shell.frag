// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require

// The pixel programs of the characters' contour shells (G_CH_Contour_fso, G_CH_Contour_PT_fso):
// the draw's colour with alpha 0, but with CUT for the pixels the texture's alpha cuts. The
// pipeline culls the front faces. SHADED: the colour comes with the fog in it (Scene::Shell).

#ifdef SHADED
layout(push_constant) uniform Constants {
    // Behind draw.glsl's.
    layout(offset = 100) float red;
    float green;
    float blue;
} shell;
#else
#include "textures.glsl"
#include "draw.glsl"
#endif
#ifdef FOGGED
#define FRAME_SET 1
#define FRAME_BINDING 0
#include "frame.glsl"
#include "fogged.glsl"
#endif

#ifdef CUT
layout(location = 0) in vec2 uv;
#endif

layout(location = 0) out vec4 colour;
layout(location = 1) out float character;

// As in mesh.frag.
const float CharacterMask = 0.75;

void main() {
#ifdef CUT
    const float cut = uintBitsToFloat(draws.records[command.first_draw].contour.z);
    if (cut > 0.0 &&
        texture(Map(draws.records[command.first_draw].material.y), uv).a < cut) {
        discard;
    }
#endif
    character = CharacterMask;
#ifdef SHADED
    colour = vec4(shell.red, shell.green, shell.blue, 0.0);
#else
    // Four half floats.
    const uvec2 halves = draws.records[command.first_draw].pixel.zw;
    colour = vec4(unpackHalf2x16(halves.x), unpackHalf2x16(halves.y).x, 0.0);
#endif
#ifdef FOGGED
    const vec4 fog = DrawnFog();
    colour.rgb = mix(colour.rgb, Toned(fog.rgb, character), fog.a);
#endif
}
