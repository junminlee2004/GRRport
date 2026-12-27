// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "graphics/grrport/grr/scene_ring.h"
#include "graphics/grrport/grr/upscaler.h"
#include "graphics/grrport/memory.h"

// How far each pixel of the scene moved since the last frame drawn, for the temporal upscalers and
// the frame generation: the camera's motion from the scene's depth, then over it the draws that
// moved themselves (Scene::Mover), placed as this frame and as the last one drawn them.
namespace GrrPort::Grr::Motion {

/// Any thread: whether the settings the renderer started with need it.
bool Wanted();

/// Render thread: creates the pass and pipelines, and the buffers of slots frame slots.
bool Create(const Device& device, Memory& memory, u32 slots);

/// Render thread, with the GPU idle: the target for extent, reading the scene's depth through depth
/// (in the depth read-only layout).
bool CreateTargets(vk::Extent2D extent, vk::ImageView depth);
void DestroyTargets();

/// Render thread, with the GPU idle: the scene ring's buffer, whose slots hold bone_rows bone rows.
bool Rebind(vk::Buffer ring, u32 bone_rows);

/// Render thread, before the frame's draws: its camera and time since the last frame drawn, and
/// whether it shows another shot than that one.
Upscaler::View Begin(const Scene::Header& header);

/// Render thread, for a frame whose motion is not drawn: the next one drawn shows another shot.
void Forget();

/// Render thread, outside a render pass, after Begin and the scene's last draw: the motion of
/// packet's scene, whose draws took jitter, for fragment and compute shaders in the general layout.
void Record(vk::CommandBuffer cmd, u32 slot, const SceneRing::Packet& packet, vk::Buffer ring,
            Upscaler::Offset jitter);

/// The motion as Upscaler::Inputs and FrameGeneration::Resize take it.
vk::Image Target();
vk::ImageView TargetView();

} // namespace GrrPort::Grr::Motion
