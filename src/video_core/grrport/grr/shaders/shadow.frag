// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_EXT_nonuniform_qualifier : require

// A shadow caster's depth, cut where its texture's alpha is under one half (GfxMaterialShadowPT_fso),
// a vegetation caster's where three times its texture's red is under its cut
// (G_BG_LeafShadow_PT_fso).

layout(set = 0, binding = 2) uniform texture2D textures[];
layout(set = 0, binding = 1) uniform sampler linear_sampler;

layout(location = 0) in vec2 uv;
layout(location = 1) flat in uint texture_index;
layout(location = 2) flat in uint leaf;
layout(location = 3) flat in float cut;

void main() {
    const vec4 texel = texture(sampler2D(textures[nonuniformEXT(texture_index)], linear_sampler), uv);
    if (leaf != 0u ? texel.r * 3.0 < cut : texel.a < 0.5) {
        discard;
    }
}
