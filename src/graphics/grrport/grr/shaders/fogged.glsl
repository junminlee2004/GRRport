// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

// The fog in the scene's own draws: the game's sky pass would read and write the whole scene once
// more for it.

layout(set = 1, binding = 8) uniform sampler2D sky;
#include "fog.glsl"

vec4 DrawnFog() {
    return frame.fog != 0u ? Fog(gl_FragCoord.z) : vec4(0.0);
}
