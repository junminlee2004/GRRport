// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

// What an effect or a particle writes at half the scene's size (Particles::HalfBlend), where both
// targets blend alike: its colour, with the share of the scene that it takes away; and in the
// second target's alpha how much of the scene's alpha, the ink contours' source, it takes away.
layout(constant_id = 0) const float SceneShare = 1.0;
layout(constant_id = 1) const float InkShare = 1.0;

layout(location = 0) out vec4 half_colour;
layout(location = 1) out vec4 half_ink;

// premultiplied: the colour, times its alpha already.
void WriteHalf(vec4 premultiplied) {
    half_colour = vec4(premultiplied.rgb, SceneShare * premultiplied.a);
    half_ink = vec4(0.0, 0.0, 0.0, InkShare * premultiplied.a);
}
