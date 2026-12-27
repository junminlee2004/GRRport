// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

// The fog the game's sky pass lays over the scene (GfxRenderPassSkyFog_fso, FUN_006759f0), for a
// pixel of the depth at: its colour, and how much of it covers the pixel. From the distance z along
// the view: the fog's colour, mixed to the sky by how far z is past where the sky shows through;
// the fog curve of how far z is past where the fog starts.

vec4 Fog(float at) {
    // Rows: the starts and the near plane; the reciprocal lengths and 1 - near / far; the fog's
    // colour; the sky's brightness, the characters' tone factor and the fog curve.
    const vec4 starts = frame.sky_constants[0];
    const vec4 lengths = frame.sky_constants[1];
    const vec4 sky_values = frame.sky_constants[3];
    const float z = starts.w / (1.0 - at * lengths.w);
    const float fog = clamp(lengths.x * z - starts.x * lengths.x, 0.0, 1.0);
    if (fog == 0.0) {
        return vec4(0.0);
    }
    const float through = clamp(lengths.y * z - starts.y * lengths.y, 0.0, 1.0);
    vec3 colour = frame.sky_constants[2].rgb;
    if (through != 0.0) {
        const vec3 behind = textureLod(sky, gl_FragCoord.xy * frame.pixel, 0.0).rgb;
        colour = mix(colour, sky_values.x * behind, through);
    }
    return vec4(colour, sky_values.w * fog / (fog + sky_values.z));
}

// The fog's colour by the scene's mask: on a character times the characters' tone factor, which the
// composite divides out. The mask holds less for an enemy (Scene::EnemyMask).
vec3 Toned(vec3 fog, float mask) {
    return mask < 0.5 ? fog : fog * frame.sky_constants[3].y;
}
