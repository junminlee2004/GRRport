// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <chrono>
#include <thread>

#include "video_core/grrport/memory.h"

namespace GrrPort {

class Swapchain;

/// The game's boot picture, sce_sys/pic1.png, in the window while the pipelines are built, with a
/// bar that fills as they are made. A thread of its own presents it, so that a pipeline the
/// driver takes long over does not hold the window back.
class Splash {
public:
    /// Render thread, with a swapchain and the device idle. Until the splash is destroyed its
    /// thread alone uses the queue and the swapchain. Without a picture there is only the bar.
    Splash(const Device& device, Memory& memory, Swapchain& swapchain);
    ~Splash();

    Splash(const Splash&) = delete;
    Splash& operator=(const Splash&) = delete;

    /// Any thread: one more pipeline is made.
    static void Step();

private:
    /// Pixels, a word each, that show sRGB colours as the window does: as they are, or in an HDR10
    /// window with their white at the paper white.
    class Colours {
    public:
        explicit Colours(const Swapchain& swapchain);

        /// The format of the picture, which every GPU blits from with a filter.
        vk::Format PictureFormat() const {
            return hdr ? vk::Format::eA2B10G10R10UnormPack32 : vk::Format::eR8G8B8A8Unorm;
        }
        u32 PictureWord(const u8* rgb) const {
            return Word(rgb, false);
        }
        /// In the order of the window's images.
        u32 WindowWord(const u8* rgb) const {
            return Word(rgb, blue_first);
        }

    private:
        u32 Word(const u8* rgb, bool swap) const;

        bool hdr;
        bool blue_first;
        std::array<float, 256> linear{};
        // By the square root of the light, for the dark colours' sake.
        std::array<u16, 4096> pq{};
    };

    void Load();
    void Run(std::stop_token stop);
    bool Draw(bool first);

    const Device& d;
    Memory& memory;
    Swapchain& swapchain;
    const Colours colours;
    Buffer pixels;
    Buffer bar;
    Image picture;
    vk::CommandPool pool;
    vk::CommandBuffer cmd;
    vk::Fence done;
    vk::Semaphore acquired;
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    std::jthread thread;
};

} // namespace GrrPort
