// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450

// The emulator's ImGui vertices (ImDrawVert) in its window's coordinates, to the renderer's
// window: clip = position * scale + translate.

layout(location = 0) in vec2 position;
layout(location = 1) in vec2 texcoord;
layout(location = 2) in vec4 colour;

layout(push_constant) uniform Constants {
    vec2 scale;
    vec2 translate;
} pc;

layout(location = 0) out vec2 uv;
layout(location = 1) out vec4 tint;

void main() {
    gl_Position = vec4(position * pc.scale + pc.translate, 0.0, 1.0);
    uv = texcoord;
    tint = colour;
}
