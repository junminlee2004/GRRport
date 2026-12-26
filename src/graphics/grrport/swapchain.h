// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <atomic>
#include <condition_variable>
#include <mutex>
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

    /// Acquires the next image, signalling acquired; false when the swapchain needs creating.
    bool Acquire(vk::Semaphore acquired, u32& index);

    /// Presents image index after its rendered semaphore, by an id if it is not 0; false when the
    /// swapchain needs creating.
    bool Present(u32 index, u64 id = 0);

    /// The thread of the paced presents: presents as Present does, through the device's present
    /// queue. Outdated tells when the swapchain needs creating.
    void PresentPaced(u32 index, u64 id = 0);

    /// The settings' VSync choice changed since Create.
    bool Stale() const;

    /// A paced present did not fit the window: the swapchain needs creating.
    bool Outdated() const {
        return outdated;
    }

    /// If two is true, Create makes room for two images acquired at once, for frame generation; not
    /// in an HDR10 swapchain, which shows no generated frames.
    void SetTwoAcquired(bool two) {
        two_wanted = two;
    }

    /// Two images can be acquired at once.
    bool TakesTwo() const {
        return takes_two;
    }

    /// Frame generation's presents go through the present queue on a thread of their own, while the
    /// next frame acquires its images. Not with FIFO: a fast monitor would show a late second image
    /// one refresh after the first.
    bool Paced() const {
        return paced;
    }

    /// Each present waits for a refresh of its own.
    bool Fifo() const {
        return fifo;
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
    bool PresentOn(vk::Queue queue, u32 index, u64 id);

    const Device& d;
    // Acquires and presents may come from two threads; a paced present signals presented.
    std::mutex mutex;
    std::condition_variable presented;
    std::atomic<bool> outdated = false;
    bool two_wanted = false;
    bool takes_two = false;
    bool paced = false;
    bool fifo = false;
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
