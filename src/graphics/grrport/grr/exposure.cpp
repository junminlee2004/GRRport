// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <atomic>
#include <cstring>
#include <mutex>
#include <tuple>
#include <utility>
#include <vector>

#include "common/logging/log.h"
#include "graphics/grrport/grr/device.h"
#include "graphics/grrport/grr/exposure.h"
#include "graphics/grrport/grr/shaders/grr_exposure_comp.h"

namespace GrrPort::Grr::Exposure {

namespace {

// A result: the mean and the max luma, the two floats of the game's 1 x 1 target (format 0x1c).
constexpr u64 ResultBytes = 8;

const Device* g_device = nullptr;
Memory* g_memory = nullptr;
vk::Sampler g_sampler;
vk::DescriptorSetLayout g_set_layout;
vk::DescriptorPool g_pool;
vk::DescriptorSet g_set;
vk::PipelineLayout g_layout;
vk::Pipeline g_pipeline;
Buffer g_results;
// Where each slot's result goes in the game's memory, 0 for nowhere, its frame and exposure.
std::vector<std::tuple<u64, u64, float>> g_targets;
// The last measures, by their count.
std::mutex g_measures_mutex;
std::array<Measure, 64> g_measures;
u64 g_measure_count = 0;

} // namespace

bool Create(const Device& device, Memory& memory, u32 slots) {
    g_device = &device;
    g_memory = &memory;
    const auto& dl = device.dispatch;
    g_targets.assign(slots, {});
    g_results = memory.CreateBuffer(slots * ResultBytes, vk::BufferUsageFlagBits::eStorageBuffer,
                                    Placement::Readback);
    // GfxBlit's filter: bilinear, clamped.
    g_sampler = device.device
                    .createSampler(
                        {
                            .magFilter = vk::Filter::eLinear,
                            .minFilter = vk::Filter::eLinear,
                            .addressModeU = vk::SamplerAddressMode::eClampToEdge,
                            .addressModeV = vk::SamplerAddressMode::eClampToEdge,
                            .addressModeW = vk::SamplerAddressMode::eClampToEdge,
                        },
                        nullptr, dl)
                    .value;
    const std::array bindings{
        vk::DescriptorSetLayoutBinding{0, vk::DescriptorType::eCombinedImageSampler, 1,
                                       vk::ShaderStageFlagBits::eCompute},
        vk::DescriptorSetLayoutBinding{1, vk::DescriptorType::eStorageBuffer, 1,
                                       vk::ShaderStageFlagBits::eCompute},
    };
    g_set_layout =
        device.device
            .createDescriptorSetLayout(
                {.bindingCount = static_cast<u32>(bindings.size()), .pBindings = bindings.data()},
                nullptr, dl)
            .value;
    const std::array sizes{
        vk::DescriptorPoolSize{vk::DescriptorType::eCombinedImageSampler, 1},
        vk::DescriptorPoolSize{vk::DescriptorType::eStorageBuffer, 1},
    };
    g_pool = device.device
                 .createDescriptorPool({.maxSets = 1,
                                        .poolSizeCount = static_cast<u32>(sizes.size()),
                                        .pPoolSizes = sizes.data()},
                                       nullptr, dl)
                 .value;
    if (!g_results.mapped || !g_sampler || !g_set_layout || !g_pool) {
        return false;
    }
    const auto [result, sets] = device.device.allocateDescriptorSets(
        {.descriptorPool = g_pool, .descriptorSetCount = 1, .pSetLayouts = &g_set_layout}, dl);
    if (result != vk::Result::eSuccess) {
        return false;
    }
    g_set = sets[0];
    const vk::DescriptorBufferInfo results{g_results.buffer, 0, g_results.size};
    device.device.updateDescriptorSets(
        vk::WriteDescriptorSet{.dstSet = g_set,
                               .dstBinding = 1,
                               .descriptorCount = 1,
                               .descriptorType = vk::DescriptorType::eStorageBuffer,
                               .pBufferInfo = &results},
        {}, dl);
    const vk::PushConstantRange range{
        .stageFlags = vk::ShaderStageFlagBits::eCompute,
        .size = sizeof(u32),
    };
    g_layout = device.device
                   .createPipelineLayout({.setLayoutCount = 1,
                                          .pSetLayouts = &g_set_layout,
                                          .pushConstantRangeCount = 1,
                                          .pPushConstantRanges = &range},
                                         nullptr, dl)
                   .value;
    const vk::ShaderModule module = CreateModule(device, GRR_EXPOSURE_COMP);
    if (!g_layout || !module) {
        return false;
    }
    const BuildNote note{module};
    g_pipeline = device.device
                     .createComputePipeline(device.pipeline_cache,
                                            {
                                                .stage =
                                                    {
                                                        .stage = vk::ShaderStageFlagBits::eCompute,
                                                        .module = module,
                                                        .pName = "main",
                                                    },
                                                .layout = g_layout,
                                            },
                                            nullptr, dl)
                     .value;
    device.device.destroyShaderModule(module, nullptr, dl);
    if (!g_pipeline) {
        LOG_ERROR(Render_Vulkan, "GRRport: no pipeline for the auto exposure; modules {}",
                  BeingBuilt());
        return false;
    }
    return true;
}

void SetSource(vk::ImageView view) {
    const vk::DescriptorImageInfo source{
        .sampler = g_sampler,
        .imageView = view,
        .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
    };
    g_device->device.updateDescriptorSets(
        vk::WriteDescriptorSet{.dstSet = g_set,
                               .dstBinding = 0,
                               .descriptorCount = 1,
                               .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                               .pImageInfo = &source},
        {}, g_device->dispatch);
}

void Record(vk::CommandBuffer cmd, u32 slot, u64 target, u64 frame, float exposure) {
    const auto& dl = g_device->dispatch;
    g_targets[slot] = {target, frame, exposure};
    // After the bloom pass that wrote the source.
    const vk::MemoryBarrier written{
        .srcAccessMask = vk::AccessFlagBits::eColorAttachmentWrite,
        .dstAccessMask = vk::AccessFlagBits::eShaderRead,
    };
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eColorAttachmentOutput,
                        vk::PipelineStageFlagBits::eComputeShader, {}, written, {}, {}, dl);
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_pipeline, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, g_layout, 0, g_set, {}, dl);
    cmd.pushConstants(g_layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(slot), &slot, dl);
    cmd.dispatch(1, 1, 1, dl);
    // The result for the CPU once the frame is done; the source's next writes (the bloom's blurs)
    // after the read.
    const vk::BufferMemoryBarrier result{
        .srcAccessMask = vk::AccessFlagBits::eShaderWrite,
        .dstAccessMask = vk::AccessFlagBits::eHostRead,
        .buffer = g_results.buffer,
        .offset = slot * ResultBytes,
        .size = ResultBytes,
    };
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eComputeShader,
                        vk::PipelineStageFlagBits::eHost |
                            vk::PipelineStageFlagBits::eColorAttachmentOutput,
                        {}, {}, result, {}, dl);
}

void Black(u32 slot, u64 target, u64 frame, float exposure) {
    g_targets[slot] = {target, frame, exposure};
    std::memset(g_results.mapped + slot * ResultBytes, 0, ResultBytes);
}

void Complete(u32 slot) {
    const auto [target, frame, exposure] = std::exchange(g_targets[slot], {});
    if (target == 0) {
        return;
    }
    u64 value;
    std::memcpy(&value, g_results.mapped + slot * ResultBytes, sizeof(value));
    // One aligned store, as the GPU's: the game's render thread may read it meanwhile.
    std::atomic_ref<u64>(*reinterpret_cast<u64*>(target)).store(value, std::memory_order_relaxed);
    // Of the picture over its exposure.
    std::array<float, 2> result;
    std::memcpy(&result, &value, sizeof(value));
    std::scoped_lock lock{g_measures_mutex};
    g_measures[g_measure_count++ % g_measures.size()] = {frame, result[0] * exposure,
                                                         result[1] * exposure};
}

Measure At(u64 frame) {
    std::scoped_lock lock{g_measures_mutex};
    Measure found;
    for (const Measure& measure : g_measures) {
        if (measure.frame <= frame && measure.frame > found.frame) {
            found = measure;
        }
    }
    return found;
}

} // namespace GrrPort::Grr::Exposure
