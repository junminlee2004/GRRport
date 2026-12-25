// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "common/logging/log.h"
#include "common/singleton.h"
#include "common/stb.h"
#include "common/thread.h"
#include "core/file_sys/fs.h"
#include "core/language/language.h"
#include "video_core/grrport/settings.h"
#include "video_core/grrport/splash.h"
#include "video_core/grrport/swapchain.h"

namespace GrrPort {

namespace {

constexpr std::chrono::milliseconds Period{33};
// About as many pipelines as the start makes, for the bar's scale alone.
constexpr u32 StartPipelines = 145;
constexpr u32 BytesPerPixel = 4;
// The text's height is this part of the window's, but at least so many pixels.
constexpr u32 LinesPerWindow = 40;
constexpr u32 SmallestText = 14;
// A dark rim this opaque surrounds the letters, so they read on a bright picture too.
constexpr float RimOpacity = 0.7f;

std::atomic<u32> g_steps{0};

void Barrier(const Device& d, vk::CommandBuffer cmd, vk::Image image, vk::ImageLayout from,
             vk::ImageLayout to, vk::AccessFlags source, vk::AccessFlags target) {
    const vk::ImageMemoryBarrier barrier{
        .srcAccessMask = source,
        .dstAccessMask = target,
        .oldLayout = from,
        .newLayout = to,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image,
        .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
    };
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eTransfer,
                        {}, {}, {}, barrier, d.dispatch);
}

// The picture at the largest size that fits the window, centred.
vk::ImageBlit Fit(vk::Extent2D picture, vk::Extent2D window) {
    const float scale = std::min(static_cast<float>(window.width) / picture.width,
                                 static_cast<float>(window.height) / picture.height);
    const s32 width = std::max(static_cast<s32>(picture.width * scale), 1);
    const s32 height = std::max(static_cast<s32>(picture.height * scale), 1);
    const s32 left = (static_cast<s32>(window.width) - width) / 2;
    const s32 top = (static_cast<s32>(window.height) - height) / 2;
    const vk::ImageSubresourceLayers layers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
    return {
        .srcSubresource = layers,
        .srcOffsets = {{vk::Offset3D{0, 0, 0}, vk::Offset3D{static_cast<s32>(picture.width),
                                                            static_cast<s32>(picture.height), 1}}},
        .dstSubresource = layers,
        .dstOffsets = {{vk::Offset3D{left, top, 0}, vk::Offset3D{left + width, top + height, 1}}},
    };
}

// The share of ST 2084's range (hdr.glsl's Pq) that light in units of 10000 nits takes.
float Pq(float light) {
    const float p = std::pow(light, 0.1593017578125f);
    return std::pow((0.8359375f + 18.8515625f * p) / (1.0f + 18.6875f * p), 78.84375f);
}

vk::Extent2D BarSize(vk::Extent2D window) {
    return {std::max(window.width / 3, 1u), std::max(window.height / 270, 1u)};
}

s32 BarTop(vk::Extent2D window) {
    return static_cast<s32>(window.height - window.height / 12 - BarSize(window).height);
}

// The picture's colour at a window pixel, as the linear blit to the window gives it, or black
// beside the picture.
std::array<u8, 3> Under(const u8* rgba, vk::Extent2D picture, const vk::ImageBlit& fit, s32 x,
                        s32 y) {
    const vk::Offset3D& from = fit.dstOffsets[0];
    const vk::Offset3D& to = fit.dstOffsets[1];
    if (rgba == nullptr || x < from.x || y < from.y || x >= to.x || y >= to.y) {
        return {};
    }
    const s32 right = static_cast<s32>(picture.width) - 1;
    const s32 bottom = static_cast<s32>(picture.height) - 1;
    const float u =
        std::clamp((static_cast<float>(x - from.x) + 0.5f) * picture.width / (to.x - from.x) - 0.5f,
                   0.0f, static_cast<float>(right));
    const float v = std::clamp(
        (static_cast<float>(y - from.y) + 0.5f) * picture.height / (to.y - from.y) - 0.5f, 0.0f,
        static_cast<float>(bottom));
    const s32 left = static_cast<s32>(u);
    const s32 top = static_cast<s32>(v);
    const auto texel = [&](s32 column, s32 row, u32 c) -> float {
        return rgba[(static_cast<size_t>(std::min(row, bottom)) * picture.width +
                     std::min(column, right)) *
                        BytesPerPixel +
                    c];
    };
    std::array<u8, 3> colour;
    for (u32 c = 0; c < colour.size(); c++) {
        const float upper = std::lerp(texel(left, top, c), texel(left + 1, top, c), u - left);
        const float lower =
            std::lerp(texel(left, top + 1, c), texel(left + 1, top + 1, c), u - left);
        colour[c] = static_cast<u8>(std::lround(std::lerp(upper, lower, v - top)));
    }
    return colour;
}

std::string Text(u32 percent) {
    const std::array values{std::to_string(percent)};
    return Language::Text("Compiling shaders {0}%", values);
}

} // namespace

Splash::Colours::Colours(const Swapchain& swapchain)
    : hdr{swapchain.Hdr()}, blue_first{swapchain.Format() == vk::Format::eB8G8R8A8Unorm ||
                                       swapchain.Format() == vk::Format::eA2R10G10B10UnormPack32} {
    if (!hdr) {
        return;
    }
    for (size_t i = 0; i < linear.size(); i++) {
        const float c = static_cast<float>(i) / 255.0f;
        linear[i] = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
    }
    const u32 paper_white = std::max(Settings::Get().display.hdr_paper_white_nits, 1u);
    for (size_t i = 0; i < pq.size(); i++) {
        const float root = static_cast<float>(i) / static_cast<float>(pq.size() - 1);
        const float light = root * root * static_cast<float>(paper_white) / 10000.0f;
        pq[i] = static_cast<u16>(std::lround(Pq(light) * 1023.0f));
    }
}

u32 Splash::Colours::Word(const u8* rgb, bool swap) const {
    std::array<u32, 3> c{rgb[0], rgb[1], rgb[2]};
    if (hdr) {
        // As hdr.glsl's Hdr10.
        const float r = linear[c[0]];
        const float g = linear[c[1]];
        const float b = linear[c[2]];
        const auto encode = [this](float light) -> u32 {
            const float last = static_cast<float>(pq.size() - 1);
            return pq[static_cast<size_t>(std::min(std::sqrt(light) * last + 0.5f, last))];
        };
        c = {encode(0.6274040f * r + 0.3292820f * g + 0.0433136f * b),
             encode(0.0690970f * r + 0.9195400f * g + 0.0113612f * b),
             encode(0.0163916f * r + 0.0880132f * g + 0.8955950f * b)};
    }
    if (swap) {
        std::swap(c[0], c[2]);
    }
    return hdr ? c[0] | c[1] << 10 | c[2] << 20 | 3u << 30
               : c[0] | c[1] << 8 | c[2] << 16 | 0xffu << 24;
}

void Splash::Step() {
    g_steps++;
}

Splash::Splash(const Device& device, Memory& memory_, Swapchain& swapchain_)
    : d{device}, memory{memory_}, swapchain{swapchain_}, colours{swapchain_} {
    const auto& dl = d.dispatch;
    g_steps = 0;
    // The colours are made for the 8-bit sRGB formats and HDR10 alone, and not every GPU blits to
    // both orders of HDR10.
    const vk::Format format = swapchain.Format();
    if ((!swapchain.Hdr() && format != vk::Format::eB8G8R8A8Unorm &&
         format != vk::Format::eR8G8B8A8Unorm) ||
        !(d.gpu.getFormatProperties(format, dl).optimalTilingFeatures &
          vk::FormatFeatureFlagBits::eBlitDst)) {
        return;
    }
    Load();
    const vk::Extent2D size = BarSize(swapchain.Extent());
    const u64 bytes = u64{size.width} * size.height * BytesPerPixel;
    // The bar's made part, white, then the rest of it, grey.
    bar = memory.CreateBuffer(bytes * 2, vk::BufferUsageFlagBits::eTransferSrc, Placement::Staging);
    pool = d.device.createCommandPool({.queueFamilyIndex = d.queue_family}, nullptr, dl).value;
    if (bar.mapped == nullptr || !pool) {
        return;
    }
    constexpr std::array<u8, 3> White{0xff, 0xff, 0xff};
    constexpr std::array<u8, 3> Grey{0x50, 0x50, 0x50};
    u32* const words = reinterpret_cast<u32*>(bar.mapped);
    const u64 count = bytes / BytesPerPixel;
    std::fill_n(words, count, colours.WindowWord(White.data()));
    std::fill_n(words + count, count, colours.WindowWord(Grey.data()));
    const vk::CommandBufferAllocateInfo info{
        .commandPool = pool,
        .level = vk::CommandBufferLevel::ePrimary,
        .commandBufferCount = 1,
    };
    const auto [result, commands] = d.device.allocateCommandBuffers(info, dl);
    done = d.device.createFence({}, nullptr, dl).value;
    acquired = d.device.createSemaphore({}, nullptr, dl).value;
    if (result != vk::Result::eSuccess || !done || !acquired) {
        return;
    }
    cmd = commands[0];
    thread = std::jthread{[this](std::stop_token stop) { Run(stop); }};
}

Splash::~Splash() {
    if (thread.joinable()) {
        thread.request_stop();
        thread.join();
    }
    const auto& dl = d.dispatch;
    d.device.destroySemaphore(acquired, nullptr, dl);
    d.device.destroyFence(done, nullptr, dl);
    d.device.destroyCommandPool(pool, nullptr, dl);
    memory.Destroy(bar);
    memory.Destroy(label);
    memory.Destroy(pixels);
    memory.Destroy(picture);
    LOG_INFO(Render_Vulkan, "GRRport: {} pipelines made in {} ms", g_steps.load(),
             std::chrono::duration_cast<std::chrono::milliseconds>(
                 std::chrono::steady_clock::now() - start)
                 .count());
}

void Splash::Load() {
    const std::optional<std::vector<u8>> png =
        Common::Singleton<Core::FileSys::MntPoints>::Instance()->ReadFile("/app0/sce_sys/pic1.png");
    int width = 0;
    int height = 0;
    stbi_uc* const decoded = png ? stbi_load_from_memory(png->data(), static_cast<int>(png->size()),
                                                         &width, &height, nullptr, BytesPerPixel)
                                 : nullptr;
    if (decoded == nullptr) {
        LOG_WARNING(Render_Vulkan, "GRRport: the game's boot picture cannot be read");
        PlaceText(nullptr, {});
        return;
    }
    const vk::Extent2D extent{static_cast<u32>(width), static_cast<u32>(height)};
    const u64 bytes = u64{extent.width} * extent.height * BytesPerPixel;
    pixels = memory.CreateBuffer(bytes, vk::BufferUsageFlagBits::eTransferSrc, Placement::Staging);
    if (pixels.mapped != nullptr) {
        u32* const words = reinterpret_cast<u32*>(pixels.mapped);
        for (u64 i = 0; i < bytes / BytesPerPixel; i++) {
            words[i] = colours.PictureWord(decoded + i * BytesPerPixel);
        }
        // Sampled only because CreateImage makes a view, which a transfer-only image may not have.
        picture = memory.CreateImage(colours.PictureFormat(), extent,
                                     vk::ImageUsageFlagBits::eTransferDst |
                                         vk::ImageUsageFlagBits::eTransferSrc |
                                         vk::ImageUsageFlagBits::eSampled,
                                     vk::ImageAspectFlagBits::eColor);
    }
    PlaceText(picture.image ? decoded : nullptr, extent);
    stbi_image_free(decoded);
}

void Splash::PlaceText(const u8* picture_rgba, vk::Extent2D size) {
    const vk::Extent2D window = swapchain.Extent();
    const u32 height = std::max(window.height / LinesPerWindow, SmallestText);
    text.emplace(height);
    // The digits are all as wide.
    const vk::Extent2D extent{text->Width(Text(99)), text->Height()};
    const s32 top = BarTop(window) - static_cast<s32>(extent.height + height / 4);
    if (extent.width == 0 || extent.width > window.width || top < 0) {
        return;
    }
    label = memory.CreateBuffer(u64{extent.width} * extent.height * BytesPerPixel,
                                vk::BufferUsageFlagBits::eTransferSrc, Placement::Staging);
    if (label.mapped == nullptr) {
        return;
    }
    box = vk::Rect2D{{static_cast<s32>((window.width - extent.width) / 2), top}, extent};
    const vk::ImageBlit fit = picture_rgba != nullptr ? Fit(size, window) : vk::ImageBlit{};
    under.reserve(size_t{extent.width} * extent.height * 3);
    for (u32 y = 0; y < extent.height; y++) {
        for (u32 x = 0; x < extent.width; x++) {
            const std::array<u8, 3> colour =
                Under(picture_rgba, size, fit, box.offset.x + static_cast<s32>(x),
                      box.offset.y + static_cast<s32>(y));
            under.insert(under.end(), colour.begin(), colour.end());
        }
    }
}

void Splash::WriteText() {
    // The last percent waits for the builds that are still out.
    const u32 made = std::min(g_steps.load() * 100 / StartPipelines, 99u);
    if (made == percent) {
        return;
    }
    percent = made;
    text->Draw(Text(percent), box.extent.width, letters, rim);
    u32* const words = reinterpret_cast<u32*>(label.mapped);
    for (size_t i = 0; i < letters.size(); i++) {
        const float dark = 1.0f - RimOpacity * static_cast<float>(rim[i]) / 255.0f;
        const float letter = static_cast<float>(letters[i]) / 255.0f;
        std::array<u8, 3> colour;
        for (u32 c = 0; c < colour.size(); c++) {
            colour[c] = static_cast<u8>(std::lround(
                std::lerp(static_cast<float>(under[i * 3 + c]) * dark, 255.0f, letter)));
        }
        words[i] = colours.WindowWord(colour.data());
    }
}

void Splash::Run(std::stop_token stop) {
    Common::SetCurrentThreadName("GRRport Splash");
    // A window that changed its size ends the splash; the first frame makes a new swapchain.
    for (bool first = true; !stop.stop_requested() && Draw(first); first = false) {
        std::this_thread::sleep_for(Period);
    }
}

bool Splash::Draw(bool first) {
    const auto& dl = d.dispatch;
    u32 index = 0;
    if (!swapchain.Acquire(acquired, index)) {
        return false;
    }
    (void)d.device.resetFences(done, dl);
    (void)d.device.resetCommandPool(pool, {}, dl);
    (void)cmd.begin({.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit}, dl);
    constexpr auto Write = vk::AccessFlagBits::eTransferWrite;
    constexpr auto Target = vk::ImageLayout::eTransferDstOptimal;
    constexpr auto Source = vk::ImageLayout::eTransferSrcOptimal;
    if (first && picture.image) {
        Barrier(d, cmd, picture.image, vk::ImageLayout::eUndefined, Target, {}, Write);
        const vk::BufferImageCopy copy{
            .imageSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
            .imageExtent = {picture.extent.width, picture.extent.height, 1},
        };
        cmd.copyBufferToImage(pixels.buffer, picture.image, Target, copy, dl);
        Barrier(d, cmd, picture.image, Target, Source, Write, vk::AccessFlagBits::eTransferRead);
    }
    const vk::Image image = swapchain.Image(index);
    const vk::Extent2D window = swapchain.Extent();
    Barrier(d, cmd, image, vk::ImageLayout::eUndefined, Target, {}, Write);
    cmd.clearColorImage(image, Target, vk::ClearColorValue{std::array{0.0f, 0.0f, 0.0f, 1.0f}},
                        vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1}, dl);
    Barrier(d, cmd, image, Target, Target, Write, Write);
    if (picture.image) {
        cmd.blitImage(picture.image, Source, image, Target, Fit(picture.extent, window),
                      vk::Filter::eLinear, dl);
        Barrier(d, cmd, image, Target, Target, Write, Write);
    }
    const vk::Extent2D size = BarSize(window);
    const u32 made = size.width * std::min(g_steps.load(), StartPipelines) / StartPipelines;
    const s32 left = static_cast<s32>((window.width - size.width) / 2);
    const s32 top = BarTop(window);
    const auto part = [&](u64 offset, u32 from, u32 to) {
        if (from == to) {
            return;
        }
        const vk::BufferImageCopy copy{
            .bufferOffset = offset,
            .imageSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
            .imageOffset = {left + static_cast<s32>(from), top, 0},
            .imageExtent = {to - from, size.height, 1},
        };
        cmd.copyBufferToImage(bar.buffer, image, Target, copy, dl);
    };
    part(0, 0, made);
    part(u64{size.width} * size.height * BytesPerPixel, made, size.width);
    if (label.mapped != nullptr) {
        WriteText();
        const vk::BufferImageCopy copy{
            .imageSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
            .imageOffset = {box.offset.x, box.offset.y, 0},
            .imageExtent = {box.extent.width, box.extent.height, 1},
        };
        cmd.copyBufferToImage(label.buffer, image, Target, copy, dl);
    }
    Barrier(d, cmd, image, Target, vk::ImageLayout::ePresentSrcKHR, Write, {});
    (void)cmd.end(dl);

    const vk::PipelineStageFlags stage = vk::PipelineStageFlagBits::eTransfer;
    const vk::Semaphore rendered = swapchain.Rendered(index);
    const vk::SubmitInfo submit{
        .waitSemaphoreCount = 1,
        .pWaitSemaphores = &acquired,
        .pWaitDstStageMask = &stage,
        .commandBufferCount = 1,
        .pCommandBuffers = &cmd,
        .signalSemaphoreCount = 1,
        .pSignalSemaphores = &rendered,
    };
    if (d.queue.submit(submit, done, dl) != vk::Result::eSuccess) {
        return false;
    }
    const bool presented = swapchain.Present(index);
    return d.device.waitForFences(done, true, UINT64_MAX, dl) == vk::Result::eSuccess && presented;
}

} // namespace GrrPort
