// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <chrono>
#include <optional>
#include <thread>
#include <vector>

#include "video_core/grrport/memory.h"
#include "video_core/grrport/splash_text.h"

namespace GrrPort {

class Swapchain;

/// The game's boot picture, sce_sys/pic1.png, in the window while the pipelines are built, with a
/// bar that fills as they are made and their share in percent over it. A thread of its own presents
/// it, so that a pipeline the driver takes long over does not hold the window back.
class Splash {
public:
    /// Render thread, with a swapchain and the device idle. Until the splash is destroyed its
    /// thread alone uses the queue and the swapchain. Without a picture there are only the bar and
    /// the text.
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
    /// Makes room for the text, and keeps the part of the picture, RGBA or null, that is under it.
    void PlaceText(const u8* picture_rgba, vk::Extent2D size);
    /// Writes the text for the pipelines made so far into the label's buffer.
    void WriteText();
    void Run(std::stop_token stop);
    bool Draw(bool first);

    const Device& d;
    Memory& memory;
    Swapchain& swapchain;
    const Colours colours;
    Buffer pixels;
    Buffer bar;
    // The text over the part of the picture under it, whose sRGB colours under holds.
    std::optional<SplashText> text;
    Buffer label;
    vk::Rect2D box;
    std::vector<u8> under;
    std::vector<u8> letters;
    std::vector<u8> rim;
    u32 percent = UINT32_MAX;
    Image picture;
    vk::CommandPool pool;
    vk::CommandBuffer cmd;
    vk::Fence done;
    vk::Semaphore acquired;
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    std::jthread thread;
};

} // namespace GrrPort
