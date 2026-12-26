// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <chrono>
#include <span>

#include "common/logging/log.h"
#include "graphics/grrport/grr/low_latency.h"
#include "graphics/grrport/settings.h"
#include "graphics/grrport/swapchain.h"
#include "graphics/grrport/vblank.h"

namespace GrrPort {

namespace {

// With srgb_views the format of the picture's target first, whose sRGB view the picture may then be
// drawn into.
vk::SurfaceFormatKHR PickFormat(const std::vector<vk::SurfaceFormatKHR>& formats, bool hdr,
                                bool srgb_views) {
    if (hdr) {
        for (const vk::SurfaceFormatKHR& f : formats) {
            if ((f.format == vk::Format::eA2B10G10R10UnormPack32 ||
                 f.format == vk::Format::eA2R10G10B10UnormPack32) &&
                f.colorSpace == vk::ColorSpaceKHR::eHdr10St2084EXT) {
                return f;
            }
        }
        LOG_WARNING(Render_Vulkan, "GRRport: the window takes no HDR10, so it shows SDR");
    }
    constexpr vk::SurfaceFormatKHR Target{vk::Format::eR8G8B8A8Unorm,
                                          vk::ColorSpaceKHR::eSrgbNonlinear};
    if (srgb_views && std::ranges::find(formats, Target) != formats.end()) {
        return Target;
    }
    for (const vk::SurfaceFormatKHR& f : formats) {
        if ((f.format == vk::Format::eB8G8R8A8Unorm || f.format == vk::Format::eR8G8B8A8Unorm) &&
            f.colorSpace == vk::ColorSpaceKHR::eSrgbNonlinear) {
            return f;
        }
    }
    return formats.front();
}

// Without VSync frames show at once, double buffering waits for the display, and triple buffering
// replaces the frame that waits. FIFO is the one mode every device has.
vk::PresentModeKHR PickMode(const std::vector<vk::PresentModeKHR>& modes, Settings::VSync vsync) {
    static constexpr std::array NoVSync{vk::PresentModeKHR::eImmediate,
                                        vk::PresentModeKHR::eMailbox};
    static constexpr std::array TripleBuffered{vk::PresentModeKHR::eMailbox};
    std::span<const vk::PresentModeKHR> preferred;
    switch (vsync) {
    case Settings::VSync::Off:
        preferred = NoVSync;
        break;
    case Settings::VSync::TripleBuffered:
        preferred = TripleBuffered;
        break;
    case Settings::VSync::DoubleBuffered:
        break;
    }
    for (const vk::PresentModeKHR wanted : preferred) {
        if (std::ranges::find(modes, wanted) != modes.end()) {
            return wanted;
        }
    }
    return vk::PresentModeKHR::eFifo;
}

} // namespace

bool Swapchain::Create(u32 width, u32 height) {
    const auto& dl = d.dispatch;
    const auto [caps_result, caps] = d.gpu.getSurfaceCapabilitiesKHR(d.surface, dl);
    const auto [formats_result, formats] = d.gpu.getSurfaceFormatsKHR(d.surface, dl);
    const auto [modes_result, modes] = d.gpu.getSurfacePresentModesKHR(d.surface, dl);
    if (caps_result != vk::Result::eSuccess || formats_result != vk::Result::eSuccess ||
        modes_result != vk::Result::eSuccess || formats.empty()) {
        LOG_ERROR(Render_Vulkan, "GRRport: no surface properties");
        return false;
    }
    extent = caps.currentExtent;
    if (extent.width == UINT32_MAX) {
        extent.width = std::clamp(width, caps.minImageExtent.width, caps.maxImageExtent.width);
        extent.height = std::clamp(height, caps.minImageExtent.height, caps.maxImageExtent.height);
    }
    if (extent.width == 0 || extent.height == 0) {
        return false;
    }
    const vk::SurfaceFormatKHR surface_format =
        PickFormat(formats, hdr_wanted, d.mutable_swapchains);
    vsync = Settings::LiveVSync();
    vk::PresentModeKHR mode = PickMode(modes, vsync);
    const bool two = two_wanted && surface_format.colorSpace != vk::ColorSpaceKHR::eHdr10St2084EXT;
    // With VSync each of a frame's two images takes a refresh of its own; Mailbox would drop one
    // when both land in the same.
    if (two && vsync != Settings::VSync::Off && mode == vk::PresentModeKHR::eMailbox) {
        mode = vk::PresentModeKHR::eFifo;
    }
    const bool pace = two && d.present_queue && mode != vk::PresentModeKHR::eFifo;
    // An application may hold as many images at once as the swapchain has beyond the least. Paced,
    // a frame's two images may wait for their presents while the next frame acquires its two.
    const u32 spare = pace ? 4 : two ? 2 : 1;
    u32 image_count = caps.minImageCount + spare;
    if (caps.maxImageCount != 0) {
        image_count = std::min(image_count, caps.maxImageCount);
    }
    // The present queue's family, where it is another, shares the images.
    const std::array families{d.queue_family, d.present_family};
    const bool shared = pace && d.present_family != d.queue_family;
    const vk::SwapchainKHR old = swapchain;
    Grr::LowLatency::SwapchainGone();
    const vk::SwapchainLatencyCreateInfoNV latency{.latencyModeEnable = true};
    const bool srgb = d.mutable_swapchains && surface_format.format == vk::Format::eR8G8B8A8Unorm;
    constexpr std::array Viewed{vk::Format::eR8G8B8A8Unorm, vk::Format::eR8G8B8A8Srgb};
    const vk::ImageFormatListCreateInfo viewed{
        .pNext = Grr::LowLatency::ReflexSwapchain() ? &latency : nullptr,
        .viewFormatCount = static_cast<u32>(Viewed.size()),
        .pViewFormats = Viewed.data(),
    };
    const vk::SwapchainCreateInfoKHR info{
        .pNext = srgb ? &viewed : viewed.pNext,
        .flags =
            srgb ? vk::SwapchainCreateFlagBitsKHR::eMutableFormat : vk::SwapchainCreateFlagsKHR{},
        .surface = d.surface,
        .minImageCount = image_count,
        .imageFormat = surface_format.format,
        .imageColorSpace = surface_format.colorSpace,
        .imageExtent = extent,
        .imageArrayLayers = 1,
        .imageUsage = vk::ImageUsageFlagBits::eColorAttachment |
                      vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eTransferSrc,
        .imageSharingMode = shared ? vk::SharingMode::eConcurrent : vk::SharingMode::eExclusive,
        .queueFamilyIndexCount = shared ? static_cast<u32>(families.size()) : 0u,
        .pQueueFamilyIndices = shared ? families.data() : nullptr,
        .preTransform = caps.currentTransform,
        .compositeAlpha = vk::CompositeAlphaFlagBitsKHR::eOpaque,
        .presentMode = mode,
        .clipped = true,
        .oldSwapchain = old,
    };
    const auto [result, created] = d.device.createSwapchainKHR(info, nullptr, dl);
    Destroy();
    if (old) {
        d.device.destroySwapchainKHR(old, nullptr, dl);
    }
    swapchain = nullptr;
    if (result != vk::Result::eSuccess) {
        LOG_ERROR(Render_Vulkan, "GRRport: no swapchain: {}", vk::to_string(result));
        return false;
    }
    swapchain = created;
    Grr::LowLatency::SwapchainMade(swapchain);
    format = surface_format.format;
    hdr = surface_format.colorSpace == vk::ColorSpaceKHR::eHdr10St2084EXT;
    if (hdr && d.hdr_metadata) {
        const Settings::Display display = Settings::Get().display;
        const vk::HdrMetadataEXT metadata{
            .displayPrimaryRed = {0.708f, 0.292f},
            .displayPrimaryGreen = {0.170f, 0.797f},
            .displayPrimaryBlue = {0.131f, 0.046f},
            .whitePoint = {0.3127f, 0.3290f},
            .maxLuminance = static_cast<float>(display.hdr_peak_nits),
            .maxContentLightLevel = static_cast<float>(display.hdr_peak_nits),
            .maxFrameAverageLightLevel = static_cast<float>(display.hdr_paper_white_nits),
        };
        d.device.setHdrMetadataEXT(swapchain, metadata, dl);
    }
    images = d.device.getSwapchainImagesKHR(swapchain, dl).value;
    takes_two = two && images.size() >= caps.minImageCount + 2;
    paced = pace && images.size() >= caps.minImageCount + 4;
    fifo = mode == vk::PresentModeKHR::eFifo;
    outdated = false;
    for (const vk::Image image : images) {
        vk::ImageViewCreateInfo view_info{
            .image = image,
            .viewType = vk::ImageViewType::e2D,
            .format = format,
            .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
        };
        views.push_back(d.device.createImageView(view_info, nullptr, dl).value);
        if (srgb) {
            // An overlay's layer may add usages to the images that an sRGB view cannot have.
            constexpr vk::ImageViewUsageCreateInfo drawn{
                .usage = vk::ImageUsageFlagBits::eColorAttachment,
            };
            view_info.pNext = &drawn;
            view_info.format = vk::Format::eR8G8B8A8Srgb;
            srgb_views.push_back(d.device.createImageView(view_info, nullptr, dl).value);
        }
        rendered.push_back(d.device.createSemaphore({}, nullptr, dl).value);
    }
    LOG_INFO(Render_Vulkan, "GRRport: swapchain {}x{}, {} images, {}{}{}", extent.width,
             extent.height, images.size(), vk::to_string(mode), hdr ? ", HDR10" : "",
             srgb ? ", takes a scaled picture directly" : "");
    Vblank::SetSynced(mode != vk::PresentModeKHR::eImmediate);
    return true;
}

bool Swapchain::Stale() const {
    return vsync != Settings::LiveVSync();
}

void Swapchain::Destroy() {
    const auto& dl = d.dispatch;
    for (const vk::ImageView view : views) {
        d.device.destroyImageView(view, nullptr, dl);
    }
    for (const vk::ImageView view : srgb_views) {
        d.device.destroyImageView(view, nullptr, dl);
    }
    for (const vk::Semaphore semaphore : rendered) {
        d.device.destroySemaphore(semaphore, nullptr, dl);
    }
    views.clear();
    srgb_views.clear();
    rendered.clear();
    images.clear();
}

bool Swapchain::Acquire(vk::Semaphore acquired, u32& index) {
    if (!swapchain) {
        return false;
    }
    std::unique_lock lock{mutex};
    // Paced, the image may come only after the other thread's next present, which the wait lets in.
    vk::ResultValue<u32> next = d.device.acquireNextImageKHR(swapchain, paced ? 0 : UINT64_MAX,
                                                             acquired, nullptr, d.dispatch);
    while (paced && (next.result == vk::Result::eNotReady || next.result == vk::Result::eTimeout)) {
        presented.wait_for(lock, std::chrono::milliseconds{1});
        next = d.device.acquireNextImageKHR(swapchain, 0, acquired, nullptr, d.dispatch);
    }
    if (next.result != vk::Result::eSuccess && next.result != vk::Result::eSuboptimalKHR) {
        return false;
    }
    index = next.value;
    return true;
}

bool Swapchain::Present(u32 index, u64 id) {
    std::scoped_lock lock{mutex};
    return PresentOn(d.queue, index, id);
}

void Swapchain::PresentPaced(u32 index, u64 id) {
    {
        std::scoped_lock lock{mutex};
        if (!PresentOn(d.present_queue, index, id)) {
            outdated = true;
        }
    }
    presented.notify_one();
}

bool Swapchain::PresentOn(vk::Queue queue, u32 index, u64 id) {
    const vk::PresentIdKHR present_id{.swapchainCount = 1, .pPresentIds = &id};
    const vk::PresentInfoKHR info{
        .pNext = id != 0 ? &present_id : nullptr,
        .waitSemaphoreCount = 1,
        .pWaitSemaphores = &rendered[index],
        .swapchainCount = 1,
        .pSwapchains = &swapchain,
        .pImageIndices = &index,
    };
    const vk::Result result = queue.presentKHR(info, d.dispatch);
    return result == vk::Result::eSuccess;
}

} // namespace GrrPort
