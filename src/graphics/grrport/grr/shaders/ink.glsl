// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include "distance.glsl"

// The scene's alpha, the ink contours' signal, for a pixel whose surface gives it signal: with the
// fog, less by how far the pixel lies past where the contours fade. The game fades the whole
// scene's alpha afterwards (GfxRenderPassSkyContourAlpha_fso), from the same depth.
float Ink(float signal) {
    const vec4 starts = frame.sky_constants[0];
    const vec4 lengths = frame.sky_constants[1];
    const float z = Distance(gl_FragCoord.z);
    return signal * (1.0 - clamp(lengths.z * z - starts.z * lengths.z, 0.0, 1.0));
}
