// SPDX-FileCopyrightText: Copyright (c) 2024, Qualcomm Innovation Center, Inc. All rights reserved.
// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: BSD-3-Clause

// SGSR 2's constants (upscale_passes.cpp). The jitter is in render pixels, +x right and +y down;
// cameraFovAngleHor is tan(vertical field of view / 2) * width / height.
layout(push_constant) uniform Params {
    uvec2 renderSize;
    uvec2 displaySize;
    vec2 renderSizeRcp;
    vec2 displaySizeRcp;
    vec2 jitterOffset;
    float cameraFovAngleHor;
    uint reset;
} params;

// The render pixel after pos in x and y, at most the last.
ivec2 NextTexel(ivec2 pos) {
    return min(pos + 1, ivec2(params.renderSize) - 1);
}
