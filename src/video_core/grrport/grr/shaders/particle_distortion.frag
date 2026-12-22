// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_nonuniform_qualifier : require

// JfParticle_Distortion_fso: the scene's copy at the pixel, pushed by the texture's red and green
// (2 t - 1, the green's by -16 / 9 for the 16:9 screen) times the colour's red; the alpha the
// texture's times the colour's.

#include "particle.glsl"

layout(set = 0, binding = 2) uniform texture2D textures[];
// By Scene::ScreenSampler bits: repeated or clamped, filtered or by point.
layout(set = 1, binding = 2) uniform sampler samplers[4];
// The scene's colour at half its size, as the frame's copy left it.
layout(set = 1, binding = 3) uniform texture2D scene_copy;

layout(location = 0) in vec2 uv;
layout(location = 1) in vec4 colour;
layout(location = 2) in float added;
layout(location = 3) flat in uint draw_index;

layout(location = 0) out vec4 target;

const uint SamplerClamp = 1u;

void main() {
    const Draw d = draws[draw_index];
    const vec4 map =
        texture(sampler2D(textures[nonuniformEXT(d.texture)], samplers[d.sampler_bits & 3u]), uv);
    // The game divides by its 1920 by 1080 target; the copy is half the scene's size.
    const vec2 size = vec2(textureSize(sampler2D(scene_copy, samplers[SamplerClamp]), 0));
    // As far across as down at every shape.
    const vec2 push = (16.0 / 9.0) * colour.r *
                      vec2(size.y / size.x * (2.0 * map.r - 1.0), 1.0 - 2.0 * map.g);
    const vec2 edge = 0.5 / size;
    const vec2 at = clamp(gl_FragCoord.xy / (2.0 * size) + push, edge, 1.0 - edge);
    const vec3 rgb = textureLod(sampler2D(scene_copy, samplers[SamplerClamp]), at, 0.0).rgb;
    target = vec4(rgb, map.a * colour.a);
}
