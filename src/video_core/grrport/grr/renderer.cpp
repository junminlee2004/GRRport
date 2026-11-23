// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <memory>
#include <thread>

#include "common/logging/log.h"
#include "common/thread.h"
#include "video_core/grrport/grr/device.h"
#include "video_core/grrport/grr/renderer.h"
#include "video_core/grrport/overlays.h"
#include "video_core/grrport/swapchain.h"
#include "video_core/grrport/window.h"

namespace GrrPort::Grr::Renderer {

namespace {

// Frames between two reports, about 10 s at the game's 60 frames per second.
constexpr u32 ReportFrames = 600;
// Frames recorded while the GPU still draws earlier ones.
constexpr u32 SlotCount = 2;
// A start and an end timestamp per frame.
constexpr u32 Timestamps = 2;

// The count of 3D frames the game has begun.
std::atomic<u64> g_game_frames{0};

using Ms = std::chrono::duration<double, std::milli>;

struct Slot {
    vk::CommandBuffer cmd;
    vk::Fence done;
    vk::Semaphore acquired;
    // The slot's timestamps hold a submitted frame's times.
    bool timed = false;
};

class Thread {
public:
    void Run();

private:
    bool Init();
    bool Recreate();
    void Frame(u64 game_frame);
    void Record(vk::CommandBuffer cmd, u32 slot_index, u32 image, u64 game_frame);
    void ReadTimes(u32 slot_index);
    void Report();

    Device d;
    std::unique_ptr<Swapchain> swapchain;
    vk::CommandPool pool;
    vk::QueryPool timestamps;
    std::array<Slot, SlotCount> slots{};
    u32 next_slot = 0;

    // Since the last report.
    u32 frames = 0;
    u64 skipped = 0;
    Ms cpu{};
    double gpu_ms = 0.0;
    u32 timed = 0;
};

bool Thread::Init() {
    SDL_Window* const window = Window::Create();
    if (window == nullptr || !Grr::CreateDevice(window, d)) {
        return false;
    }
    const auto& dl = d.dispatch;
    swapchain = std::make_unique<Swapchain>(d);
    const Window::Size size = Window::PixelSize();
    if (!swapchain->Create(size.width, size.height)) {
        LOG_ERROR(Render_Vulkan, "GRRport: no swapchain for the renderer's window");
        return false;
    }
    pool = d.device
               .createCommandPool({.flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer,
                                   .queueFamilyIndex = d.queue_family},
                                  nullptr, dl)
               .value;
    const vk::CommandBufferAllocateInfo info{
        .commandPool = pool,
        .level = vk::CommandBufferLevel::ePrimary,
        .commandBufferCount = SlotCount,
    };
    const std::vector<vk::CommandBuffer> commands = d.device.allocateCommandBuffers(info, dl).value;
    for (u32 i = 0; i < SlotCount; i++) {
        slots[i].cmd = commands[i];
        slots[i].done =
            d.device.createFence({.flags = vk::FenceCreateFlagBits::eSignaled}, nullptr, dl).value;
        slots[i].acquired = d.device.createSemaphore({}, nullptr, dl).value;
    }
    if (d.timestamp_period != 0.0) {
        const vk::QueryPoolCreateInfo query_info{
            .queryType = vk::QueryType::eTimestamp,
            .queryCount = Timestamps * SlotCount,
        };
        timestamps = d.device.createQueryPool(query_info, nullptr, dl).value;
    }
    const vk::Extent2D extent = swapchain->Extent();
    LOG_INFO(Render_Vulkan, "GRRport: renderer window {}x{}, {}", extent.width, extent.height,
             vk::to_string(swapchain->Format()));
    return true;
}

bool Thread::Recreate() {
    const Window::Size size = Window::PixelSize();
    if (size.width == 0 || size.height == 0) {
        return false;
    }
    if (d.device.waitIdle(d.dispatch) != vk::Result::eSuccess) {
        return false;
    }
    return swapchain->Create(size.width, size.height);
}

void Thread::Record(vk::CommandBuffer cmd, u32 slot_index, u32 image, u64 game_frame) {
    const auto& dl = d.dispatch;
    (void)cmd.begin({.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit}, dl);
    if (timestamps) {
        cmd.resetQueryPool(timestamps, Timestamps * slot_index, Timestamps, dl);
        cmd.writeTimestamp(vk::PipelineStageFlagBits::eTopOfPipe, timestamps,
                           Timestamps * slot_index, dl);
    }
    const vk::ImageSubresourceRange range{
        .aspectMask = vk::ImageAspectFlagBits::eColor,
        .levelCount = 1,
        .layerCount = 1,
    };
    vk::ImageMemoryBarrier barrier{
        .dstAccessMask = vk::AccessFlagBits::eTransferWrite,
        .oldLayout = vk::ImageLayout::eUndefined,
        .newLayout = vk::ImageLayout::eTransferDstOptimal,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = swapchain->Image(image),
        .subresourceRange = range,
    };
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eTransfer,
                        {}, {}, {}, barrier, dl);
    // A slow pulse of the clear colour shows the game's frames arriving.
    const float phase = static_cast<float>(game_frame % 120) / 60.0f;
    const float level = 0.08f + 0.06f * (phase < 1.0f ? phase : 2.0f - phase);
    const vk::ClearColorValue colour{std::array<float, 4>{level, level, level * 1.4f, 1.0f}};
    cmd.clearColorImage(swapchain->Image(image), vk::ImageLayout::eTransferDstOptimal, colour,
                        range, dl);
    barrier.srcAccessMask = vk::AccessFlagBits::eTransferWrite;
    barrier.dstAccessMask = {};
    barrier.oldLayout = vk::ImageLayout::eTransferDstOptimal;
    barrier.newLayout = vk::ImageLayout::ePresentSrcKHR;
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer,
                        vk::PipelineStageFlagBits::eBottomOfPipe, {}, {}, {}, barrier, dl);
    if (timestamps) {
        cmd.writeTimestamp(vk::PipelineStageFlagBits::eBottomOfPipe, timestamps,
                           Timestamps * slot_index + 1, dl);
    }
    (void)cmd.end(dl);
}

void Thread::ReadTimes(u32 slot_index) {
    Slot& slot = slots[slot_index];
    if (!slot.timed) {
        return;
    }
    slot.timed = false;
    std::array<u64, Timestamps> ticks{};
    const vk::Result result = d.device.getQueryPoolResults(
        timestamps, Timestamps * slot_index, Timestamps, sizeof(ticks), ticks.data(), sizeof(u64),
        vk::QueryResultFlagBits::e64, d.dispatch);
    if (result == vk::Result::eSuccess && ticks[1] >= ticks[0]) {
        gpu_ms += static_cast<double>(ticks[1] - ticks[0]) * d.timestamp_period * 1e-6;
        timed++;
    }
}

void Thread::Frame(u64 game_frame) {
    const auto start = std::chrono::steady_clock::now();
    const auto& dl = d.dispatch;
    const u32 slot_index = next_slot;
    next_slot = (next_slot + 1) % SlotCount;
    Slot& slot = slots[slot_index];
    (void)d.device.waitForFences(slot.done, true, UINT64_MAX, dl);
    ReadTimes(slot_index);

    const Window::Size size = Window::PixelSize();
    if (size.width == 0 || size.height == 0) {
        return;
    }
    const vk::Extent2D extent = swapchain->Extent();
    if ((size.width != extent.width || size.height != extent.height) && !Recreate()) {
        return;
    }
    u32 image = 0;
    if (!swapchain->Acquire(slot.acquired, image)) {
        Recreate();
        return;
    }
    (void)d.device.resetFences(slot.done, dl);
    Record(slot.cmd, slot_index, image, game_frame);
    const vk::PipelineStageFlags wait_stage = vk::PipelineStageFlagBits::eTransfer;
    const vk::Semaphore rendered = swapchain->Rendered(image);
    const vk::SubmitInfo submit{
        .waitSemaphoreCount = 1,
        .pWaitSemaphores = &slot.acquired,
        .pWaitDstStageMask = &wait_stage,
        .commandBufferCount = 1,
        .pCommandBuffers = &slot.cmd,
        .signalSemaphoreCount = 1,
        .pSignalSemaphores = &rendered,
    };
    if (const vk::Result result = d.queue.submit(submit, slot.done, dl);
        result != vk::Result::eSuccess) {
        LOG_ERROR(Render_Vulkan, "GRRport: the renderer's submit failed: {}",
                  vk::to_string(result));
        return;
    }
    slot.timed = static_cast<bool>(timestamps);
    if (!swapchain->Present(image)) {
        Recreate();
    }
    cpu += std::chrono::steady_clock::now() - start;
    frames++;
}

void Thread::Report() {
    LOG_INFO(Render_Vulkan,
             "GRRport: renderer: {} frames drawn, {} game frames not drawn; render thread "
             "{:.3f} ms, GPU {:.3f} ms per frame",
             frames, skipped, cpu.count() / frames, timed != 0 ? gpu_ms / timed : 0.0);
    frames = 0;
    skipped = 0;
    cpu = {};
    gpu_ms = 0.0;
    timed = 0;
}

void Thread::Run() {
    Common::SetCurrentThreadName("GRRport Render");
    if (!Init()) {
        LOG_ERROR(Render_Vulkan, "GRRport: the renderer did not start");
        return;
    }
    LogOverlays();
    u64 seen = g_game_frames.load(std::memory_order_acquire);
    for (;;) {
        g_game_frames.wait(seen, std::memory_order_acquire);
        const u64 latest = g_game_frames.load(std::memory_order_acquire);
        skipped += latest - seen - 1;
        seen = latest;
        Frame(latest);
        if (frames >= ReportFrames) {
            Report();
        }
    }
}

} // namespace

bool Wanted() {
    static const bool wanted = std::getenv("GRRPORT_NATIVE") != nullptr;
    return wanted;
}

void Start() {
    std::thread([] {
        static Thread thread;
        thread.Run();
    }).detach();
}

void OnGameFrame() {
    g_game_frames.fetch_add(1, std::memory_order_release);
    g_game_frames.notify_one();
}

} // namespace GrrPort::Grr::Renderer
