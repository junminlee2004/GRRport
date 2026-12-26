// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string_view>

#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <sys/sysctl.h>
#else
#include <unistd.h>
#endif

#include <fmt/format.h>

#include "common/logging/log.h"
#include "graphics/grrport/memory.h"
#include "graphics/grrport/settings.h"

// After vk_common.h, which sets the Vulkan header options.
#include <vk_mem_alloc.h>
#include <vulkan/vulkan_format_traits.hpp>

namespace GrrPort {

namespace {

// The allocator makes a block in a heap while the heap's budget has room for it, and a block is
// at least this large and at least the allocation. Without the room every buffer and image gets
// device memory of its own, and a driver takes only a few thousand of those.
constexpr u64 LeastBlockRoom = 16_MB;

// Device memory below this is tight for the game: 2 GB cards and smaller.
constexpr u64 SmallBudget = 2_GB;
// The window into device memory the CPU writes, a heap of its own, is at most this large.
constexpr u64 MaxBarHeap = 512_MB;
// Small blocks keep the memory the allocator holds close to what the renderer uses.
constexpr u64 BlockSize = 32_MB;
// Device-local allocations at least this large are logged with the code that made them.
constexpr u64 LoggedBytes = 8_MB;

void LogLarge(const std::source_location& where, u64 bytes, std::string_view what,
              VmaAllocator allocator, VmaAllocation allocation) {
    if (bytes < LoggedBytes) {
        return;
    }
    VmaAllocationInfo info{};
    vmaGetAllocationInfo(allocator, allocation, &info);
    const VkPhysicalDeviceMemoryProperties* properties = nullptr;
    vmaGetMemoryProperties(allocator, &properties);
    LOG_INFO(Render_Vulkan, "GRRport memory: {:.1f} MB for {} at {}:{}, in the heap of {} MB",
             static_cast<double>(bytes) / (1 << 20), what,
             std::filesystem::path{where.file_name()}.filename().string(), where.line(),
             properties->memoryHeaps[properties->memoryTypes[info.memoryType].heapIndex].size >>
                 20);
}

// The machine's RAM: on Windows the installed modules', which include what firmware keeps for an
// integrated GPU; elsewhere what the system manages. 0 when the system does not tell.
u64 InstalledRam() {
#ifdef _WIN32
    ULONGLONG kilobytes = 0;
    if (GetPhysicallyInstalledSystemMemory(&kilobytes)) {
        return u64{kilobytes} << 10;
    }
    MEMORYSTATUSEX status{.dwLength = sizeof(MEMORYSTATUSEX)};
    return GlobalMemoryStatusEx(&status) ? status.ullTotalPhys : 0;
#elif defined(__APPLE__)
    u64 bytes = 0;
    size_t size = sizeof(bytes);
    return sysctlbyname("hw.memsize", &bytes, &size, nullptr, 0) == 0 ? bytes : 0;
#else
    const long pages = sysconf(_SC_PHYS_PAGES);
    const long page_size = sysconf(_SC_PAGE_SIZE);
    return pages > 0 && page_size > 0 ? static_cast<u64>(pages) * static_cast<u64>(page_size) : 0;
#endif
}

// The bytes of an image's texels, a third more with mip levels.
u64 ImageBytes(const VkImageCreateInfo& info) {
    const vk::Format format = static_cast<vk::Format>(info.format);
    const std::array<u8, 3> block = vk::blockExtent(format);
    const u64 columns = (info.extent.width + block[0] - 1) / block[0];
    const u64 rows = (info.extent.height + block[1] - 1) / block[1];
    const u64 bytes = columns * rows * info.arrayLayers * vk::blockSize(format);
    return info.mipLevels > 1 ? bytes * 4 / 3 : bytes;
}

} // namespace

bool Memory::Create() {
    const VmaVulkanFunctions functions{
        .vkGetInstanceProcAddr = d.dispatch.vkGetInstanceProcAddr,
        .vkGetDeviceProcAddr = d.dispatch.vkGetDeviceProcAddr,
    };
    const VmaAllocatorCreateInfo info{
        .flags = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT |
                 (d.memory_budget ? VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT : 0u),
        .physicalDevice = d.gpu,
        .device = d.device,
        .preferredLargeHeapBlockSize = BlockSize,
        .pVulkanFunctions = &functions,
        .instance = d.instance,
        .vulkanApiVersion = VK_API_VERSION_1_2,
    };
    if (vmaCreateAllocator(&info, &allocator) != VK_SUCCESS) {
        LOG_ERROR(Render_Vulkan, "GRRport: no memory allocator");
        return false;
    }
    // The Texture Streaming setting, or GRRPORT_VRAM_MB in the environment, which tests set.
    u64 megabytes = Settings::Get().texture_streaming_mb;
    if (const char* forced = std::getenv("GRRPORT_VRAM_MB"); forced != nullptr) {
        megabytes = std::strtoull(forced, nullptr, 10);
    }
    integrated =
        d.gpu.getProperties(d.dispatch).deviceType == vk::PhysicalDeviceType::eIntegratedGpu;
    const VkPhysicalDeviceMemoryProperties* properties = nullptr;
    vmaGetMemoryProperties(allocator, &properties);
    u32 main_heap = 0;
    for (u32 i = 0; i < properties->memoryHeapCount; i++) {
        if (properties->memoryHeaps[i].size > properties->memoryHeaps[main_heap].size) {
            main_heap = i;
        }
    }
    for (u32 i = 0; integrated && i < properties->memoryTypeCount; i++) {
        if (properties->memoryTypes[i].heapIndex != main_heap) {
            side_types |= 1u << i;
        }
    }
    if (megabytes != 0) {
        forced_budget = megabytes << 20;
        LOG_INFO(Render_Vulkan, "GRRport memory: device-local budget capped at {} MB", megabytes);
    } else if (integrated) {
        const u64 installed = InstalledRam();
        forced_budget = Settings::RamShare(installed);
        LOG_INFO(Render_Vulkan,
                 "GRRport memory: an integrated GPU draws from every heap, at most {} MB of the "
                 "{} MB of RAM",
                 forced_budget >> 20, installed >> 20);
    }
    Refresh(0);
    small_budget = !integrated && device_budget.budget <= SmallBudget;
    LOG_INFO(Render_Vulkan, "GRRport memory: {} of a budget of {} MB in use at the start",
             device_budget.usage >> 20, device_budget.budget >> 20);
    slow_side_heaps = side_types != 0 && AreSideHeapsSlow();
    return true;
}

bool Memory::AreSideHeapsSlow() {
    constexpr u64 CopiedBytes = 32_MB;
    constexpr u32 Copies = 4;
    constexpr u32 Rounds = 4;
    constexpr auto Transfer = vk::PipelineStageFlagBits::eTransfer;
    const auto& dl = d.dispatch;
    const vk::CommandPool pool =
        d.device.createCommandPool({.queueFamilyIndex = d.queue_family}, nullptr, dl).value;
    const vk::Fence done = d.device.createFence({}, nullptr, dl).value;
    // The side heaps', then the largest heap's.
    std::array<Buffer, 2> buffers;
    std::array<vk::CommandBuffer, 2> commands;
    std::array<double, 2> speeds{};
    const vk::CommandBufferAllocateInfo two{.commandPool = pool, .commandBufferCount = 2};
    bool timed = pool && done &&
                 d.device.allocateCommandBuffers(&two, commands.data(), dl) == vk::Result::eSuccess;
    for (u32 i = 0; timed && i < buffers.size(); i++) {
        const VkBufferCreateInfo buffer_info{
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size = 2 * CopiedBytes,
            .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        };
        const VmaAllocationCreateInfo allocation_info{
            .flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT,
            .usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE,
            .memoryTypeBits = i == 0 ? side_types : ~side_types,
        };
        VkBuffer handle = VK_NULL_HANDLE;
        timed = vmaCreateBuffer(allocator, &buffer_info, &allocation_info, &handle,
                                &buffers[i].allocation, nullptr) == VK_SUCCESS;
        buffers[i].buffer = handle;
        if (!timed) {
            break;
        }
        const vk::CommandBuffer cmd = commands[i];
        (void)cmd.begin(vk::CommandBufferBeginInfo{}, dl);
        for (u32 copy = 0; copy < Copies; copy++) {
            cmd.copyBuffer(handle, handle, vk::BufferCopy{0, CopiedBytes, CopiedBytes}, dl);
            const vk::MemoryBarrier written{
                .srcAccessMask = vk::AccessFlagBits::eTransferWrite,
                .dstAccessMask = vk::AccessFlagBits::eTransferWrite,
            };
            cmd.pipelineBarrier(Transfer, Transfer, {}, written, {}, {}, dl);
        }
        timed = cmd.end(dl) == vk::Result::eSuccess;
    }
    // By turns, and each one's best: the GPU's clocks rise meanwhile, and the CPU uses the memory.
    for (u32 round = 0; timed && round < Rounds * buffers.size(); round++) {
        const u32 i = round % buffers.size();
        const auto start = std::chrono::steady_clock::now();
        timed =
            d.queue.submit(vk::SubmitInfo{.commandBufferCount = 1, .pCommandBuffers = &commands[i]},
                           done, dl) == vk::Result::eSuccess &&
            d.device.waitForFences(done, true, UINT64_MAX, dl) == vk::Result::eSuccess &&
            d.device.resetFences(done, dl) == vk::Result::eSuccess;
        const std::chrono::duration<double> took = std::chrono::steady_clock::now() - start;
        speeds[i] = std::max(speeds[i], 2.0 * Copies * CopiedBytes / took.count() / 1e9);
    }
    for (Buffer& buffer : buffers) {
        Destroy(buffer);
    }
    d.device.destroyFence(done, nullptr, dl);
    d.device.destroyCommandPool(pool, nullptr, dl);
    // Heaps of the same memory differ by a few percent from run to run.
    const bool slow = timed && speeds[0] * 1.15 < speeds[1];
    LOG_INFO(Render_Vulkan,
             "GRRport memory: copies move {:.1f} GB/s in the small heaps, {:.1f} in the largest; "
             "render targets go to the {}",
             speeds[0], speeds[1], slow ? "largest" : "small ones");
    return slow;
}

Buffer Memory::CreateBuffer(u64 size, vk::BufferUsageFlags usage, Placement placement,
                            std::source_location where) {
    const VkBufferCreateInfo buffer_info{
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = size,
        .usage =
            static_cast<VkBufferUsageFlags>(usage | vk::BufferUsageFlagBits::eShaderDeviceAddress),
    };
    VmaAllocationCreateInfo allocation_info{.usage = VMA_MEMORY_USAGE_AUTO};
    if (placement == Placement::Staging) {
        allocation_info.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
        allocation_info.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                VMA_ALLOCATION_CREATE_MAPPED_BIT;
        allocation_info.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    } else if (placement == Placement::Upload) {
        allocation_info.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                VMA_ALLOCATION_CREATE_MAPPED_BIT;
        allocation_info.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    } else if (placement == Placement::Readback) {
        allocation_info.flags =
            VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        allocation_info.requiredFlags =
            VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    }
    allocation_info.memoryTypeBits = TypesWithRoom(size);
    Buffer buffer{.size = size};
    VkBuffer handle = VK_NULL_HANDLE;
    VmaAllocationInfo result{};
    VkResult made = vmaCreateBuffer(allocator, &buffer_info, &allocation_info, &handle,
                                    &buffer.allocation, &result);
    if (made != VK_SUCCESS && allocation_info.memoryTypeBits != 0) {
        // No memory type of a heap with room takes this buffer.
        allocation_info.memoryTypeBits = 0;
        made = vmaCreateBuffer(allocator, &buffer_info, &allocation_info, &handle,
                               &buffer.allocation, &result);
    }
    if (made != VK_SUCCESS) {
        LOG_ERROR(Render_Vulkan, "GRRport: no memory for a buffer of {} bytes", size);
        return {};
    }
    buffer.buffer = handle;
    if (placement == Placement::Device) {
        LogLarge(where, result.size, "a buffer", allocator, buffer.allocation);
    }
    buffer.mapped = static_cast<u8*>(result.pMappedData);
    buffer.address = d.device.getBufferAddress({.buffer = buffer.buffer}, d.dispatch);
    return buffer;
}

u32 Memory::TypesWithRoom(u64 bytes) const {
    if (side_types == 0) {
        return 0;
    }
    const VkPhysicalDeviceMemoryProperties* properties = nullptr;
    vmaGetMemoryProperties(allocator, &properties);
    std::array<VmaBudget, VK_MAX_MEMORY_HEAPS> budgets{};
    vmaGetHeapBudgets(allocator, budgets.data());
    u32 full = 0;
    for (u32 i = 0; i < properties->memoryTypeCount; i++) {
        const VmaBudget& heap = budgets[properties->memoryTypes[i].heapIndex];
        if ((side_types >> i & 1) != 0 &&
            heap.usage + std::max(bytes * 2, LeastBlockRoom) > heap.budget) {
            full |= 1u << i;
        }
    }
    return full == 0 ? 0 : ~full;
}

void Memory::Refresh(u64 frame) {
    vmaSetCurrentFrameIndex(allocator, static_cast<u32>(frame));
    const VkPhysicalDeviceMemoryProperties* properties = nullptr;
    vmaGetMemoryProperties(allocator, &properties);
    std::array<VmaBudget, VK_MAX_MEMORY_HEAPS> budgets{};
    vmaGetHeapBudgets(allocator, budgets.data());
    device_budget = {};
    u32 main_heap = 0;
    u64 largest = 0;
    for (u32 i = 0; i < properties->memoryHeapCount; i++) {
        const VkMemoryHeap& heap = properties->memoryHeaps[i];
        if ((heap.flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0 && heap.size > largest) {
            largest = heap.size;
            main_heap = i;
        }
    }
    const VmaBudget& main = budgets[main_heap];
    for (u32 i = 0; i < properties->memoryHeapCount; i++) {
        const VkMemoryHeap& heap = properties->memoryHeaps[i];
        if (!integrated && (heap.flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) == 0) {
            continue;
        }
        const VmaStatistics& held = budgets[i].statistics;
        device_budget.own += held.blockBytes;
        device_budget.spare += held.blockBytes - held.allocationBytes;
        // NVIDIA's driver counts the window's allocations in the main heap's usage as well: when
        // that covers this allocator's blocks in both, the window counts once.
        if (!integrated && i != main_heap && heap.size <= MaxBarHeap &&
            main.usage >= main.statistics.blockBytes + held.blockBytes) {
            continue;
        }
        device_budget.usage += budgets[i].usage;
        device_budget.budget += budgets[i].budget;
    }
    device_budget.budget = std::min(device_budget.budget, forced_budget);
}

void Memory::Destroy(Buffer& buffer) {
    if (buffer.allocation != nullptr) {
        vmaDestroyBuffer(allocator, buffer.buffer, buffer.allocation);
    }
    buffer = {};
}

Image Memory::CreateImage(vk::Format format, vk::Extent2D extent, vk::ImageUsageFlags usage,
                          vk::ImageAspectFlags aspect, u32 layers, u32 levels,
                          vk::ImageCreateFlags flags, std::source_location where) {
    // AMD's driver compresses an image of mutable format only when it knows the formats.
    constexpr std::array Viewed{VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_R8G8B8A8_UNORM};
    const VkImageFormatListCreateInfo viewed{
        .sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO,
        .viewFormatCount = static_cast<u32>(Viewed.size()),
        .pViewFormats = Viewed.data(),
    };
    const VkImageCreateInfo image_info{
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .pNext = flags & vk::ImageCreateFlagBits::eMutableFormat ? &viewed : nullptr,
        .flags = static_cast<VkImageCreateFlags>(flags),
        .imageType = VK_IMAGE_TYPE_2D,
        .format = static_cast<VkFormat>(format),
        .extent = {extent.width, extent.height, 1},
        .mipLevels = levels,
        .arrayLayers = layers,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = static_cast<VkImageUsageFlags>(usage),
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    Image image{.format = format, .extent = extent};
    if (!AllocateImage(image_info, true, image)) {
        LOG_ERROR(Render_Vulkan, "GRRport: no memory for a {}x{} {} image", extent.width,
                  extent.height, vk::to_string(format));
        return {};
    }
    LogLarge(where, image.size,
             fmt::format("a {}x{} {} image", extent.width, extent.height, vk::to_string(format)),
             allocator, image.allocation);
    const vk::ImageViewCreateInfo view_info{
        .image = image.image,
        .viewType = layers > 1 ? vk::ImageViewType::e2DArray : vk::ImageViewType::e2D,
        .format = format,
        .subresourceRange = {aspect, 0, levels, 0, layers},
    };
    image.view = d.device.createImageView(view_info, nullptr, d.dispatch).value;
    return image;
}

Image Memory::CreateTexture(vk::Format format, vk::Extent2D extent, u32 levels,
                            vk::ComponentMapping mapping, bool cube, bool dedicated) {
    const u32 layers = cube ? 6 : 1;
    const VkImageCreateInfo image_info{
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .flags = cube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : VkImageCreateFlags{0},
        .imageType = VK_IMAGE_TYPE_2D,
        .format = static_cast<VkFormat>(format),
        .extent = {extent.width, extent.height, 1},
        .mipLevels = levels,
        .arrayLayers = layers,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                 VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    // Thousands of small textures share the allocator's blocks.
    Image image{.format = format, .extent = extent};
    if (!AllocateImage(image_info, dedicated, image)) {
        return {};
    }
    const vk::ImageViewCreateInfo view_info{
        .image = image.image,
        .viewType = cube ? vk::ImageViewType::eCube : vk::ImageViewType::e2D,
        .format = format,
        .components = mapping,
        .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, levels, 0, layers},
    };
    image.view = d.device.createImageView(view_info, nullptr, d.dispatch).value;
    return image;
}

bool Memory::AllocateImage(const VkImageCreateInfo& image_info, bool dedicated, Image& image) {
    constexpr VkImageUsageFlags Target =
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    VmaAllocationCreateInfo allocation_info{
        .flags = dedicated ? VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT : 0u,
        .usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE,
        .memoryTypeBits = slow_side_heaps && (image_info.usage & Target) != 0
                              ? ~side_types
                              : TypesWithRoom(ImageBytes(image_info)),
    };
    VkImage handle = VK_NULL_HANDLE;
    VmaAllocationInfo result{};
    VkResult made = vmaCreateImage(allocator, &image_info, &allocation_info, &handle,
                                   &image.allocation, &result);
    if (made != VK_SUCCESS && allocation_info.memoryTypeBits != 0) {
        // No memory type of a heap with room takes this image.
        allocation_info.memoryTypeBits = 0;
        made = vmaCreateImage(allocator, &image_info, &allocation_info, &handle, &image.allocation,
                              &result);
    }
    if (made != VK_SUCCESS) {
        return false;
    }
    image.image = handle;
    image.size = result.size;
    return true;
}

void Memory::Destroy(Image& image) {
    if (image.view) {
        d.device.destroyImageView(image.view, nullptr, d.dispatch);
    }
    if (image.allocation != nullptr) {
        vmaDestroyImage(allocator, image.image, image.allocation);
    }
    image = {};
}

} // namespace GrrPort
