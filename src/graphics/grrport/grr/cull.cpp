// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cstring>
#include <span>
#include <vector>

#include "common/alignment.h"
#include "common/logging/log.h"
#include "graphics/grrport/grr/casters.h"
#include "graphics/grrport/grr/cull.h"
#include "graphics/grrport/grr/device.h"
#include "graphics/grrport/grr/meshes.h"
#include "graphics/grrport/grr/shaders/grr_cull_comp.h"
#include "graphics/grrport/grr/shaders/grr_cull_few_comp.h"
#include "graphics/grrport/grr/shaders/grr_farthest_comp.h"
#include "graphics/grrport/grr/shaders/grr_farthest_spans_comp.h"
#include "graphics/grrport/grr/shaders/grr_farthest_spans_together_comp.h"
#include "graphics/grrport/grr/shaders/grr_farthest_together_comp.h"

namespace GrrPort::Grr::Cull {

namespace {

// farthest.glsl's tiles: the first level's size, and the last's.
constexpr u32 TileSize = 8;
constexpr u32 LastTileSize = 64;
// spans.glsl's.
constexpr u32 SpanSize = 16;
// cull.comp's lanes a group.
constexpr u32 GroupLanes = 32;
// The most groups a dispatch may have on any GPU; a frame's further commands draw all they hold.
constexpr u32 MaxGroups = 65535;
// Below this many triangles in a frame, finding the hidden draws costs more than drawing them.
constexpr u64 LeastTriangles = 250'000;

const Device* g_device = nullptr;
Memory* g_memory = nullptr;
vk::Sampler g_sampler;
vk::DescriptorSetLayout g_set_layout;
vk::DescriptorPool g_pool;
std::vector<vk::DescriptorSet> g_sets;
vk::PipelineLayout g_layout;
vk::Pipeline g_farthest;
vk::Pipeline g_farthest_spans;
vk::Pipeline g_cull;
vk::Pipeline g_cull_few;
u64 g_max_range = 0;
vk::Extent2D g_extent{};
vk::ImageView g_depth;
Buffer g_tiles;
Buffer g_spans;
bool g_culled = false;

// farthest.comp reads the extent and the depth's terms alone.
struct Constants {
    vk::Extent2D extent;
    u32 commands;
    // The word at which the large commands' numbers start.
    u32 large;
    std::array<float, 2> depth_terms;
};

vk::Pipeline CreatePipeline(std::span<const u32> code) {
    const auto& dl = g_device->dispatch;
    const vk::ShaderModule module = CreateModule(*g_device, code);
    const BuildNote note{module};
    const auto [result, pipeline] = g_device->device.createComputePipeline(
        g_device->pipeline_cache,
        {
            .stage =
                {
                    .stage = vk::ShaderStageFlagBits::eCompute,
                    .module = module,
                    .pName = "main",
                },
            .layout = g_layout,
        },
        nullptr, dl);
    g_device->device.destroyShaderModule(module, nullptr, dl);
    if (result != vk::Result::eSuccess) {
        LOG_ERROR(Render_Vulkan, "GRRport: no pipeline for the culling; modules {}", BeingBuilt());
        return {};
    }
    return pipeline;
}

} // namespace

bool Create(const Device& device, Memory& memory, u32 slots) {
    g_device = &device;
    g_memory = &memory;
    const auto& dl = device.dispatch;
    g_max_range = device.gpu.getProperties(dl).limits.maxStorageBufferRange;
    g_sampler = device.device
                    .createSampler(
                        {
                            .addressModeU = vk::SamplerAddressMode::eClampToEdge,
                            .addressModeV = vk::SamplerAddressMode::eClampToEdge,
                            .addressModeW = vk::SamplerAddressMode::eClampToEdge,
                        },
                        nullptr, dl)
                    .value;
    std::array<vk::DescriptorSetLayoutBinding, 6> bindings;
    for (u32 b = 0; b < bindings.size(); b++) {
        bindings[b] = {b,
                       b == 0 ? vk::DescriptorType::eCombinedImageSampler
                              : vk::DescriptorType::eStorageBuffer,
                       1, vk::ShaderStageFlagBits::eCompute};
    }
    g_set_layout =
        device.device
            .createDescriptorSetLayout(
                {.bindingCount = static_cast<u32>(bindings.size()), .pBindings = bindings.data()},
                nullptr, dl)
            .value;
    const std::array sizes{
        vk::DescriptorPoolSize{vk::DescriptorType::eCombinedImageSampler, slots},
        vk::DescriptorPoolSize{vk::DescriptorType::eStorageBuffer, slots * 5},
    };
    g_pool = device.device
                 .createDescriptorPool({.maxSets = slots,
                                        .poolSizeCount = static_cast<u32>(sizes.size()),
                                        .pPoolSizes = sizes.data()},
                                       nullptr, dl)
                 .value;
    if (!g_sampler || !g_set_layout || !g_pool) {
        return false;
    }
    const std::vector<vk::DescriptorSetLayout> layouts(slots, g_set_layout);
    const auto [result, sets] = device.device.allocateDescriptorSets(
        {.descriptorPool = g_pool, .descriptorSetCount = slots, .pSetLayouts = layouts.data()}, dl);
    if (result != vk::Result::eSuccess) {
        return false;
    }
    g_sets.assign(sets.begin(), sets.end());
    const vk::PushConstantRange range{
        .stageFlags = vk::ShaderStageFlagBits::eCompute,
        .size = sizeof(Constants),
    };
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
    const bool together = device.driver_id == vk::DriverId::eNvidiaProprietary;
    g_farthest =
        together ? CreatePipeline(GRR_FARTHEST_TOGETHER_COMP) : CreatePipeline(GRR_FARTHEST_COMP);
    g_farthest_spans = together ? CreatePipeline(GRR_FARTHEST_SPANS_TOGETHER_COMP)
                                : CreatePipeline(GRR_FARTHEST_SPANS_COMP);
    g_cull = CreatePipeline(GRR_CULL_COMP);
    g_cull_few = CreatePipeline(GRR_CULL_FEW_COMP);
    return g_farthest && g_farthest_spans && g_cull && g_cull_few;
}

bool CreateTargets(vk::Extent2D extent, vk::ImageView depth) {
    g_extent = extent;
    g_depth = depth;
    const u64 tiles = u64{Common::AlignUp(extent.width, LastTileSize) / TileSize} *
                      (Common::AlignUp(extent.height, LastTileSize) / TileSize);
    // The levels after the first hold a third of its tiles at most.
    g_tiles = g_memory->CreateBuffer(tiles * 2 * sizeof(float),
                                     vk::BufferUsageFlagBits::eStorageBuffer, Placement::Device);
    g_spans = g_memory->CreateBuffer(SpanTiles() * 4 * sizeof(float),
                                     vk::BufferUsageFlagBits::eStorageBuffer, Placement::Device);
    return g_tiles.buffer && g_spans.buffer;
}

void DestroyTargets() {
    g_memory->Destroy(g_tiles);
    g_memory->Destroy(g_spans);
}

u32 SpanTiles() {
    const auto side = [](u32 pixels) { return Common::AlignUp(pixels, LastTileSize) / SpanSize; };
    return side(g_extent.width) * side(g_extent.height);
}

vk::Buffer Spans() {
    return g_spans.buffer;
}

vk::Buffer Farthest() {
    return g_tiles.buffer;
}

bool FarthestWritten() {
    return g_culled;
}

bool Runs(const Scene::Header& header) {
    return header.queue_triangles >= LeastTriangles && Meshes::SurfacesOffset() <= g_max_range;
}

void Record(vk::CommandBuffer cmd, u32 slot, const SceneRing::Packet& packet, const Buffer& ring,
            bool spans) {
    const Scene::Header& header = *packet.header;
    const u64 offset = packet.offset;
    const u64 positions = Meshes::SurfacesOffset();
    g_culled = Runs(header);
    if (!g_culled && !spans) {
        return;
    }
    const auto& dl = g_device->dispatch;
    const Scene::Layout& where = header.layout;
    // Behind the commands, whose room is one a draw: these leave more of it than they take.
    const std::vector<u32>& large = SceneRing::ListsOf(packet.slot).large;
    const u64 command_bytes = header.commands * sizeof(Scene::DrawCommand);
    const u64 large_bytes = large.size() * sizeof(u32);
    std::memcpy(ring.mapped + offset + where.commands + command_bytes, large.data(), large_bytes);
    const vk::DescriptorImageInfo depth{
        .sampler = g_sampler,
        .imageView = g_depth,
        .imageLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal,
    };
    const std::array buffers{
        vk::DescriptorBufferInfo{g_tiles.buffer, 0, g_tiles.size},
        vk::DescriptorBufferInfo{Meshes::VertexBuffer(), 0, positions},
        vk::DescriptorBufferInfo{ring.buffer, offset + where.draws,
                                 header.draws * sizeof(Scene::Draw)},
        vk::DescriptorBufferInfo{ring.buffer, offset + where.commands, command_bytes + large_bytes},
        vk::DescriptorBufferInfo{g_spans.buffer, 0, g_spans.size},
    };
    const vk::DescriptorSet set = g_sets[slot];
    const std::array writes{
        vk::WriteDescriptorSet{
            .dstSet = set,
            .dstBinding = 0,
            .descriptorCount = 1,
            .descriptorType = vk::DescriptorType::eCombinedImageSampler,
            .pImageInfo = &depth,
        },
        vk::WriteDescriptorSet{
            .dstSet = set,
            .dstBinding = 1,
            .descriptorCount = static_cast<u32>(buffers.size()),
            .descriptorType = vk::DescriptorType::eStorageBuffer,
            .pBufferInfo = buffers.data(),
        },
    };
    g_device->device.updateDescriptorSets(writes, {}, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, g_layout, 0, set, {}, dl);
    const Constants constants{g_extent, header.queue_commands,
                              static_cast<u32>(command_bytes / sizeof(u32)),
                              Casters::DepthTerms(header)};
    cmd.pushConstants(g_layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(constants), &constants,
                      dl);
    // The tiles once the frame before has read them, then their readers, then the draws.
    const auto wait = [&](vk::PipelineStageFlags next, vk::AccessFlags reads) {
        const vk::MemoryBarrier barrier{
            .srcAccessMask = vk::AccessFlagBits::eShaderWrite,
            .dstAccessMask = reads,
        };
        cmd.pipelineBarrier(vk::PipelineStageFlagBits::eComputeShader, next, {}, barrier, {}, {},
                            dl);
    };
    constexpr vk::AccessFlags shader =
        vk::AccessFlagBits::eShaderRead | vk::AccessFlagBits::eShaderWrite;
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, spans ? g_farthest_spans : g_farthest, dl);
    cmd.dispatch((g_extent.width + LastTileSize - 1) / LastTileSize,
                 (g_extent.height + LastTileSize - 1) / LastTileSize, 1, dl);
    if (!g_culled) {
        return;
    }
    wait(vk::PipelineStageFlagBits::eComputeShader, shader);
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_cull_few, dl);
    cmd.dispatch((header.queue_commands + GroupLanes - 1) / GroupLanes, 1, 1, dl);
    if (!large.empty()) {
        // A larger command may be left with few draws, which no lane may take for its own.
        wait(vk::PipelineStageFlagBits::eComputeShader, shader);
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_cull, dl);
        cmd.dispatch(std::min(static_cast<u32>(large.size()), MaxGroups), 1, 1, dl);
    }
    // The host writes the slot again for a later frame.
    wait(vk::PipelineStageFlagBits::eAllGraphics | vk::PipelineStageFlagBits::eComputeShader |
             vk::PipelineStageFlagBits::eHost,
         vk::AccessFlagBits::eIndirectCommandRead | vk::AccessFlagBits::eVertexAttributeRead |
             vk::AccessFlagBits::eShaderRead | vk::AccessFlagBits::eHostWrite);
}

} // namespace GrrPort::Grr::Cull
