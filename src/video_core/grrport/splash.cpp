// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <optional>
#include <vector>

#include "common/logging/log.h"
#include "common/singleton.h"
#include "common/stb.h"
#include "common/thread.h"
#include "core/file_sys/fs.h"
#include "video_core/grrport/splash.h"
#include "video_core/grrport/swapchain.h"

namespace GrrPort {

namespace {

constexpr std::chrono::milliseconds Period{33};
// About as many pipelines as the start makes, for the bar's scale alone.
constexpr u32 StartPipelines = 145;
constexpr u32 BytesPerPixel = 4;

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

vk::Extent2D BarSize(vk::Extent2D window) {
    return {std::max(window.width / 3, 1u), std::max(window.height / 270, 1u)};
}

} // namespace

void Splash::Step() {
    g_steps++;
}

Splash::Splash(const Device& device, Memory& memory_, Swapchain& swapchain_)
    : d{device}, memory{memory_}, swapchain{swapchain_} {
    const auto& dl = d.dispatch;
    g_steps = 0;
    Load();
    const vk::Extent2D size = BarSize(swapchain.Extent());
    const u64 bytes = u64{size.width} * size.height * BytesPerPixel;
    // The bar's made part, white, then the rest of it, grey.
    bar = memory.CreateBuffer(bytes * 2, vk::BufferUsageFlagBits::eTransferSrc, Placement::Staging);
    pool = d.device.createCommandPool({.queueFamilyIndex = d.queue_family}, nullptr, dl).value;
    if (bar.mapped == nullptr || !pool) {
        return;
    }
    std::memset(bar.mapped, 0xff, bytes);
    std::memset(bar.mapped + bytes, 0x50, bytes);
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
        return;
    }
    const vk::Extent2D extent{static_cast<u32>(width), static_cast<u32>(height)};
    const u64 bytes = u64{extent.width} * extent.height * BytesPerPixel;
    pixels = memory.CreateBuffer(bytes, vk::BufferUsageFlagBits::eTransferSrc, Placement::Staging);
    if (pixels.mapped != nullptr) {
        std::memcpy(pixels.mapped, decoded, bytes);
        // Sampled only because CreateImage makes a view, which a transfer-only image may not have.
        picture = memory.CreateImage(vk::Format::eR8G8B8A8Unorm, extent,
                                     vk::ImageUsageFlagBits::eTransferDst |
                                         vk::ImageUsageFlagBits::eTransferSrc |
                                         vk::ImageUsageFlagBits::eSampled,
                                     vk::ImageAspectFlagBits::eColor);
    }
    stbi_image_free(decoded);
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
    // The bar's bytes are white and grey in the 8-bit formats alone.
    if (swapchain.Format() == vk::Format::eB8G8R8A8Unorm ||
        swapchain.Format() == vk::Format::eR8G8B8A8Unorm) {
        const vk::Extent2D size = BarSize(window);
        const u32 made = size.width * std::min(g_steps.load(), StartPipelines) / StartPipelines;
        const s32 left = static_cast<s32>((window.width - size.width) / 2);
        const s32 top = static_cast<s32>(window.height - window.height / 12 - size.height);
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
