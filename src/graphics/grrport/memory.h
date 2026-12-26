// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <source_location>

#include "graphics/grrport/device.h"

VK_DEFINE_HANDLE(VmaAllocator)
VK_DEFINE_HANDLE(VmaAllocation)

namespace GrrPort {

struct Buffer {
    vk::Buffer buffer;
    VmaAllocation allocation = nullptr;
    /// The CPU's view of a host-visible buffer, else null.
    u8* mapped = nullptr;
    vk::DeviceAddress address = 0;
    u64 size = 0;
};

struct Image {
    vk::Image image;
    vk::ImageView view;
    VmaAllocation allocation = nullptr;
    vk::Format format = vk::Format::eUndefined;
    vk::Extent2D extent;
    /// The bytes of its memory.
    u64 size = 0;
};

enum class Placement {
    // Device-local memory the CPU never touches.
    Device,
    // Host-visible, coherent memory the CPU writes in order and the GPU reads.
    Upload,
    // As Upload, in system memory: copies and load-time shaders read it once.
    Staging,
    // Host-cached memory the GPU writes and the CPU reads.
    Readback,
};

/// The renderer's GPU memory, allocated with its own allocator on its own device.
class Memory {
public:
    explicit Memory(const Device& device) : d{device} {}

    /// The Texture Streaming setting caps the budget at that many MB, as a smaller GPU's;
    /// GRRPORT_VRAM_MB in the environment overrides it. Without either, an integrated GPU's budget
    /// is its share of RAM (Settings::RamShare).
    bool Create();

    /// The memory the GPU draws from: its device-local heaps, or every heap of an integrated GPU,
    /// whose memory is all RAM. The process's use and budget (both renderers share the process),
    /// and the renderer's own use, as of the last Refresh.
    struct Budget {
        u64 usage;
        u64 budget;
        u64 own;
        /// The part of own no buffer or image takes, which the next ones may.
        u64 spare;
    };
    /// Render thread, once per frame: reads the budget again.
    void Refresh(u64 frame);
    Budget DeviceBudget() const {
        return device_budget;
    }
    /// Whether system memory holds what the device's has no room for: not on an integrated GPU,
    /// whose memory is the system's.
    bool HasHostRoom() const {
        return !integrated;
    }
    /// Whether the budget was below SmallBudget at the start: what the CPU writes for the GPU each
    /// frame then stays in system memory.
    bool IsSmall() const {
        return small_budget;
    }
    /// A buffer the GPU reads by device address as well as by binding.
    Buffer CreateBuffer(u64 size, vk::BufferUsageFlags usage, Placement placement,
                        std::source_location where = std::source_location::current());
    void Destroy(Buffer& buffer);

    /// A 2D image with layers layers of levels mip levels, and a view of all of it (an array view
    /// when there are several layers). One of mutable format is R8G8B8A8, SRGB or UNORM.
    Image CreateImage(vk::Format format, vk::Extent2D extent, vk::ImageUsageFlags usage,
                      vk::ImageAspectFlags aspect, u32 layers = 1, u32 levels = 1,
                      vk::ImageCreateFlags flags = {},
                      std::source_location where = std::source_location::current());
    /// A sampled 2D image with levels mip levels, which copies fill and read, and a view of all
    /// of it with mapping. A cube has six layers and a cube view. A dedicated image has memory
    /// of its own, which its destroy returns to the device.
    Image CreateTexture(vk::Format format, vk::Extent2D extent, u32 levels,
                        vk::ComponentMapping mapping, bool cube = false, bool dedicated = false);
    void Destroy(Image& image);

private:
    bool AllocateImage(const VkImageCreateInfo& image_info, bool dedicated, Image& image);
    /// The memory types an allocation of bytes may take: all (0), or on an integrated GPU without
    /// those of the small heaps that are full, so it goes to the largest heap.
    u32 TypesWithRoom(u64 bytes) const;
    /// On an integrated GPU, whether copies run clearly slower in side_types than in the rest.
    bool AreSideHeapsSlow();

    const Device& d;
    VmaAllocator allocator = nullptr;
    /// An integrated GPU's memory types outside its largest heap, one bit each; else none.
    u32 side_types = 0;
    /// Render targets then stay out of them.
    bool slow_side_heaps = false;
    u64 forced_budget = ~u64{0};
    bool integrated = false;
    bool small_budget = false;
    Budget device_budget{};
};

} // namespace GrrPort
