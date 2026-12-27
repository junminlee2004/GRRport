// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <functional>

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
/// depth (in the depth read-only layout). half: the occlusion at half the size, filtered up by the
/// depth as it is applied.
bool CreateTargets(vk::Extent2D extent, vk::ImageView depth, bool half);
void DestroyTargets();

/// Whether the targets are those of half the size.
bool Half();

/// Whether the frame runs SSAO.
bool Runs(const Scene::Header& header);

/// What Record draws one after the other.
enum class Stage { Levels, Samples, Blurs };

/// Render thread, outside a render pass, after the scene's opaque pass, when the frame runs SSAO:
/// all of it but Apply, and at the full size its last blur, which RecordApply draws in scene_pass.
/// begins is called before each stage.
void Record(vk::CommandBuffer cmd, const Scene::Header& header,
            const std::function<void(Stage)>& begins);
void RecordApply(vk::CommandBuffer cmd, const Scene::Header& header);

/// The layout of the set and the push constants that ssao_blur.glsl's Light reads, for a pipeline
/// of the renderer's that applies the occlusion in RecordApply's place, and what binds them to its
/// layout, as set 1.
vk::DescriptorSetLayout SetLayout();
vk::PushConstantRange PushRange();
void BindApply(vk::CommandBuffer cmd, const Scene::Header& header, vk::PipelineLayout layout);

} // namespace GrrPort::Grr::Ssao
