// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450
#extension GL_GOOGLE_include_directive : require

// A mesh of the game drawn with its item's World * ViewProj; its world position less the eye's
// comes back from the clip position's x, y and w. A contour shell is first
// pushed out along its normals as the game's contour vertex shaders do (G_CH_Contour_Export_vso,
// G_CH_Contour_Export_Skin_vso). A sky or cloud draw goes at its fixed depth k, as the game's
// G_BG_Sky_vso and G_BG_Cloud_vso do: clip z = k w, so its far plane never cuts it. A leaf may bend
// in the wind (G_BG_Leaf_Wind_vso). With GEOMETRY a character's or an enemy core's geometry program
// (contour.geom) also takes the vertex in the mesh's space. With MAIN the draws are the plain
// background's alone (Scene::SolidRun::main), whose pixel program reads less; with STAND_IN the
// plain stand-ins' (Scene::Header::stand_ins), whose pixel program (standin.frag) reads least; with
// LEAF the leaves' (Scene::Header::leaves) and the cut draws' depth (cut.frag).

layout(push_constant) uniform Constants {
    // Scene::Header::clip_to_world, in the game's order: rows load as columns, as the per-draw
    // World * ViewProj does below.
    mat4 clip_to_world;
    vec4 eye;
    uint kind;
} pc;

layout(location = 0) in vec3 position;
// The first texture coordinates and the second.
layout(location = 6) in vec4 texcoord;
layout(location = 7) in uvec4 bone_index;
layout(location = 8) in vec4 bone_weight;
layout(location = 11) in vec4 vertex_normal;
layout(location = 13) in vec4 vertex_colour;
layout(location = 14) in vec4 vertex_tangent;
layout(location = 15) in vec4 vertex_binormal;

#define OF_VERTEX
#include "draw.glsl"
mat4 world_view_proj = draws.records[gl_InstanceIndex].world_view_proj;
// The draw's queue category and flags, texture descriptor, first bone row and bone count.
uvec4 draw = draws.records[gl_InstanceIndex].material;
// A contour shell's plane in the mesh's space; its two widths and cut, as bits.
vec4 contour_plane = draws.records[gl_InstanceIndex].contour_plane;
uvec4 contour = draws.records[gl_InstanceIndex].contour;
// The first row of the draw's pixel constants in the frame's pixel rows and their count, and a
// contour shell's colour in four half floats.
uvec4 draw_pixel = draws.records[gl_InstanceIndex].pixel;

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

#define FRAME_SET 1
#define FRAME_BINDING 0
#include "frame.glsl"
#include "skin.glsl"
#include "transform.glsl"
#include "slide.glsl"
#include "wind.glsl"

// The world position less the eye's.
layout(location = 0) out vec3 from_eye;
#ifndef STAND_IN
layout(location = 1) out vec2 uv;
#endif
#if defined(MAIN) || defined(LEAF)
// As in mesh.frag.
layout(location = 2) flat out uvec4 material;
#endif
#ifdef LEAF
// A leaf's pixels read none of these.
vec3 world_normal;
vec2 uv1;
vec3 world_tangent;
vec3 world_binormal;
vec4 colour;
#else
layout(location = 3) out vec3 world_normal;
#endif
// The second texture coordinates, and the tangent and binormal turned as the normal is.
#if !defined(MAIN) && !defined(STAND_IN) && !defined(LEAF)
layout(location = 5) out vec2 uv1;
layout(location = 6) out vec3 world_tangent;
layout(location = 7) out vec3 world_binormal;
layout(location = 8) out vec4 colour;
#endif
#ifndef STAND_IN
// The shadow's coordinates (ShadowPoint).
layout(location = 9) out vec4 shadow_point;
#endif
#ifdef GEOMETRY
// The vertex, its position's fourth value as w, and its normal.
layout(location = 10) out vec4 model_position;
layout(location = 11) out vec3 model_normal;
// The draw, as an index into the frame's draws.
layout(location = 12) flat out uint draw_index;
#endif

// The solid draws' depth and their colours come from two pipelines, which must place them alike.
invariant gl_Position;

void main() {
    vec3 posed = position;
    vec3 normal = vertex_normal.xyz;
    vec3 tangent = vertex_tangent.xyz;
    vec3 binormal = vertex_binormal.xyz;
#if !defined(MAIN) && !defined(STAND_IN)
    // A draw of a mesh without skin has no bones (Scene::NoBones).
    if (draw.z != 0xffffffffu) {
        SkinWithFrame(posed, normal, tangent, binormal, bone_index, bone_weight, draw.z, draw.w);
    }
    if ((draw.x & DrawWind) != 0u) {
        posed = Wind(posed, normal, contour_plane, uintBitsToFloat(contour));
    }
    if ((draw.x & DrawContour) != 0u) {
        // Out by the depth past the plane, less the part of it between the two widths.
        const float depth = -Across(contour_plane, posed);
        precise float out_by = depth - clamp(depth - uintBitsToFloat(contour.x), 0.0,
                                             uintBitsToFloat(contour.y));
        precise vec3 pushed = posed + normal * out_by;
        posed = pushed;
    }
    // The characters' and the shells' vertex programs (G_CH_Main_2_Export_*_vso,
    // G_CH_Contour_Export_*_vso) make the normal a unit one.
    if ((draw.x & (DrawOpaque | DrawContour)) != 0u) {
        normal = Unit(normal);
    }
    const vec3 toward = contour_plane.xyz;
    const vec3 corner = vec3(contour_plane.w, uintBitsToFloat(contour.xy));
#endif
#ifdef GEOMETRY
    model_position = vec4(posed, vertex_normal.w);
    model_normal = normal;
    draw_index = gl_InstanceIndex;
#endif
    vec4 clip = Transform(world_view_proj, posed);
    from_eye = (pc.clip_to_world * clip).xyz;
#ifndef STAND_IN
    uv = texcoord.xy;
    vec3 place = pc.eye.xyz + from_eye;
#ifndef MAIN
    uv1 = texcoord.zw;
    colour = vertex_colour;
    // A character's, as its geometry program (G_CH_Main_2_gso) makes it: slid along its row 12 to
    // the box at row 13.
    if ((draw.x & DrawOpaque) != 0u) {
        place = Slide(place, toward, corner);
    }
    // A ShadowCast leaf's (G_BG_Leaf_ShadowCast_*_vso) the same way, along its record's third row
    // to the box at its fourth (Scene::LeafSlide).
    if ((draw.x & DrawLeaf) != 0u && ((draw.x >> DrawVariantShift) & LeafSlide) != 0u) {
        place = Slide(place, pixel_rows.rows[draw_pixel.z].xyz,
                      pixel_rows.rows[draw_pixel.z + 1u].xyz);
    }
    world_tangent = (pc.clip_to_world * (world_view_proj * vec4(tangent, 0.0))).xyz;
    world_binormal = (pc.clip_to_world * (world_view_proj * vec4(binormal, 0.0))).xyz;
#endif
    shadow_point = ShadowPoint(place, clip.w);
#endif
#ifdef MAIN
    material = uvec4(draw.xy, draw_pixel.zx);
#endif
#ifdef LEAF
    material = uvec4(draw.xy, draw_pixel.xy);
#endif
    // World * ViewProj, then the way back from clip space, turns a direction as World does.
    world_normal = dot(normal, normal) > 0.0
                       ? (pc.clip_to_world * (world_view_proj * vec4(normal, 0.0))).xyz
                       : vec3(0.0);
#if !defined(MAIN) && !defined(STAND_IN)
    if ((draw.x & DrawFixedDepth) != 0u) {
        clip.z = uintBitsToFloat(contour.w) * clip.w;
    }
#endif
    // The game's depth runs from -w to w; Vulkan's from 0 to w.
    clip.z = ViewportDepth(clip);
    gl_Position = clip;
}
