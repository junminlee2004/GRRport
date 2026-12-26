// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "graphics/grrport/grr/scene.h"
#include "graphics/grrport/memory.h"

// The game's SSAO (FUN_00652800, McGuire's Scalable Ambient Obscurance) after the opaque scene,
// at the window's size: the camera-space depth and its levels, the occlusion, its blurs, and its
// multiply into the scene's colour.
namespace GrrPort::Grr::Ssao {

/// Render thread: creates the passes and pipelines; scene_pass is the pass that draws over the
/// scene's colour, which Apply draws in.
bool Create(const Device& device, Memory& memory, vk::RenderPass scene_pass);

/// Render thread, with the GPU idle: the targets for extent, reading the scene's depth through
/// depth (in the depth read-only layout).
bool CreateTargets(vk::Extent2D extent, vk::ImageView depth);
void DestroyTargets();

/// Whether the frame runs SSAO.
bool Runs(const Scene::Header& header);

/// Render thread, outside a render pass, after the scene's opaque pass, when the frame runs SSAO:
/// all of it but its last blur, which RecordApply draws with Apply in scene_pass.
void Record(vk::CommandBuffer cmd, const Scene::Header& header);
void RecordApply(vk::CommandBuffer cmd, const Scene::Header& header);

} // namespace GrrPort::Grr::Ssao
