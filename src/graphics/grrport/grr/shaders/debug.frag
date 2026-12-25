// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450

layout(location = 0) in vec3 colour;

layout(location = 0) out vec4 target;
// The scene's characters' mask: no character.
layout(location = 1) out float character;

void main() {
    target = vec4(colour, 1.0);
    character = 0.0;
}
