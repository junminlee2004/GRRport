// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "video_core/grrport/grr/scene.h"
#include "video_core/grrport/memory.h"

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

/// Render thread, outside a render pass, after the scene's opaque pass: SSAO, when the frame runs
/// it, Apply into the scene's colour through scene_framebuffer (scene_pass's).
void Record(vk::CommandBuffer cmd, const Scene::Header& header, vk::Framebuffer scene_framebuffer);

} // namespace GrrPort::Grr::Ssao
