// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

// The game's textures (Textures::SetLayout). A draw names one by its descriptor, whose top two bits
// are how its coordinates end, as the texture's sampler says (Textures::FindMap): the first for u,
// the second for v, 0 repeated and 1 clamped. The samplers stand in that order; the first repeats.
layout(set = 0, binding = 1) uniform sampler samplers[4];
layout(set = 0, binding = 2) uniform texture2D textures[];

#define Map(descriptor)                                             \
    sampler2D(textures[nonuniformEXT((descriptor) & 0x3fffffffu)],  \
              samplers[nonuniformEXT((descriptor) >> 30u)])
