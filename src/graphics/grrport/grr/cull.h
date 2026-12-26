// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "graphics/grrport/grr/scene.h"
#include "graphics/grrport/memory.h"

// Leaves out of the frame's commands the draws that the scene's depth hides (cull.comp).
namespace GrrPort::Grr::Cull {

/// Render thread: creates the pipelines, and a set for each of slots frames in flight.
bool Create(const Device& device, Memory& memory, u32 slots);

/// Render thread, with the GPU idle: the tiles for a scene of extent, whose depth is seen through
/// depth (in the depth read-only layout).
bool CreateTargets(vk::Extent2D extent, vk::ImageView depth);
void DestroyTargets();

/// Render thread: the farthest depths of the tiles (farthest.glsl), and whether the last Record
/// wrote its frame's. The frame's depth only gets nearer after that.
vk::Buffer Farthest();
bool FarthestWritten();

/// Render thread, outside a render pass, once the solid draws' depth is written: lowers the counts
/// of the frame's commands, which lie in ring from offset on, and moves their draws together. The
/// solid commands, whose depth it reads, then make room for those of the multi-draws' runs that
/// still draw.
void Record(vk::CommandBuffer cmd, u32 slot, const Scene::Header& header, vk::Buffer ring,
            u64 offset);

/// Render thread: whether the last Record moved those of the multi-draw's run. They lie at its
/// place among the solid commands, and their number at the start of the run itself.
bool Compacted(Scene::CommandRange run);

} // namespace GrrPort::Grr::Cull
