// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require

// A mesh of the game drawn with its item's World * ViewProj; the world position, for the face
// normal, comes back through the inverse of the camera's view-projection. A contour shell is first
// pushed out along its normals as the game's contour vertex shaders do (G_CH_Contour_Export_vso,
// G_CH_Contour_Export_Skin_vso). A sky or cloud draw goes at its fixed depth k, as the game's
// G_BG_Sky_vso and G_BG_Cloud_vso do: clip z = k w, so its far plane never cuts it. A leaf may bend
// in the wind (G_BG_Leaf_Wind_vso). With GEOMETRY a contour shell's geometry program
// (contour.geom) also takes the vertex in the mesh's space.

layout(push_constant) uniform Constants {
    // The inverse of the game's view-projection in its order: rows load as columns, as the
    // per-draw World * ViewProj does below.
    mat4 inverse_view_proj;
    vec4 eye;
    uint kind;
} pc;

layout(location = 0) in vec3 position;
layout(location = 1) in vec4 world_view_proj0;
layout(location = 2) in vec4 world_view_proj1;
layout(location = 3) in vec4 world_view_proj2;
layout(location = 4) in vec4 world_view_proj3;
// The draw's queue category and flags, texture descriptor, first bone row and bone count.
layout(location = 5) in uvec4 draw;
// The first texture coordinates and the second.
layout(location = 6) in vec4 texcoord;
layout(location = 7) in uvec4 bone_index;
layout(location = 8) in vec4 bone_weight;
// A contour shell's plane in the mesh's space; its two widths and cut, as bits.
layout(location = 9) in vec4 contour_plane;
layout(location = 10) in uvec4 contour;
layout(location = 11) in vec4 vertex_normal;
// The first row of the draw's pixel constants in the frame's pixel rows and their count, and a
// contour shell's colour in four half floats.
layout(location = 12) in uvec4 draw_pixel;
layout(location = 13) in vec4 vertex_colour;
layout(location = 14) in vec4 vertex_tangent;
layout(location = 15) in vec4 vertex_binormal;

// Scene::DrawContour, Scene::DrawOpaque, Scene::DrawFixedDepth and Scene::DrawLeaf; a leaf's
// variant bit Scene::LeafSlide.
const uint DrawContour = 0x80000000u;
const uint DrawOpaque = 0x40000000u;
const uint DrawFixedDepth = 0x20000000u;
const uint DrawLeaf = 0x04000000u;
const uint DrawVariantShift = 8u;
const uint LeafSlide = 32u;

// The pixel constants of the frame's items (Scene::PixelOffset), a ShadowCast leaf's slide too.
layout(set = 1, binding = 3, std430) readonly buffer PixelRows {
    vec4 rows[];
} pixel_rows;

#include "skin.glsl"

#include "wind.glsl"

layout(location = 0) out vec3 world_position;
layout(location = 1) out vec2 uv;
// The draw's queue category and flags, texture descriptor, and a contour shell's colour in four
// half floats.
layout(location = 2) flat out uvec4 material;
layout(location = 3) out vec3 world_normal;
// The first row of the draw's pixel constants and their count, and a contour shell's cut.
layout(location = 4) flat out uvec3 pixel;
// The second texture coordinates, and the tangent and binormal turned as the normal is.
layout(location = 5) out vec2 uv1;
layout(location = 6) out vec3 world_tangent;
layout(location = 7) out vec3 world_binormal;
layout(location = 8) out vec4 colour;
#ifdef GEOMETRY
// The vertex pushed out, its position's fourth value as w; its normal, the draw's curve as w.
layout(location = 9) out vec4 model_position;
layout(location = 10) out vec4 model_normal;
layout(location = 11) flat out mat4 vertex_world_view_proj;
#endif

void main() {
    const mat4 world_view_proj =
        mat4(world_view_proj0, world_view_proj1, world_view_proj2, world_view_proj3);
    vec3 posed = position;
    vec3 normal = vertex_normal.xyz;
    vec3 tangent = vertex_tangent.xyz;
    vec3 binormal = vertex_binormal.xyz;
    // A draw of a mesh without skin has no bones (Scene::NoBones).
    if (draw.z != 0xffffffffu) {
        SkinWithFrame(posed, normal, tangent, binormal, bone_index, bone_weight, draw.z, draw.w);
    }
    if ((draw.x & DrawWind) != 0u) {
        posed = Wind(posed, normal, contour_plane, uintBitsToFloat(contour));
    }
    if ((draw.x & DrawContour) != 0u) {
        // Out by the depth past the plane, less the part of it between the two widths.
        const float depth = -dot(contour_plane, vec4(posed, 1.0));
        posed += normal * (depth - clamp(depth - uintBitsToFloat(contour.x), 0.0,
                                         uintBitsToFloat(contour.y)));
    }
#ifdef GEOMETRY
    model_position = vec4(posed, vertex_normal.w);
    model_normal = vec4(normal, uintBitsToFloat(contour.w));
    vertex_world_view_proj = world_view_proj;
#endif
    vec4 clip = world_view_proj * vec4(posed, 1.0);
    const vec4 world = pc.inverse_view_proj * clip;
    world_position = world.xyz / world.w;
    uv = texcoord.xy;
    uv1 = texcoord.zw;
    colour = vertex_colour;
    // A character's shadow lookup point, as its geometry program (G_CH_Main_2_gso) makes it: slid
    // along its row 12 to the first face of the box at row 13 it reaches, so the character does
    // not shadow itself. Out through colour, which a character's pixel program does not take.
    if ((draw.x & DrawOpaque) != 0u) {
        const vec3 toward = contour_plane.xyz;
        const vec3 t =
            (vec3(contour_plane.w, uintBitsToFloat(contour.xy)) - world_position) / toward;
        colour = vec4(all(notEqual(toward, vec3(0.0)))
                          ? world_position + toward * min(min(t.x, t.y), t.z)
                          : world_position,
                      1.0);
    }
    // A ShadowCast leaf's (G_BG_Leaf_ShadowCast_*_vso) the same way, along its record's third row
    // to the box at its fourth (Scene::LeafSlide); an axis the row does not move along has no face.
    if ((draw.x & DrawLeaf) != 0u && ((draw.x >> DrawVariantShift) & LeafSlide) != 0u) {
        const vec3 toward = pixel_rows.rows[draw_pixel.z].xyz;
        const vec3 corner = pixel_rows.rows[draw_pixel.z + 1u].xyz;
        float t = 3.0e38;
        for (int i = 0; i < 3; i++) {
            if (toward[i] != 0.0) {
                t = min(t, (corner[i] - world_position[i]) / toward[i]);
            }
        }
        colour = vec4(any(notEqual(toward, vec3(0.0))) ? world_position + toward * t
                                                       : world_position,
                      1.0);
    }
    world_tangent = (pc.inverse_view_proj * (world_view_proj * vec4(tangent, 0.0))).xyz;
    world_binormal = (pc.inverse_view_proj * (world_view_proj * vec4(binormal, 0.0))).xyz;
    material = uvec4(draw.xy, draw_pixel.zw);
    pixel = uvec3(draw_pixel.xy, contour.z);
    // World * ViewProj, then the inverse of the view-projection, turns a direction as World does.
    world_normal = dot(normal, normal) > 0.0
                       ? (pc.inverse_view_proj * (world_view_proj * vec4(normal, 0.0))).xyz
                       : vec3(0.0);
    if ((draw.x & DrawFixedDepth) != 0u) {
        clip.z = uintBitsToFloat(contour.w) * clip.w;
    }
    // The game's depth runs from -w to w; Vulkan's from 0 to w.
    clip.z = (clip.z + clip.w) * 0.5;
    gl_Position = clip;
}
