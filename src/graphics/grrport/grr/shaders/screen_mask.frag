// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450

// ComicDemoMask_fso into the comic's 8-bit mask: constant 0, a panel's mask value.

layout(push_constant) uniform Constants {
    // Where screen.frag's push constants hold it.
    layout(offset = 48) float value;
} pc;

layout(location = 0) out float target;

void main() {
    target = pc.value;
}
