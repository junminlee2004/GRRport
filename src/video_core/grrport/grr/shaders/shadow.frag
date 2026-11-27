// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_EXT_nonuniform_qualifier : require

// A shadow caster's depth, cut where its texture's alpha is under one half.

layout(set = 0, binding = 2) uniform texture2D textures[];
layout(set = 0, binding = 1) uniform sampler linear_sampler;

layout(location = 0) in vec2 uv;
layout(location = 1) flat in uint texture_index;

void main() {
    const float alpha =
        texture(sampler2D(textures[nonuniformEXT(texture_index)], linear_sampler), uv).a;
    if (alpha < 0.5) {
        discard;
    }
}
