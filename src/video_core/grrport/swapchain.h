// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <vector>

#include "video_core/grrport/device.h"
#include "video_core/grrport/settings.h"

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

    /// Acquires the next image, signalling acquired; false when the swapchain needs creating.
    bool Acquire(vk::Semaphore acquired, u32& index);

    /// Presents image index after its rendered semaphore; false when the swapchain needs
    /// creating.
    bool Present(u32 index);

    /// The settings' VSync choice changed since Create.
    bool Stale() const;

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
    vk::Semaphore Rendered(u32 index) const {
        return rendered[index];
    }

private:
    void Destroy();

    const Device& d;
    const bool hdr_wanted;
    bool hdr = false;
    Settings::VSync vsync{};
    vk::SwapchainKHR swapchain;
    vk::Format format = vk::Format::eUndefined;
    vk::Extent2D extent;
    std::vector<vk::Image> images;
    std::vector<vk::ImageView> views;
    std::vector<vk::Semaphore> rendered;
};

} // namespace GrrPort
