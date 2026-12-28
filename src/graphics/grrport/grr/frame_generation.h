// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <optional>

#include "graphics/grrport/device.h"
#include "graphics/grrport/grr/low_latency.h"
#include "graphics/grrport/grr/upscaler.h"
#include "graphics/grrport/memory.h"

namespace GrrPort {
class Swapchain;
}

// Frame generation, on the render thread: FSR 3.1 makes the frame halfway between each two of the
// game's, which the window shows half a frame before the later one. It interpolates the picture
// without the 2D pass's drawing, and the later frame's 2D drawing goes over both. The renderer
// draws both into pictures of its own, and a thread copies one after the other into the window's
// images: so the renderer's queue never waits for the display.
namespace GrrPort::Grr::FrameGeneration {

/// After Upscaler::Start: with frame generation chosen and the GPU able to run it, gets ready.
void Start(const Device& device, Memory& memory);

/// Whether frames are generated: chosen, and the GPU runs it.
bool Active();

/// With the GPU idle: makes the contexts and images for the scene's size, the picture's and whether
/// that is HDR10, unless they are made for them already. depth and motion are the scene's, as
/// Upscaler::Inputs has them.
void Resize(vk::Extent2D render, vk::Extent2D picture, bool hdr, vk::Image depth,
            vk::ImageView depth_view, vk::Image motion, vk::ImageView motion_view);

/// Whether a frame may take two pictures, a generated one and its own: Resize made what they need.
bool Made();

/// With the GPU idle, after the swapchain is made: makes the pictures that the frames of so many
/// slots are drawn into, as the window's images are, two for each. False without room for them.
bool MakePictures(const Swapchain& swapchain, u32 slots);

/// A picture, whose passes leave it in the transfer source layout.
vk::ImageView PictureView(u32 picture);

/// After a pass into a picture: gives it to the queue that copies it.
void ReleasePicture(vk::CommandBuffer cmd, u32 picture);

/// After a frame without a scene of its own, or one that the generated frames do not follow: the
/// next generated frame has no history.
void Reset();

/// Outside a render pass, once the scene is in the screen's target and before the 2D pass draws
/// over it: keeps a copy. picture is an R8G8B8A8_SRGB image of mutable format, or of
/// R16G16B16A16_SFLOAT with HDR10's values, of the size Resize took, in the shader read layout
/// before and after.
void CopyHudless(vk::CommandBuffer cmd, vk::Image picture);

/// After CopyHudless and the 2D pass, outside a render pass: makes the frame between the last one
/// and this one, whose finished picture is picture. False when GeneratedView holds none, as after
/// a cut: the window shows this frame twice then. frame and completed are as Upscaler::BeginFrame's
/// and view is the one it took.
bool Record(vk::CommandBuffer cmd, u64 frame, u64 completed, vk::Image picture,
            const Upscaler::View& view);

/// The generated picture, in the shader read layout, the bytes of sRGB or HDR10's values; made
/// again by a Resize to another size, and null before the first.
vk::ImageView GeneratedView();

/// Has the thread of the presents show the pictures of a submitted frame, whose fence is done: the
/// generated one, if there is one, as soon as the GPU has made both, and its own half a frame
/// later.
void HandPresents(Swapchain& swapchain, vk::Fence done, std::optional<u32> generated, u32 picture,
                  const LowLatency::Frame& input);

/// Before the fence done is reset and its frame's pictures are drawn into: waits until that thread
/// has copied them. Without a fence, before the device is waited for: waits until it has presented
/// every one.
void WaitPresents(vk::Fence done = {});

/// Logs the thread's longest waits since the last report.
void Report();

} // namespace GrrPort::Grr::FrameGeneration
