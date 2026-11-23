// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "video_core/grrport/device.h"

struct SDL_Window;

namespace GrrPort::Grr {

/// The depth buffer's format, which the GPU must support as a depth attachment.
inline constexpr vk::Format DepthFormat = vk::Format::eD32Sfloat;

/// Creates the renderer's Vulkan 1.2 instance, a surface for window, and a device on the first
/// discrete GPU (else the first GPU) that has the features the renderer needs and a queue family
/// that draws and presents to the surface. The renderer's shaders use no 64-bit integers, so
/// shaderInt64 is not among the features.
bool CreateDevice(SDL_Window* window, Device& device);

} // namespace GrrPort::Grr
