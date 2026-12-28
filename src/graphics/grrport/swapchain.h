// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <atomic>
#include <vector>

#include "graphics/grrport/device.h"
#include "graphics/grrport/settings.h"

namespace GrrPort {

/// The window's swapchain: mailbox presentation when the surface has it, else immediate, else
/// FIFO. Each image has its own semaphore for the end of the frame drawn into it.
class Swapchain {
public:
    /// With hdr, Create makes an HDR10 swapchain where the surface offers one.
    Swapchain(const Device& device, bool hdr) : d{device}, hdr_wanted{hdr} {}

    /// Creates the swapchain at the window's size, replacing the current one. The device must
    /// be idle.
    bool Create(u32 width, u32 height);

    /// Acquires the next image, signalling a semaphore or a fence, whichever is given; false when
    /// the swapchain needs creating. No more than one at a time: AMD's Windows driver presents
    /// through DXGI, which hands out one after the other, and may never signal for a second.
    bool Acquire(vk::Semaphore acquired, vk::Fence fence, u32& index);

    /// Presents image index through queue after its rendered semaphore, by an id if it is not 0;
    /// false when the swapchain needs creating.
    bool Present(vk::Queue queue, u32 index, u64 id = 0);

    /// The settings' VSync choice changed since Create.
    bool Stale() const;

    /// The swapchain needs creating, as another thread than the renderer's found.
    bool Outdated() const {
        return outdated;
    }
    void SetOutdated() {
        outdated = true;
    }

    /// If two is true, Create makes a swapchain that shows two images a frame, for frame
    /// generation.
    void SetTwoPresents(bool two) {
        two_presents = two;
    }

    vk::Format Format() const {
        return format;
    }
    /// The images take HDR10: ST 2084 of BT.2020 light.
    bool Hdr() const {
        return hdr;
    }
    vk::Extent2D Extent() const {
        return extent;
    }
    vk::Image Image(u32 index) const {
        return images[index];
    }
    vk::ImageView View(u32 index) const {
        return views[index];
    }
    /// The image as R8G8B8A8_SRGB, the format of the picture's target; null where the swapchain
    /// cannot have it.
    vk::ImageView SrgbView(u32 index) const {
        return srgb_views.empty() ? vk::ImageView{} : srgb_views[index];
    }
    vk::Semaphore Rendered(u32 index) const {
        return rendered[index];
    }

private:
    void Destroy();

    const Device& d;
    std::atomic<bool> outdated = false;
    bool two_presents = false;
    const bool hdr_wanted;
    bool hdr = false;
    Settings::VSync vsync{};
    vk::SwapchainKHR swapchain;
    vk::Format format = vk::Format::eUndefined;
    vk::Extent2D extent;
    std::vector<vk::Image> images;
    std::vector<vk::ImageView> views;
    std::vector<vk::ImageView> srgb_views;
    std::vector<vk::Semaphore> rendered;
};

} // namespace GrrPort
