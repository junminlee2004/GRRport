// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "graphics/grrport/grr/upscaler.h"
#include "graphics/grrport/memory.h"
#include "graphics/grrport/settings.h"

// The renderer's own compute passes of the upscalers: the copies of the scene that DLSS and XeSS
// read, Snapdragon Game Super Resolution 2, FSR 1's EASU, and the sharpening of every upscaler's
// picture. Only the copies need a feature of the device: shaderStorageImageExtendedFormats.
namespace GrrPort::Grr::UpscalePasses {

/// Render thread: the pipelines of the sharpening and of upscaler. False when one is not made.
bool Create(const Device& device, Memory& memory, Settings::Upscaler upscaler);

/// Render thread, with the GPU idle: the upscaler's images for the sizes. The passes read inputs
/// and write picture, or with sharpening upscaled, which the sharpening reads. False without room.
bool Resize(vk::Extent2D render, vk::Extent2D output, const Upscaler::Inputs& inputs,
            vk::ImageView picture, vk::ImageView upscaled);

/// Render thread, with the GPU idle.
void Free();

/// The scene's copies: R16G16B16A16_SFLOAT linear light, R16G16_SFLOAT and R32_SFLOAT.
struct Copies {
    Image colour;
    Image motion;
    Image depth;
};
const Copies& SceneCopies();

// Each records its passes outside a render pass. The scene's images are readable by compute
// shaders, the depth in the shader read layout; the target is in the general layout, writable by
// compute shaders. A caller waits for the writes of compute shaders after them.

/// Leaves the copies in the shader read layout for compute shaders.
void RecordCopies(vk::CommandBuffer cmd);

/// reset drops the history. fov is vertical, in radians.
void RecordSgsr2(vk::CommandBuffer cmd, Upscaler::Offset jitter, float fov, bool reset,
                 bool sharpened);

void RecordEasu(vk::CommandBuffer cmd, bool sharpened);

/// Upscaled into the picture. strength: above 0 to 1.
void RecordSharpen(vk::CommandBuffer cmd, float strength);

} // namespace GrrPort::Grr::UpscalePasses
