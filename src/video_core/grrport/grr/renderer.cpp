// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <chrono>
#include <cstdlib>
#include <memory>
#include <thread>
#include <vector>

#include "common/logging/log.h"
#include "common/thread.h"
#include "video_core/grrport/grr/device.h"
#include "video_core/grrport/grr/renderer.h"
#include "video_core/grrport/grr/scene.h"
#include "video_core/grrport/grr/scene_ring.h"
#include "video_core/grrport/grr/shaders/grr_debug_frag.h"
#include "video_core/grrport/grr/shaders/grr_debug_vert.h"
#include "video_core/grrport/memory.h"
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
// The grid's 101 lines in both directions and the three axes, two vertices each (debug.vert).
constexpr u32 GridVertices = 2 * 2 * 101 + 2 * 3;
constexpr u32 CrossVertices = 2 * 3;

using Ms = std::chrono::duration<double, std::milli>;

// The push constants of debug.vert.
struct DebugConstants {
    std::array<float, 16> view_proj;
    std::array<float, 4> eye;
    u32 kind;
};

struct Slot {
    vk::CommandBuffer cmd;
    vk::Fence done;
    vk::Semaphore acquired;
    // The scene ring slot the GPU reads until done.
    u32 scene = SceneRing::Slots;
    // The slot's timestamps hold a submitted frame's times.
    bool timed = false;
};

class Thread {
public:
    void Run();

private:
    bool Init();
    bool CreatePipeline();
    bool Recreate();
    vk::Framebuffer Framebuffer(u32 image);
    void Frame(const SceneRing::Packet& packet);
    void Record(vk::CommandBuffer cmd, u32 slot_index, u32 image, const SceneRing::Packet& packet);
    void ReadTimes(u32 slot_index);
    void Report();

    Device d;
    std::unique_ptr<Memory> memory;
    Buffer ring;
    std::unique_ptr<Swapchain> swapchain;
    vk::RenderPass render_pass;
    std::vector<vk::Framebuffer> framebuffers;
    vk::PipelineLayout layout;
    vk::Pipeline lines;
    vk::CommandPool pool;
    vk::QueryPool timestamps;
    std::array<Slot, SlotCount> slots{};
    u32 next_slot = 0;

    // Since the last report.
    u32 frames = 0;
    u64 not_drawn = 0;
    u32 markers = 0;
    Ms cpu{};
    double gpu_ms = 0.0;
    u32 timed = 0;
};

bool Thread::CreatePipeline() {
    const auto& dl = d.dispatch;
    const vk::AttachmentDescription colour{
        .format = swapchain->Format(),
        .samples = vk::SampleCountFlagBits::e1,
        .loadOp = vk::AttachmentLoadOp::eClear,
        .storeOp = vk::AttachmentStoreOp::eStore,
        .stencilLoadOp = vk::AttachmentLoadOp::eDontCare,
        .stencilStoreOp = vk::AttachmentStoreOp::eDontCare,
        .initialLayout = vk::ImageLayout::eUndefined,
        .finalLayout = vk::ImageLayout::ePresentSrcKHR,
    };
    const vk::AttachmentReference reference{
        .attachment = 0,
        .layout = vk::ImageLayout::eColorAttachmentOptimal,
    };
    const vk::SubpassDescription subpass{
        .pipelineBindPoint = vk::PipelineBindPoint::eGraphics,
        .colorAttachmentCount = 1,
        .pColorAttachments = &reference,
    };
    // The image is written once the acquire's semaphore, waited at this stage, has signalled.
    const vk::SubpassDependency dependency{
        .srcSubpass = VK_SUBPASS_EXTERNAL,
        .dstSubpass = 0,
        .srcStageMask = vk::PipelineStageFlagBits::eColorAttachmentOutput,
        .dstStageMask = vk::PipelineStageFlagBits::eColorAttachmentOutput,
        .dstAccessMask = vk::AccessFlagBits::eColorAttachmentWrite,
    };
    render_pass = d.device
                      .createRenderPass(
                          {
                              .attachmentCount = 1,
                              .pAttachments = &colour,
                              .subpassCount = 1,
                              .pSubpasses = &subpass,
                              .dependencyCount = 1,
                              .pDependencies = &dependency,
                          },
                          nullptr, dl)
                      .value;

    const vk::PushConstantRange range{
        .stageFlags = vk::ShaderStageFlagBits::eVertex,
        .size = sizeof(DebugConstants),
    };
    layout = d.device
                 .createPipelineLayout({.pushConstantRangeCount = 1, .pPushConstantRanges = &range},
                                       nullptr, dl)
                 .value;

    const vk::ShaderModule vertex =
        d.device
            .createShaderModule({.codeSize = sizeof(GRR_DEBUG_VERT), .pCode = GRR_DEBUG_VERT},
                                nullptr, dl)
            .value;
    const vk::ShaderModule fragment =
        d.device
            .createShaderModule({.codeSize = sizeof(GRR_DEBUG_FRAG), .pCode = GRR_DEBUG_FRAG},
                                nullptr, dl)
            .value;
    const std::array stages{
        vk::PipelineShaderStageCreateInfo{
            .stage = vk::ShaderStageFlagBits::eVertex,
            .module = vertex,
            .pName = "main",
        },
        vk::PipelineShaderStageCreateInfo{
            .stage = vk::ShaderStageFlagBits::eFragment,
            .module = fragment,
            .pName = "main",
        },
    };
    // The markers are per-instance attributes read from the scene ring.
    const vk::VertexInputBindingDescription binding{
        .binding = 0,
        .stride = sizeof(Scene::Marker),
        .inputRate = vk::VertexInputRate::eInstance,
    };
    const std::array attributes{
        vk::VertexInputAttributeDescription{
            .location = 0,
            .binding = 0,
            .format = vk::Format::eR32G32B32Sfloat,
            .offset = 0,
        },
        vk::VertexInputAttributeDescription{
            .location = 1,
            .binding = 0,
            .format = vk::Format::eR32Uint,
            .offset = 12,
        },
    };
    const vk::PipelineVertexInputStateCreateInfo vertex_input{
        .vertexBindingDescriptionCount = 1,
        .pVertexBindingDescriptions = &binding,
        .vertexAttributeDescriptionCount = static_cast<u32>(attributes.size()),
        .pVertexAttributeDescriptions = attributes.data(),
    };
    const vk::PipelineInputAssemblyStateCreateInfo assembly{
        .topology = vk::PrimitiveTopology::eLineList,
    };
    const vk::PipelineViewportStateCreateInfo viewport{.viewportCount = 1, .scissorCount = 1};
    const vk::PipelineRasterizationStateCreateInfo raster{
        .polygonMode = vk::PolygonMode::eFill,
        .cullMode = vk::CullModeFlagBits::eNone,
        .lineWidth = 1.0f,
    };
    const vk::PipelineMultisampleStateCreateInfo multisample{
        .rasterizationSamples = vk::SampleCountFlagBits::e1,
    };
    const vk::PipelineColorBlendAttachmentState blend{
        .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                          vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA,
    };
    const vk::PipelineColorBlendStateCreateInfo blend_state{
        .attachmentCount = 1,
        .pAttachments = &blend,
    };
    const std::array dynamic{vk::DynamicState::eViewport, vk::DynamicState::eScissor};
    const vk::PipelineDynamicStateCreateInfo dynamic_state{
        .dynamicStateCount = static_cast<u32>(dynamic.size()),
        .pDynamicStates = dynamic.data(),
    };
    const vk::GraphicsPipelineCreateInfo info{
        .stageCount = static_cast<u32>(stages.size()),
        .pStages = stages.data(),
        .pVertexInputState = &vertex_input,
        .pInputAssemblyState = &assembly,
        .pViewportState = &viewport,
        .pRasterizationState = &raster,
        .pMultisampleState = &multisample,
        .pColorBlendState = &blend_state,
        .pDynamicState = &dynamic_state,
        .layout = layout,
        .renderPass = render_pass,
    };
    const auto [result, pipeline] = d.device.createGraphicsPipeline({}, info, nullptr, dl);
    d.device.destroyShaderModule(vertex, nullptr, dl);
    d.device.destroyShaderModule(fragment, nullptr, dl);
    if (result != vk::Result::eSuccess) {
        LOG_ERROR(Render_Vulkan, "GRRport: no debug line pipeline: {}", vk::to_string(result));
        return false;
    }
    lines = pipeline;
    return true;
}

bool Thread::Init() {
    SDL_Window* const window = Window::Create();
    if (window == nullptr || !Grr::CreateDevice(window, d)) {
        return false;
    }
    const auto& dl = d.dispatch;
    memory = std::make_unique<Memory>(d);
    if (!memory->Create()) {
        LOG_ERROR(Render_Vulkan, "GRRport: no memory allocator for the renderer");
        return false;
    }
    ring = memory->CreateBuffer(SceneRing::Slots * SceneRing::SlotBytes,
                                vk::BufferUsageFlagBits::eVertexBuffer, Placement::Upload);
    if (ring.mapped == nullptr) {
        LOG_ERROR(Render_Vulkan, "GRRport: no scene ring");
        return false;
    }
    swapchain = std::make_unique<Swapchain>(d);
    const Window::Size size = Window::PixelSize();
    if (!swapchain->Create(size.width, size.height)) {
        LOG_ERROR(Render_Vulkan, "GRRport: no swapchain for the renderer's window");
        return false;
    }
    // Every pipeline is built before the first frame.
    if (!CreatePipeline()) {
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
    SceneRing::Attach(ring.mapped);
    const vk::Extent2D extent = swapchain->Extent();
    LOG_INFO(Render_Vulkan, "GRRport: renderer window {}x{}, {}; scene ring {} MB", extent.width,
             extent.height, vk::to_string(swapchain->Format()), ring.size >> 20);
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
    for (const vk::Framebuffer framebuffer : framebuffers) {
        d.device.destroyFramebuffer(framebuffer, nullptr, d.dispatch);
    }
    framebuffers.clear();
    return swapchain->Create(size.width, size.height);
}

vk::Framebuffer Thread::Framebuffer(u32 image) {
    if (image >= framebuffers.size()) {
        framebuffers.resize(image + 1);
    }
    if (!framebuffers[image]) {
        const vk::ImageView view = swapchain->View(image);
        const vk::Extent2D extent = swapchain->Extent();
        framebuffers[image] = d.device
                                  .createFramebuffer(
                                      {
                                          .renderPass = render_pass,
                                          .attachmentCount = 1,
                                          .pAttachments = &view,
                                          .width = extent.width,
                                          .height = extent.height,
                                          .layers = 1,
                                      },
                                      nullptr, d.dispatch)
                                  .value;
    }
    return framebuffers[image];
}

void Thread::Record(vk::CommandBuffer cmd, u32 slot_index, u32 image,
                    const SceneRing::Packet& packet) {
    const auto& dl = d.dispatch;
    const Scene::Header& header = *packet.header;
    (void)cmd.begin({.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit}, dl);
    if (timestamps) {
        cmd.resetQueryPool(timestamps, Timestamps * slot_index, Timestamps, dl);
        cmd.writeTimestamp(vk::PipelineStageFlagBits::eTopOfPipe, timestamps,
                           Timestamps * slot_index, dl);
    }
    const vk::Extent2D extent = swapchain->Extent();
    const vk::ClearValue clear{vk::ClearColorValue{std::array<float, 4>{0.08f, 0.08f, 0.1f, 1.0f}}};
    cmd.beginRenderPass(
        {
            .renderPass = render_pass,
            .framebuffer = Framebuffer(image),
            .renderArea = {.extent = extent},
            .clearValueCount = 1,
            .pClearValues = &clear,
        },
        vk::SubpassContents::eInline, dl);
    // A viewport of negative height puts clip space's +y at the top, as the game's projection
    // expects.
    const vk::Viewport viewport{
        .y = static_cast<float>(extent.height),
        .width = static_cast<float>(extent.width),
        .height = -static_cast<float>(extent.height),
        .maxDepth = 1.0f,
    };
    cmd.setViewport(0, viewport, dl);
    cmd.setScissor(0, vk::Rect2D{.extent = extent}, dl);
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, lines, dl);
    cmd.bindVertexBuffers(0, ring.buffer, packet.offset, dl);
    DebugConstants constants{.view_proj = header.view_proj, .eye = header.eye, .kind = 0};
    cmd.pushConstants(layout, vk::ShaderStageFlagBits::eVertex, 0, sizeof(constants), &constants,
                      dl);
    cmd.draw(GridVertices, 1, 0, 0, dl);
    if (header.markers != 0) {
        constants.kind = 1;
        cmd.pushConstants(layout, vk::ShaderStageFlagBits::eVertex, 0, sizeof(constants),
                          &constants, dl);
        cmd.draw(CrossVertices, header.markers, 0, 0, dl);
    }
    cmd.endRenderPass(dl);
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

void Thread::Frame(const SceneRing::Packet& packet) {
    const auto start = std::chrono::steady_clock::now();
    const auto& dl = d.dispatch;
    const u32 slot_index = next_slot;
    next_slot = (next_slot + 1) % SlotCount;
    Slot& slot = slots[slot_index];
    (void)d.device.waitForFences(slot.done, true, UINT64_MAX, dl);
    if (slot.scene != SceneRing::Slots) {
        SceneRing::Release(slot.scene);
        slot.scene = SceneRing::Slots;
    }
    ReadTimes(slot_index);

    const Window::Size size = Window::PixelSize();
    const vk::Extent2D extent = swapchain->Extent();
    const bool resized = size.width != extent.width || size.height != extent.height;
    u32 image = 0;
    if (size.width == 0 || size.height == 0 || (resized && !Recreate())) {
        SceneRing::Release(packet.slot);
        return;
    }
    if (!swapchain->Acquire(slot.acquired, image)) {
        Recreate();
        SceneRing::Release(packet.slot);
        return;
    }
    (void)d.device.resetFences(slot.done, dl);
    Record(slot.cmd, slot_index, image, packet);
    const vk::PipelineStageFlags wait_stage = vk::PipelineStageFlagBits::eColorAttachmentOutput;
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
        SceneRing::Release(packet.slot);
        return;
    }
    slot.scene = packet.slot;
    slot.timed = static_cast<bool>(timestamps);
    if (!swapchain->Present(image)) {
        Recreate();
    }
    markers = packet.header->markers;
    cpu += std::chrono::steady_clock::now() - start;
    frames++;
}

void Thread::Report() {
    LOG_INFO(Render_Vulkan,
             "GRRport: renderer: {} frames drawn, {} captured frames not drawn, {} captures "
             "skipped for want of a slot; render thread {:.3f} ms, GPU {:.3f} ms per frame; "
             "{} item crosses",
             frames, not_drawn, SceneRing::Skipped(), cpu.count() / frames,
             timed != 0 ? gpu_ms / timed : 0.0, markers);
    frames = 0;
    not_drawn = 0;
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
    u64 seen = 0;
    for (;;) {
        SceneRing::Packet packet;
        if (!SceneRing::Take(seen, packet)) {
            continue;
        }
        not_drawn += packet.frame - seen - 1;
        seen = packet.frame;
        Frame(packet);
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

} // namespace GrrPort::Grr::Renderer
