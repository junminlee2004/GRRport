// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

// The Upscaler setting's FSR 1: the EASU filter of AMD FidelityFX FSR 1 (MIT license, fsr1/), from
// the finished scene to the output's size. The filter wants a perceptual curve, and gamma 2.0 is
// the cheap one AMD names: it encodes the 48 values a pixel gathers.

layout(set = 0, binding = 0) uniform sampler2D scene;

#define A_GPU 1
#define A_GLSL 1
#include "fsr1/ffx_a.h"

#define FSR_EASU_F 1
AF4 FsrEasuRF(AF2 p) {
    return sqrt(textureGather(scene, p, 0));
}
AF4 FsrEasuGF(AF2 p) {
    return sqrt(textureGather(scene, p, 1));
}
AF4 FsrEasuBF(AF2 p) {
    return sqrt(textureGather(scene, p, 2));
}
#include "fsr1/ffx_fsr1.h"

vec3 Enlarged(uvec2 pixel, uvec2 size) {
    const uvec2 render = uvec2(textureSize(scene, 0));
    AU4 con0;
    AU4 con1;
    AU4 con2;
    AU4 con3;
    FsrEasuCon(con0, con1, con2, con3, AF1(render.x), AF1(render.y), AF1(render.x), AF1(render.y),
               AF1(size.x), AF1(size.y));
    AF3 colour;
    FsrEasuF(colour, pixel, con0, con1, con2, con3);
    return colour * colour;
}
