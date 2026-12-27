// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <span>
#include <vector>

#include "common/logging/log.h"
#include "graphics/grrport/grr/device.h"
#include "graphics/grrport/grr/meshes.h"
#include "graphics/grrport/grr/motion.h"
#include "graphics/grrport/grr/shaders/grr_camera_motion_frag.h"
#include "graphics/grrport/grr/shaders/grr_composite_vert.h"
#include "graphics/grrport/grr/shaders/grr_motion_frag.h"
#include "graphics/grrport/grr/shaders/grr_motion_vert.h"
#include "graphics/grrport/settings.h"

namespace GrrPort::Grr::Motion {

namespace {

using Matrix = std::array<float, 16>;
using Point = std::array<float, 3>;

constexpr vk::Format Format = vk::Format::eR16G16Sfloat;
// The moving draws a frame shows at most; the others move with the camera.
constexpr u32 MaxMoving = 4096;
// A draw is not the last frame's when it is further from it than this, in metres.
constexpr float FurthestMove = 10.0f;
// Another shot: a camera that jumps by this many metres, turns by more than 45 degrees or changes
// its field of view by this many radians between two frames, or a pause of this many ms.
constexpr float CutDistance = 30.0f;
constexpr float CutCosine = 0.7071f;
constexpr float CutFov = 0.35f;
constexpr float CutPause = 100.0f;

// motion.vert's per-instance attributes.
struct Instance {
    Matrix now;
    Matrix last;
    std::array<float, 4> contour_plane;
    std::array<float, 2> contour_width;
    u32 bones;
    u32 last_bones;
    u32 bone_count;
    u32 unused;
};
static_assert(sizeof(Instance) == 168);

// motion.frag's push constants.
struct Constants {
    Matrix reprojection;
    std::array<float, 2> inverse_w;
    std::array<float, 2> jitter;
};

struct Camera {
    Matrix view_proj{};
    Matrix clip_to_world{};
    std::array<float, 4> eye{};
    Point forward{};
    float fov = 0.0f;
};

const Device* g_device = nullptr;
Memory* g_memory = nullptr;
vk::RenderPass g_pass;
vk::Sampler g_sampler;
vk::DescriptorSetLayout g_set_layout;
vk::DescriptorPool g_pool;
vk::DescriptorSet g_set;
vk::PipelineLayout g_layout;
vk::Pipeline g_camera_motion;
vk::Pipeline g_moving;
Image g_target;
vk::Framebuffer g_framebuffer;
// The bones the last frame drew with, copied from its slot of the scene ring.
Buffer g_last_bones;
std::vector<Buffer> g_instances;

// The frame being drawn and the last one drawn: the cameras, and the last one's draws.
Camera g_now;
Camera g_last;
bool g_cut = true;
std::chrono::steady_clock::time_point g_time{};
std::vector<Scene::Mover> g_last_movers;
// The last frame's draws by their mesh: the first of each hash and the next after each.
std::vector<u32> g_heads;
std::vector<u32> g_nexts;
constexpr u32 None = ~0u;

u32 HashOf(const Scene::Mover& mover) {
    const u64 mesh = u64{static_cast<u32>(mover.vertex_offset)} << 32 | mover.first_index;
    return static_cast<u32>(mesh * 0x9e3779b97f4a7c15ull >> 40) &
           static_cast<u32>(g_heads.size() - 1);
}

void IndexLast() {
    g_heads.assign(std::bit_ceil(std::max<size_t>(g_last_movers.size(), 1)), None);
    g_nexts.resize(g_last_movers.size());
    for (u32 i = 0; i < g_last_movers.size(); i++) {
        u32& head = g_heads[HashOf(g_last_movers[i])];
        g_nexts[i] = std::exchange(head, i);
    }
}

// The rows that take a clip position's x, y, 1 and w to the last frame's clip position of the same
// place in the world: through the place less the eye's, as clip_to_world gives it.
Matrix Reprojection() {
    const Matrix& last = g_last.view_proj;
    Matrix out;
    for (u32 k = 0; k < 4; k++) {
        double eye = last[12 + k];
        for (u32 j = 0; j < 3; j++) {
            eye += double{g_now.eye[j]} * last[j * 4 + k];
        }
        for (const u32 i : {0u, 1u, 3u}) {
            double sum = 0.0;
            for (u32 j = 0; j < 3; j++) {
                sum += double{g_now.clip_to_world[i * 4 + j]} * last[j * 4 + k];
            }
            out[i * 4 + k] = static_cast<float>(sum);
        }
        out[8 + k] = static_cast<float>(eye);
    }
    return out;
}

// Where a draw stands in the world.
Point PlaceOf(const Scene::Mover& mover, const Camera& camera) {
    const Matrix& m = mover.world_view_proj;
    const auto& p = mover.anchor;
    Point place{camera.eye[0], camera.eye[1], camera.eye[2]};
    for (const u32 i : {0u, 1u, 3u}) {
        const float clip = p[0] * m[i] + p[1] * m[4 + i] + p[2] * m[8 + i] + m[12 + i];
        for (u32 j = 0; j < 3; j++) {
            place[j] += clip * camera.clip_to_world[i * 4 + j];
        }
    }
    return place;
}

// Whether last places a draw where the camera's motion alone takes now, to a fifth of a pixel.
bool IsStill(const Matrix& now, const Matrix& last, const Matrix& reprojection) {
    const float far_off = 2e-4f * std::abs(now[15]) + 1e-3f;
    for (u32 row = 0; row < 4; row++) {
        for (const u32 k : {0u, 1u, 3u}) {
            const float expected =
                now[row * 4] * reprojection[k] + now[row * 4 + 1] * reprojection[4 + k] +
                now[row * 4 + 3] * reprojection[12 + k] + (row == 3 ? reprojection[8 + k] : 0.0f);
            const float off = std::abs(expected - last[row * 4 + k]);
            if (off > (row == 3 ? far_off : 2e-4f * std::max(std::abs(expected), 1.0f))) {
                return false;
            }
        }
    }
    return true;
}

// The last frame's draw that mover is, None when it has none or did not move by itself: of the
// draws of the same mesh the nearest one.
u32 FindLast(const Scene::Mover& mover, const Matrix& reprojection) {
    const u32 first = g_heads[HashOf(mover)];
    const auto same_mesh = [&](const Scene::Mover& last) {
        return last.first_index == mover.first_index && last.vertex_offset == mover.vertex_offset &&
               last.bone_count == mover.bone_count;
    };
    if (mover.bone_count == 0) {
        for (u32 i = first; i != None; i = g_nexts[i]) {
            if (same_mesh(g_last_movers[i]) &&
                IsStill(mover.world_view_proj, g_last_movers[i].world_view_proj, reprojection)) {
                return None;
            }
        }
    }
    u32 found = None;
    float nearest = FurthestMove * FurthestMove;
    const Point place = PlaceOf(mover, g_now);
    for (u32 i = first; i != None; i = g_nexts[i]) {
        if (!same_mesh(g_last_movers[i])) {
            continue;
        }
        const Point last = PlaceOf(g_last_movers[i], g_last);
        float square = 0.0f;
        for (u32 j = 0; j < 3; j++) {
            square += (place[j] - last[j]) * (place[j] - last[j]);
        }
        if (square < nearest) {
            nearest = square;
            found = i;
        }
    }
    return found;
}

vk::RenderPass CreatePass() {
    const vk::AttachmentDescription attachment{
        .format = Format,
        .samples = vk::SampleCountFlagBits::e1,
        .loadOp = vk::AttachmentLoadOp::eDontCare,
        .storeOp = vk::AttachmentStoreOp::eStore,
        .stencilLoadOp = vk::AttachmentLoadOp::eDontCare,
        .stencilStoreOp = vk::AttachmentStoreOp::eDontCare,
        .initialLayout = vk::ImageLayout::eUndefined,
        .finalLayout = vk::ImageLayout::eGeneral,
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
    constexpr vk::PipelineStageFlags readers =
        vk::PipelineStageFlagBits::eFragmentShader | vk::PipelineStageFlagBits::eComputeShader;
    const std::array dependencies{
        vk::SubpassDependency{
            .srcSubpass = VK_SUBPASS_EXTERNAL,
            .dstSubpass = 0,
            .srcStageMask = vk::PipelineStageFlagBits::eColorAttachmentOutput | readers,
            .dstStageMask = vk::PipelineStageFlagBits::eColorAttachmentOutput,
            .srcAccessMask = vk::AccessFlagBits::eColorAttachmentWrite,
            .dstAccessMask = vk::AccessFlagBits::eColorAttachmentWrite,
        },
        vk::SubpassDependency{
            .srcSubpass = 0,
            .dstSubpass = VK_SUBPASS_EXTERNAL,
            .srcStageMask = vk::PipelineStageFlagBits::eColorAttachmentOutput,
            .dstStageMask = readers,
            .srcAccessMask = vk::AccessFlagBits::eColorAttachmentWrite,
            .dstAccessMask = vk::AccessFlagBits::eShaderRead,
        },
    };
    return g_device->device
        .createRenderPass(
            {
                .attachmentCount = 1,
                .pAttachments = &attachment,
                .subpassCount = 1,
                .pSubpasses = &subpass,
                .dependencyCount = static_cast<u32>(dependencies.size()),
                .pDependencies = dependencies.data(),
            },
            nullptr, g_device->dispatch)
        .value;
}

vk::Pipeline CreatePipeline(std::span<const u32> vertex_code, std::span<const u32> fragment_code,
                            const vk::PipelineVertexInputStateCreateInfo& vertex_input) {
    const auto& d = *g_device;
    const auto& dl = d.dispatch;
    const vk::ShaderModule vertex = CreateModule(d, vertex_code);
    const vk::ShaderModule fragment = CreateModule(d, fragment_code);
    const BuildNote note{vertex, fragment};
    const std::array stages{
        vk::PipelineShaderStageCreateInfo{
            .stage = vk::ShaderStageFlagBits::eVertex, .module = vertex, .pName = "main"},
        vk::PipelineShaderStageCreateInfo{
            .stage = vk::ShaderStageFlagBits::eFragment, .module = fragment, .pName = "main"},
    };
    const vk::PipelineInputAssemblyStateCreateInfo assembly{
        .topology = vk::PrimitiveTopology::eTriangleList};
    const vk::PipelineViewportStateCreateInfo viewport{.viewportCount = 1, .scissorCount = 1};
    const vk::PipelineRasterizationStateCreateInfo raster{
        .polygonMode = vk::PolygonMode::eFill,
        .cullMode = vk::CullModeFlagBits::eNone,
        .lineWidth = 1.0f,
    };
    const vk::PipelineMultisampleStateCreateInfo multisample{.rasterizationSamples =
                                                                 vk::SampleCountFlagBits::e1};
    const vk::PipelineDepthStencilStateCreateInfo depth{};
    const vk::PipelineColorBlendAttachmentState attachment{
        .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG,
    };
    const vk::PipelineColorBlendStateCreateInfo blend{.attachmentCount = 1,
                                                      .pAttachments = &attachment};
    const std::array dynamic{vk::DynamicState::eViewport, vk::DynamicState::eScissor};
    const vk::PipelineDynamicStateCreateInfo dynamic_state{
        .dynamicStateCount = static_cast<u32>(dynamic.size()), .pDynamicStates = dynamic.data()};
    const auto [result, pipeline] =
        d.device.createGraphicsPipeline(d.pipeline_cache,
                                        {
                                            .stageCount = static_cast<u32>(stages.size()),
                                            .pStages = stages.data(),
                                            .pVertexInputState = &vertex_input,
                                            .pInputAssemblyState = &assembly,
                                            .pViewportState = &viewport,
                                            .pRasterizationState = &raster,
                                            .pMultisampleState = &multisample,
                                            .pDepthStencilState = &depth,
                                            .pColorBlendState = &blend,
                                            .pDynamicState = &dynamic_state,
                                            .layout = g_layout,
                                            .renderPass = g_pass,
                                        },
                                        nullptr, dl);
    d.device.destroyShaderModule(vertex, nullptr, dl);
    d.device.destroyShaderModule(fragment, nullptr, dl);
    if (result != vk::Result::eSuccess) {
        LogNoPipeline(result);
        return {};
    }
    return pipeline;
}

vk::Pipeline CreateMovingPipeline() {
    const std::array bindings{
        vk::VertexInputBindingDescription{0, sizeof(Meshes::Position),
                                          vk::VertexInputRate::eVertex},
        vk::VertexInputBindingDescription{1, sizeof(Instance), vk::VertexInputRate::eInstance},
        vk::VertexInputBindingDescription{2, sizeof(Meshes::Vertex), vk::VertexInputRate::eVertex},
        vk::VertexInputBindingDescription{3, sizeof(Meshes::Surface), vk::VertexInputRate::eVertex},
    };
    using Format = vk::Format;
    std::array<vk::VertexInputAttributeDescription, 15> attributes{{
        {0, 0, Format::eR32G32B32Sfloat, 0},
        {1, 2, Format::eR8G8B8A8Uint, offsetof(Meshes::Vertex, bones)},
        {2, 2, Format::eR32G32B32A32Sfloat, offsetof(Meshes::Vertex, weights)},
        {3, 3, Format::eR16G16B16A16Sfloat, offsetof(Meshes::Surface, normal)},
        {12, 1, Format::eR32G32B32A32Sfloat, offsetof(Instance, contour_plane)},
        {13, 1, Format::eR32G32Sfloat, offsetof(Instance, contour_width)},
        {14, 1, Format::eR32G32B32Uint, offsetof(Instance, bones)},
    }};
    // Both matrices, a row for each location.
    for (u32 row = 0; row < 8; row++) {
        attributes[7 + row] = {4 + row, 1, Format::eR32G32B32A32Sfloat, row * 16};
    }
    return CreatePipeline(
        GRR_MOTION_VERT, GRR_MOTION_FRAG,
        {
            .vertexBindingDescriptionCount = static_cast<u32>(bindings.size()),
            .pVertexBindingDescriptions = bindings.data(),
            .vertexAttributeDescriptionCount = static_cast<u32>(attributes.size()),
            .pVertexAttributeDescriptions = attributes.data(),
        });
}

} // namespace

bool Wanted() {
    static const bool wanted = [] {
        const Settings::Graphics& graphics = Settings::Get().graphics;
        return Settings::ReplacesAntialiasing(graphics.upscaler) ||
               graphics.frame_generation != Settings::FrameGeneration::Off;
    }();
    return wanted;
}

bool Create(const Device& device, Memory& memory, u32 slots) {
    g_device = &device;
    g_memory = &memory;
    const auto& dl = device.dispatch;
    g_pass = CreatePass();
    g_sampler = device.device.createSampler({}, nullptr, dl).value;
    using Type = vk::DescriptorType;
    using Stage = vk::ShaderStageFlagBits;
    const std::array bindings{
        vk::DescriptorSetLayoutBinding{0, Type::eStorageBufferDynamic, 1, Stage::eVertex},
        vk::DescriptorSetLayoutBinding{1, Type::eStorageBuffer, 1, Stage::eVertex},
        vk::DescriptorSetLayoutBinding{2, Type::eCombinedImageSampler, 1, Stage::eFragment},
    };
    g_set_layout =
        device.device
            .createDescriptorSetLayout(
                {.bindingCount = static_cast<u32>(bindings.size()), .pBindings = bindings.data()},
                nullptr, dl)
            .value;
    const std::array sizes{
        vk::DescriptorPoolSize{Type::eStorageBufferDynamic, 1},
        vk::DescriptorPoolSize{Type::eStorageBuffer, 1},
        vk::DescriptorPoolSize{Type::eCombinedImageSampler, 1},
    };
    g_pool = device.device
                 .createDescriptorPool({.maxSets = 1,
                                        .poolSizeCount = static_cast<u32>(sizes.size()),
                                        .pPoolSizes = sizes.data()},
                                       nullptr, dl)
                 .value;
    if (!g_pass || !g_sampler || !g_set_layout || !g_pool) {
        return false;
    }
    const auto [result, sets] = device.device.allocateDescriptorSets(
        {.descriptorPool = g_pool, .descriptorSetCount = 1, .pSetLayouts = &g_set_layout}, dl);
    if (result != vk::Result::eSuccess) {
        return false;
    }
    g_set = sets.front();
    const vk::PushConstantRange range{.stageFlags = Stage::eFragment, .size = sizeof(Constants)};
    g_layout = device.device
                   .createPipelineLayout({.setLayoutCount = 1,
                                          .pSetLayouts = &g_set_layout,
                                          .pushConstantRangeCount = 1,
                                          .pPushConstantRanges = &range},
                                         nullptr, dl)
                   .value;
    if (!g_layout) {
        return false;
    }
    g_camera_motion = CreatePipeline(GRR_COMPOSITE_VERT, GRR_CAMERA_MOTION_FRAG, {});
    g_moving = CreateMovingPipeline();
    for (u32 i = 0; i < slots; i++) {
        g_instances.push_back(memory.CreateBuffer(MaxMoving * sizeof(Instance),
                                                  vk::BufferUsageFlagBits::eVertexBuffer,
                                                  Placement::Upload));
        if (g_instances.back().mapped == nullptr) {
            return false;
        }
    }
    return g_camera_motion && g_moving;
}

bool CreateTargets(vk::Extent2D extent, vk::ImageView depth) {
    const auto& dl = g_device->dispatch;
    g_target = g_memory->CreateImage(Format, extent,
                                     vk::ImageUsageFlagBits::eColorAttachment |
                                         vk::ImageUsageFlagBits::eSampled |
                                         vk::ImageUsageFlagBits::eStorage,
                                     vk::ImageAspectFlagBits::eColor);
    if (!g_target.image) {
        return false;
    }
    g_framebuffer = g_device->device
                        .createFramebuffer(
                            {
                                .renderPass = g_pass,
                                .attachmentCount = 1,
                                .pAttachments = &g_target.view,
                                .width = extent.width,
                                .height = extent.height,
                                .layers = 1,
                            },
                            nullptr, dl)
                        .value;
    const vk::DescriptorImageInfo info{
        .sampler = g_sampler,
        .imageView = depth,
        .imageLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal,
    };
    g_device->device.updateDescriptorSets(
        vk::WriteDescriptorSet{
            .dstSet = g_set,
            .dstBinding = 2,
            .descriptorCount = 1,
            .descriptorType = vk::DescriptorType::eCombinedImageSampler,
            .pImageInfo = &info,
        },
        {}, dl);
    g_cut = true;
    return static_cast<bool>(g_framebuffer);
}

void DestroyTargets() {
    if (g_device == nullptr) {
        return;
    }
    g_device->device.destroyFramebuffer(g_framebuffer, nullptr, g_device->dispatch);
    g_framebuffer = vk::Framebuffer{};
    g_memory->Destroy(g_target);
}

bool Rebind(vk::Buffer ring, u32 bone_rows) {
    const u64 bytes = bone_rows * 16ull;
    g_memory->Destroy(g_last_bones);
    // The bones they name are gone.
    g_last_movers.clear();
    g_last_bones = g_memory->CreateBuffer(
        bytes, vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eTransferDst,
        Placement::Device);
    if (!g_last_bones.buffer) {
        return false;
    }
    const std::array infos{
        vk::DescriptorBufferInfo{ring, 0, bytes},
        vk::DescriptorBufferInfo{g_last_bones.buffer, 0, bytes},
    };
    const std::array writes{
        vk::WriteDescriptorSet{
            .dstSet = g_set,
            .dstBinding = 0,
            .descriptorCount = 1,
            .descriptorType = vk::DescriptorType::eStorageBufferDynamic,
            .pBufferInfo = &infos[0],
        },
        vk::WriteDescriptorSet{
            .dstSet = g_set,
            .dstBinding = 1,
            .descriptorCount = 1,
            .descriptorType = vk::DescriptorType::eStorageBuffer,
            .pBufferInfo = &infos[1],
        },
    };
    g_device->device.updateDescriptorSets(writes, {}, g_device->dispatch);
    return true;
}

void Forget() {
    g_time = {};
}

Upscaler::View Begin(const Scene::Header& header) {
    const auto time = std::chrono::steady_clock::now();
    const float ms = std::chrono::duration<float, std::milli>(time - g_time).count();
    const bool first = g_time == std::chrono::steady_clock::time_point{};
    g_time = time;
    g_last = g_now;
    const auto& back = header.clip_to_world;
    const float length = std::hypot(back[12], back[13], back[14]);
    g_now = {
        .view_proj = header.view_proj,
        .clip_to_world = back,
        .eye = header.eye,
        .forward = {back[12] / length, back[13] / length, back[14] / length},
        .fov = 2.0f * std::atan(1.0f / header.projection_y),
    };
    const float moved = std::hypot(g_now.eye[0] - g_last.eye[0], g_now.eye[1] - g_last.eye[1],
                                   g_now.eye[2] - g_last.eye[2]);
    const float cosine = g_now.forward[0] * g_last.forward[0] +
                         g_now.forward[1] * g_last.forward[1] +
                         g_now.forward[2] * g_last.forward[2];
    // A value that is no number, of a camera without a projection, is a cut too.
    const bool same = moved < CutDistance && cosine > CutCosine &&
                      std::abs(g_now.fov - g_last.fov) < CutFov && ms < CutPause;
    g_cut = first || header.cut != 0 || !same;
    const auto& inverse = header.inverse_projection;
    Upscaler::View view{.frame_ms = first ? 33.3f : std::min(ms, 200.0f), .cut = g_cut};
    const float near_plane = 1.0f / (inverse[15] - inverse[11]);
    const float far_plane = 1.0f / (inverse[15] + inverse[11]);
    // While the game loads, its camera has no projection yet: the upscalers take only a real one.
    if (near_plane > 0.0f && far_plane > near_plane && std::isfinite(far_plane) &&
        g_now.fov > 0.0f) {
        view.near_plane = near_plane;
        view.far_plane = far_plane;
        view.fov = g_now.fov;
    }
    return view;
}

void Record(vk::CommandBuffer cmd, u32 slot, const SceneRing::Packet& packet, vk::Buffer ring,
            Upscaler::Offset jitter) {
    const auto& dl = g_device->dispatch;
    const Scene::Header& header = *packet.header;
    std::vector<Scene::Mover>& movers = SceneRing::ListsOf(packet.slot).movers;
    if (g_cut) {
        // Every place where it was: no motion.
        g_last = g_now;
        g_last_movers.clear();
    }
    const Constants constants{
        .reprojection = Reprojection(),
        .inverse_w = {header.inverse_projection[11], header.inverse_projection[15]},
        .jitter = {jitter.x, jitter.y},
    };
    const vk::Extent2D extent = g_target.extent;
    cmd.beginRenderPass(
        {
            .renderPass = g_pass,
            .framebuffer = g_framebuffer,
            .renderArea = {.extent = extent},
        },
        vk::SubpassContents::eInline, dl);
    const float width = static_cast<float>(extent.width);
    const float height = static_cast<float>(extent.height);
    cmd.setViewport(0, vk::Viewport{.width = width, .height = height, .maxDepth = 1.0f}, dl);
    cmd.setScissor(0, vk::Rect2D{.extent = extent}, dl);
    const u32 bones = static_cast<u32>(packet.offset + header.layout.bones);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, g_layout, 0, g_set, bones, dl);
    cmd.pushConstants(g_layout, vk::ShaderStageFlagBits::eFragment, 0, sizeof(constants),
                      &constants, dl);
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, g_camera_motion, dl);
    cmd.draw(3, 1, 0, 0, dl);
    // The scene's viewport, with its jitter.
    cmd.setViewport(0,
                    vk::Viewport{.x = jitter.x,
                                 .y = height + jitter.y,
                                 .width = width,
                                 .height = -height,
                                 .minDepth = 1.0f},
                    dl);
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, g_moving, dl);
    const std::array buffers{Meshes::VertexBuffer(), g_instances[slot].buffer,
                             Meshes::VertexBuffer(), Meshes::VertexBuffer()};
    const std::array<vk::DeviceSize, 4> offsets{0, 0, Meshes::AttributesOffset(),
                                                Meshes::SurfacesOffset()};
    cmd.bindVertexBuffers(0, buffers, offsets, dl);
    cmd.bindIndexBuffer(Meshes::IndexBuffer(), 0, vk::IndexType::eUint16, dl);
    IndexLast();
    auto* const instances = reinterpret_cast<Instance*>(g_instances[slot].mapped);
    u32 moving = 0;
    for (const Scene::Mover& mover : movers) {
        const u32 last = FindLast(mover, constants.reprojection);
        if (last == None) {
            continue;
        }
        if (moving == MaxMoving) {
            break;
        }
        const Instance instance{
            .now = mover.world_view_proj,
            .last = g_last_movers[last].world_view_proj,
            .contour_plane = mover.contour_plane,
            .contour_width = mover.contour_width,
            .bones = mover.bones,
            .last_bones = g_last_movers[last].bones,
            .bone_count = mover.bone_count,
            .unused = 0,
        };
        std::memcpy(&instances[moving], &instance, sizeof(instance));
        cmd.drawIndexed(mover.index_count, 1, mover.first_index, mover.vertex_offset, moving++, dl);
    }
    cmd.endRenderPass(dl);
    // This frame's become the last one's; the slot gets the older ones' memory.
    std::swap(g_last_movers, movers);
    if (header.bone_rows == 0) {
        return;
    }
    const auto wait = [&](vk::PipelineStageFlags from, vk::AccessFlags writes,
                          vk::PipelineStageFlags to, vk::AccessFlags accesses) {
        cmd.pipelineBarrier(from, to, {},
                            vk::MemoryBarrier{.srcAccessMask = writes, .dstAccessMask = accesses},
                            {}, {}, dl);
    };
    wait(vk::PipelineStageFlagBits::eVertexShader, {}, vk::PipelineStageFlagBits::eTransfer,
         vk::AccessFlagBits::eTransferWrite);
    cmd.copyBuffer(ring, g_last_bones.buffer, vk::BufferCopy{bones, 0, header.bone_rows * 16ull},
                   dl);
    wait(vk::PipelineStageFlagBits::eTransfer, vk::AccessFlagBits::eTransferWrite,
         vk::PipelineStageFlagBits::eVertexShader, vk::AccessFlagBits::eShaderRead);
}

vk::Image Target() {
    return g_target.image;
}

vk::ImageView TargetView() {
    return g_target.view;
}

} // namespace GrrPort::Grr::Motion
