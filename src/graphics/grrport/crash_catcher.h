// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <string_view>
#include <vector>

#include "graphics/grrport/memory.h"

// The GPU Crash Catcher setting: the log tells which part of a frame the GPU was drawing when it
// stopped, and what the driver knows of the fault. Without the setting nothing here does anything.
namespace GrrPort::CrashCatcher {

/// The parts of a frame, in the order they are drawn.
enum class Part : u32 {
    Uploads,
    Depth,
    Culling,
    Shadows,
    Sky,
    Scene,
    Occlusion,
    Overlay,
    Bloom,
    Composite,
    Late,
    Screen,
    Windows,
    Present,
    End,
    Count,
};

std::string_view Name(Part part);

/// Before the device is made: adds the extensions the GPU has for this, and their features.
void Extend(const Device& d, const std::vector<vk::ExtensionProperties>& available,
            std::vector<const char*>& extensions, vk::PhysicalDeviceFeatures2& features);

/// Render thread, with the device: makes the buffer the GPU notes its progress in.
void Create(const Device& d, Memory& memory);

/// Outside a render pass: has the GPU note that it is at this part of the frame.
void Mark(const Device& d, vk::CommandBuffer cmd, Part part);

/// Once the device is lost: logs the GPU's last notes and the driver's.
void Report(const Device& d);

} // namespace GrrPort::CrashCatcher
