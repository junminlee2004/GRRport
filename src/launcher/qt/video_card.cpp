// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <optional>
#include <SDL3/SDL_cpuinfo.h>
#include <SDL3/SDL_vulkan.h>

#include "graphics/renderer_vulkan/vk_common.h"
#include "launcher/qt/video_card.h"

namespace GrrPort::Launcher {

namespace {

// The memory heaps on the GPU count as its own, the others as lent RAM.
VideoCard Describe(vk::PhysicalDevice gpu, const vk::detail::DispatchLoaderDynamic& dispatch) {
    const auto properties = gpu.getProperties(dispatch);
    const auto memory = gpu.getMemoryProperties(dispatch);
    VideoCard card{.name = properties.deviceName.data(),
                   .integrated = properties.deviceType == vk::PhysicalDeviceType::eIntegratedGpu};
    // Mesa adds the chip's code name and more, which make the name too long for the list.
    card.name = card.name.substr(0, card.name.find(" ("));
    for (u32 i = 0; i < memory.memoryHeapCount; ++i) {
        const vk::MemoryHeap& heap = memory.memoryHeaps[i];
        // NVIDIA's small heap in the GPU's memory is a part of the large one.
        if (properties.vendorID == 0x10de && heap.size <= 512_MB &&
            heap.flags & vk::MemoryHeapFlagBits::eDeviceLocal) {
            continue;
        }
        (heap.flags & vk::MemoryHeapFlagBits::eDeviceLocal ? card.bytes : card.shared) += heap.size;
    }
    return card;
}

VideoCard Find(PFN_vkGetInstanceProcAddr get_proc) {
    vk::detail::DispatchLoaderDynamic dispatch;
    dispatch.init(get_proc);
    const vk::ApplicationInfo application{
        .pApplicationName = "GRRport",
        .apiVersion = VK_API_VERSION_1_2,
    };
    const vk::InstanceCreateInfo info{.pApplicationInfo = &application};
    const auto [result, instance] = vk::createInstance(info, nullptr, dispatch);
    if (result != vk::Result::eSuccess) {
        return {};
    }
    dispatch.init(instance);
    std::optional<VideoCard> first;
    std::optional<VideoCard> discrete;
    const auto [listed, gpus] = instance.enumeratePhysicalDevices(dispatch);
    if (listed == vk::Result::eSuccess) {
        for (const vk::PhysicalDevice gpu : gpus) {
            if (gpu.getProperties(dispatch).deviceType == vk::PhysicalDeviceType::eCpu) {
                continue;
            }
            const VideoCard card = Describe(gpu, dispatch);
            if (!first) {
                first = card;
            }
            if (!card.integrated) {
                discrete = card;
                break;
            }
        }
    }
    instance.destroy(nullptr, dispatch);
    return discrete.value_or(first.value_or(VideoCard{}));
}

} // namespace

VideoCard FindVideoCard() {
    if (!SDL_Vulkan_LoadLibrary(nullptr)) {
        return {};
    }
    const auto get_proc =
        reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_Vulkan_GetVkGetInstanceProcAddr());
    const VideoCard card = get_proc != nullptr ? Find(get_proc) : VideoCard{};
    SDL_Vulkan_UnloadLibrary();
    return card;
}

u64 InstalledRam() {
    return static_cast<u64>(SDL_GetSystemRAM()) << 20;
}

} // namespace GrrPort::Launcher
