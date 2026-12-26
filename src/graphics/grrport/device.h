// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/types.h"
#include "graphics/renderer_vulkan/vk_common.h"

struct SDL_Window;

namespace GrrPort {

/// The renderer's Vulkan instance and device. Every call goes through dispatch.
struct Device {
    vk::detail::DispatchLoaderDynamic dispatch;
    vk::Instance instance;
    vk::SurfaceKHR surface;
    vk::PhysicalDevice gpu;
    vk::Device device;
    vk::Queue queue;
    u32 queue_family = 0;
    /// With frame generation, a queue of present_family for the presents of a thread of their own,
    /// or none.
    vk::Queue present_queue;
    u32 present_family = 0;
    vk::DriverId driver_id{};
    /// Nanoseconds per timestamp tick, or 0 when the queue has no timestamps.
    double timestamp_period = 0.0;
    /// The device reports the process's memory use and budget (VK_EXT_memory_budget).
    bool memory_budget = false;
    bool geometry_shaders = false;
    /// Indirect draws read how many they are from a buffer (drawIndirectCount), as costs less here.
    bool draw_indirect_count = false;
    /// Swapchains take the HDR metadata of their content (VK_EXT_hdr_metadata).
    bool hdr_metadata = false;
    /// Swapchain images take views of a second format (VK_KHR_swapchain_mutable_format).
    bool mutable_swapchains = false;
    /// Every pipeline is made through this cache, which a file keeps between runs.
    vk::PipelineCache pipeline_cache;
};

} // namespace GrrPort
