// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450

// Debug lines in the game's world, seen through its camera: a grid on the plane y = 0 around the
// eye with the world axes at the origin, or one cross per drawn item at its position.

layout(push_constant) uniform Constants {
    // The game's view-projection in its order. Its rows load as this matrix's columns, so this
    // matrix times a column vector is the game's row vector times the view-projection.
    mat4 view_proj;
    vec4 eye;
    // 0 draws the grid and the axes, 1 the item crosses.
    uint kind;
} pc;

layout(location = 0) in vec3 marker_position;
layout(location = 1) in uint marker_category;

layout(location = 0) out vec3 colour;

const int GridLines = 101;
const float GridStep = 4.0;
const float CrossHalf = 0.25;

vec3 CategoryColour(uint category) {
    const float hue = fract(float(category) * 0.618034);
    return clamp(abs(fract(hue + vec3(0.0, 2.0 / 3.0, 1.0 / 3.0)) * 6.0 - 3.0) - 1.0, 0.0, 1.0);
}

vec3 GridPoint(int vertex) {
    const int line = vertex / 2;
    const float end = float(vertex % 2) * 2.0 - 1.0;
    const float half_size = float(GridLines - 1) * 0.5 * GridStep;
    const vec2 centre = floor(pc.eye.xz / GridStep) * GridStep;
    const float across = float(line % GridLines) * GridStep - half_size;
    colour = vec3(0.35);
    if (line < GridLines) {
        return vec3(centre.x + across, 0.0, centre.y + end * half_size);
    }
    return vec3(centre.x + end * half_size, 0.0, centre.y + across);
}

vec3 AxisPoint(int vertex) {
    const int axis = vertex / 2;
    vec3 point = vec3(0.0);
    point[axis] = float(vertex % 2) * 4.0;
    colour = vec3(0.0);
    colour[axis] = 1.0;
    return point;
}

void main() {
    vec3 position;
    if (pc.kind == 0u) {
        const int grid_vertices = 2 * 2 * GridLines;
        position = gl_VertexIndex < grid_vertices ? GridPoint(gl_VertexIndex)
                                                  : AxisPoint(gl_VertexIndex - grid_vertices);
    } else {
        vec3 offset = vec3(0.0);
        offset[gl_VertexIndex / 2] = (float(gl_VertexIndex % 2) * 2.0 - 1.0) * CrossHalf;
        position = marker_position + offset;
        colour = CategoryColour(marker_category);
    }
    vec4 clip = pc.view_proj * vec4(position, 1.0);
    // The game's depth runs from -w to w; Vulkan's from 0 to w.
    clip.z = (clip.w - clip.z) * 0.5;
    gl_Position = clip;
}
