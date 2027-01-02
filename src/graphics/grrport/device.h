// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <mutex>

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
    /// With frame generation, the queues of the thread that shows the pictures, or none: one copies
    /// them into the window's images, the other presents those.
    vk::Queue copy_queue;
    u32 copy_family = 0;
    vk::Queue present_queue;
    u32 present_family = 0;
    mutable std::mutex queue_mutex;
    vk::DriverId driver_id{};
    /// Nanoseconds per timestamp tick, or 0 when the queue has no timestamps.
    double timestamp_period = 0.0;
    /// The device reports the process's memory use and budget (VK_EXT_memory_budget).
    bool memory_budget = false;
    bool geometry_shaders = false;
    /// Vertex programs do the geometry stages' work (Thread::DrawStaged).
    bool vertex_splits = false;
    bool draw_indirect_count = false;
    /// Swapchains take the HDR metadata of their content (VK_EXT_hdr_metadata).
    bool hdr_metadata = false;
    /// Swapchain images take views of a second format (VK_KHR_swapchain_mutable_format).
    bool mutable_swapchains = false;
    /// Every pipeline is made through this cache, which a file keeps between runs.
    vk::PipelineCache pipeline_cache;

    /// For each use of queue beside that thread, and each present: where the presents' queue cannot
    /// draw, an overlay in the process draws through queue instead, inside the present.
    std::unique_lock<std::mutex> LockQueue() const {
        return present_queue && present_family != queue_family ? std::unique_lock{queue_mutex}
                                                               : std::unique_lock<std::mutex>{};
    }
};

} // namespace GrrPort
