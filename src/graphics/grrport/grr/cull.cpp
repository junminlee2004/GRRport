// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <span>
#include <vector>

#include "common/alignment.h"
#include "common/logging/log.h"
#include "graphics/grrport/grr/cull.h"
#include "graphics/grrport/grr/device.h"
#include "graphics/grrport/grr/meshes.h"
#include "graphics/grrport/grr/shaders/grr_compact_comp.h"
#include "graphics/grrport/grr/shaders/grr_cull_comp.h"
#include "graphics/grrport/grr/shaders/grr_cull_few_comp.h"
#include "graphics/grrport/grr/shaders/grr_farthest_comp.h"

namespace GrrPort::Grr::Cull {

namespace {

// farthest.glsl's tiles: the first level's size, and the last's.
constexpr u32 TileSize = 8;
constexpr u32 LastTileSize = 64;
// cull.comp's lanes a group.
constexpr u32 GroupLanes = 32;
// The most groups a dispatch may have on any GPU; a frame's further commands draw all they hold.
constexpr u32 MaxGroups = 65535;
// Below this many triangles in a frame, finding the hidden draws costs more than drawing them.
constexpr u64 LeastTriangles = 250'000;
// Fewer commands cost less to walk through than a dispatch.
constexpr u32 LeastCompacted = 32;

const Device* g_device = nullptr;
Memory* g_memory = nullptr;
vk::Sampler g_sampler;
vk::DescriptorSetLayout g_set_layout;
vk::DescriptorPool g_pool;
std::vector<vk::DescriptorSet> g_sets;
vk::PipelineLayout g_layout;
vk::Pipeline g_farthest;
vk::Pipeline g_cull;
vk::Pipeline g_cull_few;
vk::Pipeline g_compact;
u64 g_max_range = 0;
vk::Extent2D g_extent{};
vk::ImageView g_depth;
Buffer g_tiles;
bool g_culled = false;

// farthest.comp reads the extent alone.
struct Constants {
    vk::Extent2D extent;
    u32 commands;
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
    g_farthest = CreatePipeline(GRR_FARTHEST_COMP);
    g_cull = CreatePipeline(GRR_CULL_COMP);
    g_cull_few = CreatePipeline(GRR_CULL_FEW_COMP);
    g_compact = device.draw_indirect_count ? CreatePipeline(GRR_COMPACT_COMP) : vk::Pipeline{};
    return g_farthest && g_cull && g_cull_few;
}

bool CreateTargets(vk::Extent2D extent, vk::ImageView depth) {
    g_extent = extent;
    g_depth = depth;
    const u64 tiles = u64{Common::AlignUp(extent.width, LastTileSize) / TileSize} *
                      (Common::AlignUp(extent.height, LastTileSize) / TileSize);
    // The levels after the first hold a third of its tiles at most.
    g_tiles = g_memory->CreateBuffer(tiles * 2 * sizeof(float),
                                     vk::BufferUsageFlagBits::eStorageBuffer, Placement::Device);
    return static_cast<bool>(g_tiles.buffer);
}

void DestroyTargets() {
    g_memory->Destroy(g_tiles);
}

vk::Buffer Farthest() {
    return g_tiles.buffer;
}

bool FarthestWritten() {
    return g_culled;
}

void Record(vk::CommandBuffer cmd, u32 slot, const Scene::Header& header, vk::Buffer ring,
            u64 offset) {
    const u64 positions = Meshes::SurfacesOffset();
    g_culled = header.queue_triangles >= LeastTriangles && positions <= g_max_range;
    if (!g_culled) {
        return;
    }
    const auto& dl = g_device->dispatch;
    const Scene::Layout& where = header.layout;
    const vk::DescriptorImageInfo depth{
        .sampler = g_sampler,
        .imageView = g_depth,
        .imageLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal,
    };
    const std::array buffers{
        vk::DescriptorBufferInfo{g_tiles.buffer, 0, g_tiles.size},
        vk::DescriptorBufferInfo{Meshes::VertexBuffer(), 0, positions},
        vk::DescriptorBufferInfo{ring, offset + where.draws, header.draws * sizeof(Scene::Draw)},
        vk::DescriptorBufferInfo{ring, offset + where.commands,
                                 header.commands * sizeof(Scene::DrawCommand)},
        vk::DescriptorBufferInfo{ring, offset + where.solid_commands,
                                 header.commands * sizeof(Scene::DrawCommand)},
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
    const Constants constants{g_extent, header.queue_commands};
    cmd.pushConstants(g_layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(constants), &constants,
                      dl);
    // The tiles once the frame before has read them, then their readers, then the draws.
    const auto wait = [&](vk::PipelineStageFlags next, vk::AccessFlags reads,
                          vk::PipelineStageFlags last = vk::PipelineStageFlagBits::eComputeShader) {
        const vk::MemoryBarrier barrier{
            .srcAccessMask = vk::AccessFlagBits::eShaderWrite,
            .dstAccessMask = reads,
        };
        cmd.pipelineBarrier(last, next, {}, barrier, {}, {}, dl);
    };
    constexpr vk::AccessFlags shader =
        vk::AccessFlagBits::eShaderRead | vk::AccessFlagBits::eShaderWrite;
    wait(vk::PipelineStageFlagBits::eComputeShader, shader,
         vk::PipelineStageFlagBits::eComputeShader | vk::PipelineStageFlagBits::eVertexShader);
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_farthest, dl);
    cmd.dispatch((g_extent.width + LastTileSize - 1) / LastTileSize,
                 (g_extent.height + LastTileSize - 1) / LastTileSize, 1, dl);
    wait(vk::PipelineStageFlagBits::eComputeShader, shader);
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_cull_few, dl);
    cmd.dispatch((header.queue_commands + GroupLanes - 1) / GroupLanes, 1, 1, dl);
    // A larger command may be left with few draws, which no lane may take for its own.
    wait(vk::PipelineStageFlagBits::eComputeShader, shader);
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_cull, dl);
    cmd.dispatch(std::min(header.queue_commands, MaxGroups), 1, 1, dl);
    if (g_compact) {
        wait(vk::PipelineStageFlagBits::eComputeShader, shader);
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_compact, dl);
        const auto compact = [&](Scene::CommandRange run) {
            if (Compacted(run) && run.first + run.count <= header.commands) {
                cmd.pushConstants(g_layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(run), &run,
                                  dl);
                cmd.dispatch(1, 1, 1, dl);
            }
        };
        for (const Scene::SolidRun& run : std::span{header.solids}.first(header.solid_runs)) {
            if (run.main) {
                compact(run.range);
            }
        }
        compact(header.stand_ins);
    }
    // The host writes the slot again for a later frame.
    wait(vk::PipelineStageFlagBits::eAllGraphics | vk::PipelineStageFlagBits::eHost,
         vk::AccessFlagBits::eIndirectCommandRead | vk::AccessFlagBits::eVertexAttributeRead |
             vk::AccessFlagBits::eShaderRead | vk::AccessFlagBits::eHostWrite);
}

bool Compacted(Scene::CommandRange run) {
    return g_culled && g_compact && run.count >= LeastCompacted;
}

} // namespace GrrPort::Grr::Cull
