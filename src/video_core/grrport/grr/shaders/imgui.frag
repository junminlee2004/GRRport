// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450

// The emulator's ImGui draws: the vertex colour times the texture, as its backend draws them.

layout(set = 0, binding = 0) uniform sampler2D source;

layout(location = 0) in vec2 uv;
layout(location = 1) in vec4 tint;

layout(location = 0) out vec4 target;

void main() {
    target = tint * texture(source, uv);
}
