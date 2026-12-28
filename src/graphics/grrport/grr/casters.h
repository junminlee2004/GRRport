// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <optional>

#include "graphics/grrport/grr/scene_ring.h"
#include "graphics/grrport/memory.h"

// Leaves out of the shadow maps what shades nothing the frame shows: before the maps are drawn,
// marks in them where the scene will look them up (receivers.glsl), then tests each caster's box
// against that (casters.comp), and each triangle of the solid ones left (caster_triangles.comp).
namespace GrrPort::Grr::Casters {

/// Render thread: creates the pipelines, and a set for each of slots frames in flight.
bool Create(const Device& device, Memory& memory, u32 slots);

/// Render thread, with the GPU idle: makes room for the commands of a slot of layout.
bool Resize(const Scene::Layout& layout);

/// Whether Record runs for a frame of header.
bool Runs(const Scene::Header& header);

/// How a cascade's layer was drawn: the light's view-projection and the cascade's crop of it.
struct View {
    std::array<float, 16> light_view_proj;
    std::array<float, 4> crop;
};

/// A cascade whose layer the last frame drew, and the cascade_texture and kept_turn by which this
/// one looks into it (Scene::FrameConstants).
struct Kept {
    u32 cascade;
    /// Drawn by this module's commands, so without all its casters.
    bool lacks;
    View view;
    std::array<float, 4> texture;
    std::array<float, 4> turn;
};

/// The x and y with which a clip w is x / (depth - y).
std::array<float, 2> DepthTerms(const Scene::Header& header);

/// The first cascade this module thins out: near the eye the scene looks almost everywhere.
inline constexpr u32 FirstCascade = 1;

/// Render thread, outside a render pass, before Record: a transfer that it must see.
void Clear(vk::CommandBuffer cmd);

/// Render thread, outside a render pass, once Cull::Record wrote the spans of a scene of extent:
/// writes the frame's caster commands from FirstCascade on anew into Commands, laid out as in the
/// slot, and starts on the triangles. used: the part of a layer's side that the frame looks at. Of
/// a kept cascade's casters only what its layer lacks is left.
void Record(vk::CommandBuffer cmd, u32 slot, const SceneRing::Packet& packet, const Buffer& ring,
            vk::Extent2D extent, float used, const std::optional<Kept>& kept);

/// Render thread, outside a render pass, after Record and for each cascade from FirstCascade on in
/// turn: once this returns the cascade can be drawn, and while the GPU does, it works on the next.
void Finish(vk::CommandBuffer cmd, u32 cascade);

vk::Buffer Commands();

/// Where the GPU finds how many of a cascade's solid commands to draw.
vk::Buffer Counts();
vk::DeviceSize CountOffset(u32 cascade);

/// Render thread, in a cascade's render pass: draws the needed triangles of the solid casters that
/// Commands leaves out, with a pipeline of placed.vert and TrianglesLayout. Leaves other sets and
/// constants bound.
void DrawTriangles(vk::CommandBuffer cmd, u32 cascade);
vk::PipelineLayout TrianglesLayout();

} // namespace GrrPort::Grr::Casters
