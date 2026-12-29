// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef DISTANCE_GLSL
#define DISTANCE_GLSL

// The distance the fog and the shadows' end go by, over the pixel's distance along the view: 1, as
// the game does, or with frame.view_slopes up to the distance from the eye.
float Aslant() {
    if (frame.view_slopes.x == 0.0) {
        return 1.0;
    }
    const vec2 aside = (2.0 * gl_FragCoord.xy * frame.pixel - 1.0) * frame.view_slopes;
    return sqrt(1.0 + dot(aside, aside));
}

float Distance(float depth) {
    return Along(depth) * Aslant();
}

#endif
