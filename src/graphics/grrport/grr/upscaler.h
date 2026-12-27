// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <vector>

#include "graphics/grrport/device.h"
#include "graphics/grrport/memory.h"

// The upscaler that the Graphics settings choose, on the render thread. The scene draws at the
// render size, with a sub-pixel jitter unless the upscaler is FSR 1, and the upscaler makes the
// picture at the output size from the finished scene, its depth and its motion.
namespace GrrPort::Grr::Upscaler {

/// Sub-pixel offset of the frame's scene draws, in render pixels: +x right, +y down.
struct Offset {
    float x = 0.0f;
    float y = 0.0f;
};

/// The frame's camera and the time since the last frame. cut is set when the history no longer
/// shows the scene: the camera cut, or the frames had a gap.
struct View {
    float near_plane = 0.1f;
    float far_plane = 10000.0f;
    /// Vertical, in radians.
    float fov = 0.87f;
    float frame_ms = 16.7f;
    bool cut = true;
};

/// While the instance's extensions are chosen: appends those the chosen upscaler needs.
void ExtendInstance(std::vector<const char*>& extensions, u32 api_version,
                    const vk::detail::DispatchLoaderDynamic& dispatch);

/// Right before the device is made from info: enables the features and extensions the chosen
/// upscaler and frame generation need that gpu supports; none when both are off. features chains
/// features11 and features12. What it chains or lists lives until the process ends.
void ExtendDevice(vk::Instance instance, vk::PhysicalDevice gpu,
                  const vk::detail::DispatchLoaderDynamic& dispatch, vk::DeviceCreateInfo& info,
                  vk::PhysicalDeviceFeatures2& features,
                  vk::PhysicalDeviceVulkan11Features& features11,
                  vk::PhysicalDeviceVulkan12Features& features12);

/// Whether ExtendDevice enabled derivatives in compute shaders.
bool ComputeDerivatives();

/// Right after the device and its dispatch are made: with DLSS chosen, starts NGX on the device.
void OnDeviceCreated(const Device& device);

/// After the device and the memory are made: makes the chosen upscaler ready. When the device does
/// not run it, logs why and stays off, and the game's antialiasing runs.
void Start(const Device& device, Memory& memory);

/// Whether an upscaler draws the scene at the render size.
bool Active();

/// Whether the upscaler is FSR 1, which scales the antialiased picture of an unjittered scene.
bool Spatial();

/// The scene's size for a picture of output; output itself without an upscaler.
vk::Extent2D RenderExtent(vk::Extent2D output);

/// The mip level bias of the scene's material samplers: log2 of the render width over the output
/// width, minus one for a temporal upscaler; 0 without an upscaler.
float LodBias();

/// What the upscaler reads, at the render size. The colour is the finished scene, toned light in an
/// R8G8B8A8_SRGB image (its view decodes it), in the shader read layout. The depth is D32_SFLOAT, 0
/// at the near plane and 1 at the far one, in the depth read layout. The motion is
/// R16G16_SFLOAT in the general layout: from the pixel's place in this frame to its place in the
/// last, without the jitter, in clip space (x right, y up, 2 across the picture). FSR 1 reads the
/// colour alone, and the others are null then.
struct Inputs {
    vk::Image colour;
    vk::ImageView colour_view;
    vk::Image depth;
    vk::ImageView depth_view;
    vk::Image motion;
    vk::ImageView motion_view;
};

/// With the GPU idle: makes the context and the output image for the sizes, unless they are made
/// for them already, and takes the inputs. When it cannot, the upscaler turns off: Active is false
/// from then on, and the caller makes its targets again at the output size.
void Resize(vk::Extent2D render, vk::Extent2D output, const Inputs& inputs);

/// At the start of each frame that draws the scene: picks its jitter. frame counts the renderer's
/// frames, and those up to completed have finished on the GPU.
void BeginFrame(u64 frame, u64 completed, const View& view);

/// The jitter of the frame's scene draws; zero without a temporal upscaler.
Offset Jitter();

/// The live upscale_sharpening setting, from 0 to 1.
float Sharpening();

/// Outside a render pass, after the scene is finished: upscales it, sharpened by sharpening, and
/// leaves OutputView's image in the shader read layout for fragment and compute shaders. With
/// leaves_last the caller draws the last filter itself: the sharpening, of UnsharpenedView's image
/// in that layout, or without one FSR 1's enlarging, of the finished scene.
void Record(vk::CommandBuffer cmd, float sharpening, bool leaves_last);

/// The upscaled picture at the output size: toned light, R16G16B16A16_SFLOAT.
vk::Image OutputImage();
vk::ImageView OutputView();
vk::ImageView UnsharpenedView();

} // namespace GrrPort::Grr::Upscaler
