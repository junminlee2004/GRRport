// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

// The frame's draws (Scene::Draw), and the first draw of the command being drawn, pushed for each
// command (Thread::DrawCommands): a value read through it is one for all a wave's pixels, so no
// loop goes over a wave's textures and no register holds the value per pixel.
struct Draw {
    mat4 world_view_proj;
    uvec4 material;
    vec4 contour_plane;
    uvec4 contour;
    uvec4 pixel;
};
layout(set = 1, binding = 6, std430) readonly buffer Draws {
    Draw records[];
} draws;
// Behind the vertex programs' constants.
layout(push_constant) uniform Command {
    layout(offset = 84) uint first_draw;
} command;
