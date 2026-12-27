// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "graphics/grrport/grr/scene.h"
#include "graphics/grrport/memory.h"

// The game's depth of field (FUN_00650080): the circle of confusion from the depth, the scene's
// colour weighted by it down to a quarter across and down, two blurs, and the blend back into the
// scene's colour, after the clouds and before the transparents.
namespace GrrPort::Grr::Dof {

/// Render thread: the passes and pipelines; overlay_pass is the pass over the scene's colour and
/// depth that the blend back draws in.
bool Create(const Device& device, Memory& memory, vk::RenderPass overlay_pass);

/// Render thread, with the GPU idle: the targets for extent, reading the scene's depth (depth
/// read-only layout) and its two colour images (shader-read layout) through depth and colours.
/// farthest holds the farthest depths of the scene's tiles (Cull::Farthest).
bool CreateTargets(vk::Extent2D extent, vk::ImageView depth,
                   const std::array<vk::ImageView, 2>& colours, vk::Buffer farthest);
void DestroyTargets();

/// Render thread, outside a render pass, the scene's colour readable: the passes before the blend,
/// which leave out what is in focus where the farthest depths are this frame's (farthest_written).
/// They read colours[turn].
void Record(vk::CommandBuffer cmd, const Scene::Header& header, bool farthest_written, u32 turn);

/// Render thread, inside overlay_pass's kind: the blend into the scene's colour.
void RecordApply(vk::CommandBuffer cmd, const Scene::Header& header);

} // namespace GrrPort::Grr::Dof
