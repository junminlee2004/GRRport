// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

// Where a solid caster's point lies in the clip space of a cascade.
vec4 InCascade(mat4 world, vec3 position, mat4 light_view_proj, vec4 crop) {
    precise vec4 clip = Transform(world, position);
    clip = Transform(light_view_proj, clip.xyz);
    clip.xy = clip.xy * crop.xy + crop.zw;
    clip.z = (clip.z + clip.w) * 0.5;
    return clip;
}
