// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <initializer_list>
#include <span>
#include <string>

#include "graphics/grrport/device.h"

struct SDL_Window;

namespace GrrPort::Grr {

/// The depth buffer's format, which the GPU must support as a depth attachment.
inline constexpr vk::Format DepthFormat = vk::Format::eD32Sfloat;

/// Creates the renderer's Vulkan 1.2 instance, a surface for window, and a device on the first
/// discrete GPU (else the first GPU) that has the features the renderer needs and a queue family
/// that draws and presents to the surface. The renderer's shaders use no 64-bit integers, so
/// shaderInt64 is not among the features.
bool CreateDevice(SDL_Window* window, Device& device);

/// For a layout's array of samplers that shaders index beside the textures' array: Mesa 26.3's new
/// compiler for Intel's Xe2 garbles such a read, unless this makes the samplers bindless too.
vk::DescriptorBindingFlags SamplerArrayFlags(const Device& device);

/// Makes a shader module of code and notes, under its handle, the 64-bit sum of its bytes (FNV-1a)
/// and its words, for BuildNote.
vk::ShaderModule CreateModule(const Device& device, std::span<const u32> code);

/// While it lives, names the modules the thread builds a pipeline from: a build the driver refuses
/// and a fault inside the driver's compiler then log them (BeingBuilt).
class BuildNote {
public:
    BuildNote(std::initializer_list<vk::ShaderModule> modules);
    ~BuildNote();
    BuildNote(const BuildNote&) = delete;
    BuildNote& operator=(const BuildNote&) = delete;
};

/// The sum and words of each module the thread's BuildNote names; empty outside one.
std::string BeingBuilt();

/// Logs a pipeline the driver did not build, with BeingBuilt.
void LogNoPipeline(vk::Result result);

} // namespace GrrPort::Grr
