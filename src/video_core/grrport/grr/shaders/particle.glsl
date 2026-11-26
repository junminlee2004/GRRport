// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

// The frame's particle draws (Scene::ParticleDraw) at set 1.

struct Draw {
    uint quads;
    uint vertices;
    uint constants;
    uint texture;
    uint sampler_bits;
    uint alpha_step;
    uint blend;
    float scale;
};

layout(set = 1, binding = 0, std430) readonly buffer Draws {
    Draw draws[];
};
