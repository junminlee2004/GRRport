// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "video_core/grrport/grr/scene.h"
#include "video_core/grrport/memory.h"

// The game's depth of field (FUN_00650080): the circle of confusion from the depth, the scene's
// colour weighted by it down to a quarter across and down, two blurs, and the blend back into the
// scene's colour, after the clouds and before the transparents.
namespace GrrPort::Grr::Dof {

/// Render thread: the passes and pipelines; overlay_pass is the pass over the scene's colour and
/// depth that the blend back draws in.
bool Create(const Device& device, Memory& memory, vk::RenderPass overlay_pass);

/// Render thread, with the GPU idle: the targets for extent, reading the scene's depth (depth
/// read-only layout) and colour (shader-read layout) through depth and colour.
bool CreateTargets(vk::Extent2D extent, vk::ImageView depth, vk::ImageView colour);
void DestroyTargets();

/// Render thread, outside a render pass, the scene's colour readable: the passes before the blend.
void Record(vk::CommandBuffer cmd, const Scene::Header& header);

/// Render thread, inside overlay_pass's kind: the blend into the scene's colour.
void RecordApply(vk::CommandBuffer cmd, const Scene::Header& header);

} // namespace GrrPort::Grr::Dof
