// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "graphics/grrport/grr/scene_ring.h"
#include "graphics/grrport/memory.h"

// Leaves out of the frame's commands the draws that the scene's depth hides (cull.comp).
namespace GrrPort::Grr::Cull {

/// Render thread: creates the pipelines, and a set for each of slots frames in flight.
bool Create(const Device& device, Memory& memory, u32 slots);

/// Render thread, with the GPU idle: the tiles for a scene of extent, whose depth is seen through
/// depth (in the depth read-only layout).
bool CreateTargets(vk::Extent2D extent, vk::ImageView depth);
void DestroyTargets();

/// Render thread: what the tiles of spans.glsl hold, and how many they are.
vk::Buffer Spans();
u32 SpanTiles();

/// Render thread: the farthest depths of the tiles (farthest.glsl), and whether the last Record
/// wrote its frame's. The frame's depth only gets nearer after that.
vk::Buffer Farthest();
bool FarthestWritten();

/// Render thread: whether Record reads the depth for a frame of header.
bool Runs(const Scene::Header& header);

/// Render thread, outside a render pass, once the solid draws' depth is written: lowers the counts
/// of the frame's commands, which lie in ring, and moves their draws together, where Runs says so.
/// If spans is true, writes Spans in any frame. The compute and vertex programs of the frame before
/// must be done.
void Record(vk::CommandBuffer cmd, u32 slot, const SceneRing::Packet& packet, const Buffer& ring,
            bool spans);

} // namespace GrrPort::Grr::Cull
