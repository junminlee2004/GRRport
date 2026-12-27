// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <span>

#include "common/logging/log.h"
#include "graphics/grrport/grr/device.h"
#include "graphics/grrport/grr/dof.h"
#include "graphics/grrport/grr/shaders/grr_composite_vert.h"
#include "graphics/grrport/grr/shaders/grr_dof_across_frag.h"
#include "graphics/grrport/grr/shaders/grr_dof_apply_frag.h"
#include "graphics/grrport/grr/shaders/grr_dof_blur_frag.h"
#include "graphics/grrport/grr/shaders/grr_dof_coc_frag.h"
#include "graphics/grrport/grr/shaders/grr_dof_down_frag.h"
#include "graphics/grrport/grr/shaders/grr_dof_vert.h"

namespace GrrPort::Grr::Dof {

namespace {

// The circle of confusion, and the colour weighted by it down to the blur's width, then to its
// width and height (Scene::BlurHeight), and the blur's other target.
constexpr vk::Format CocFormat = vk::Format::eR16Sfloat;
constexpr vk::Format ColourFormat = vk::Format::eR16G16B16A16Sfloat;

// dof.frag's and dof.vert's push constants.
struct Constants {
    std::array<float, 4> z_column;
    std::array<float, 4> w_column;
    std::array<float, 4> focus;
    std::array<float, 4> step_size;
    std::array<float, 4> span;
};
static_assert(sizeof(Constants) <= 128);
constexpr vk::ShaderStageFlags ConstantStages =
    vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment;
// The tiles dof.vert draws: the last level's of farthest.glsl.
constexpr u32 TileSize = 64;

// What each pass reads at bindings 0 and 1.
enum SetIndex : u32 {
    SetCoc,
    SetAcross,
    SetDown,
    SetBlurAcross,
    SetBlurDown,
    SetApply,
    // SetAcross with the scene's other image.
    SetAcrossTurned,
    SetCount,
};

const Device* g_device = nullptr;
Memory* g_memory = nullptr;
vk::RenderPass g_coc_pass;
vk::RenderPass g_colour_pass;
vk::Sampler g_point;
vk::Sampler g_linear;
vk::DescriptorSetLayout g_set_layout;
vk::DescriptorPool g_pool;
std::array<vk::DescriptorSet, SetCount> g_sets{};
vk::PipelineLayout g_layout;
vk::Pipeline g_coc;
vk::Pipeline g_across;
vk::Pipeline g_down;
vk::Pipeline g_blur;
vk::Pipeline g_apply;
vk::Extent2D g_extent{};
Image g_coc_target;
Image g_across_target;
Image g_quarter;
Image g_blurred;
std::array<vk::Framebuffer, 4> g_framebuffers{};

// As Ssao's: a pass that writes one target, 0 where nothing draws, for the later passes' shaders.
vk::RenderPass CreatePass(vk::Format format) {
    const vk::AttachmentDescription attachment{
        .format = format,
        .samples = vk::SampleCountFlagBits::e1,
        .loadOp = vk::AttachmentLoadOp::eClear,
        .storeOp = vk::AttachmentStoreOp::eStore,
        .stencilLoadOp = vk::AttachmentLoadOp::eDontCare,
        .stencilStoreOp = vk::AttachmentStoreOp::eDontCare,
        .initialLayout = vk::ImageLayout::eUndefined,
        .finalLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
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
    const std::array dependencies{
        vk::SubpassDependency{
            .srcSubpass = VK_SUBPASS_EXTERNAL,
            .dstSubpass = 0,
            .srcStageMask = vk::PipelineStageFlagBits::eColorAttachmentOutput |
                            vk::PipelineStageFlagBits::eFragmentShader,
            .dstStageMask = vk::PipelineStageFlagBits::eColorAttachmentOutput,
            .srcAccessMask = vk::AccessFlagBits::eColorAttachmentWrite,
            .dstAccessMask = vk::AccessFlagBits::eColorAttachmentWrite,
        },
        vk::SubpassDependency{
            .srcSubpass = 0,
            .dstSubpass = VK_SUBPASS_EXTERNAL,
            .srcStageMask = vk::PipelineStageFlagBits::eColorAttachmentOutput,
            .dstStageMask = vk::PipelineStageFlagBits::eFragmentShader,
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

// apply: over the scene behind the triangle's depth, blended; else dof.vert's tiles.
vk::Pipeline CreatePipeline(std::span<const u32> fragment_code, vk::RenderPass pass, bool apply) {
    const auto& d = *g_device;
    const auto& dl = d.dispatch;
    const vk::ShaderModule vertex =
        apply ? CreateModule(d, GRR_COMPOSITE_VERT) : CreateModule(d, GRR_DOF_VERT);
    const vk::ShaderModule fragment = CreateModule(d, fragment_code);
    const BuildNote note{vertex, fragment};
    const std::array stages{
        vk::PipelineShaderStageCreateInfo{
            .stage = vk::ShaderStageFlagBits::eVertex, .module = vertex, .pName = "main"},
        vk::PipelineShaderStageCreateInfo{
            .stage = vk::ShaderStageFlagBits::eFragment, .module = fragment, .pName = "main"},
    };
    const vk::PipelineVertexInputStateCreateInfo vertex_input{};
    const vk::PipelineInputAssemblyStateCreateInfo assembly{
        .topology =
            apply ? vk::PrimitiveTopology::eTriangleList : vk::PrimitiveTopology::eTriangleStrip};
    const vk::PipelineViewportStateCreateInfo viewport{.viewportCount = 1, .scissorCount = 1};
    const vk::PipelineRasterizationStateCreateInfo raster{
        .polygonMode = vk::PolygonMode::eFill,
        .cullMode = vk::CullModeFlagBits::eNone,
        .lineWidth = 1.0f,
    };
    const vk::PipelineMultisampleStateCreateInfo multisample{.rasterizationSamples =
                                                                 vk::SampleCountFlagBits::e1};
    const vk::PipelineDepthStencilStateCreateInfo depth{
        .depthTestEnable = apply,
        .depthCompareOp = vk::CompareOp::eLessOrEqual,
    };
    // The blend back (FUN_00650080): One, SrcAlpha on the colour, the scene's alpha kept.
    const vk::PipelineColorBlendAttachmentState attachment{
        .blendEnable = apply,
        .srcColorBlendFactor = vk::BlendFactor::eOne,
        .dstColorBlendFactor = vk::BlendFactor::eSrcAlpha,
        .colorBlendOp = vk::BlendOp::eAdd,
        .srcAlphaBlendFactor = vk::BlendFactor::eZero,
        .dstAlphaBlendFactor = vk::BlendFactor::eOne,
        .alphaBlendOp = vk::BlendOp::eAdd,
        .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                          vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA,
    };
    const vk::PipelineColorBlendStateCreateInfo blend_state{.attachmentCount = 1,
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
                                            .pColorBlendState = &blend_state,
                                            .pDynamicState = &dynamic_state,
                                            .layout = g_layout,
                                            .renderPass = pass,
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

void WriteSet(SetIndex set, vk::ImageView first, vk::ImageLayout first_layout, vk::ImageView second,
              vk::ImageLayout second_layout, vk::Sampler second_sampler) {
    const std::array infos{
        vk::DescriptorImageInfo{
            .sampler = g_point, .imageView = first, .imageLayout = first_layout},
        vk::DescriptorImageInfo{
            .sampler = second_sampler, .imageView = second, .imageLayout = second_layout},
    };
    const std::array writes{
        vk::WriteDescriptorSet{.dstSet = g_sets[set],
                               .dstBinding = 0,
                               .descriptorCount = 1,
                               .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                               .pImageInfo = &infos[0]},
        vk::WriteDescriptorSet{.dstSet = g_sets[set],
                               .dstBinding = 1,
                               .descriptorCount = 1,
                               .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                               .pImageInfo = &infos[1]},
    };
    g_device->device.updateDescriptorSets(writes, {}, g_device->dispatch);
}

vk::Framebuffer CreateFramebuffer(vk::RenderPass pass, const Image& image, vk::Extent2D size) {
    return g_device->device
        .createFramebuffer(
            {
                .renderPass = pass,
                .attachmentCount = 1,
                .pAttachments = &image.view,
                .width = size.width,
                .height = size.height,
                .layers = 1,
            },
            nullptr, g_device->dispatch)
        .value;
}

vk::Extent2D QuarterExtent() {
    return {std::max(Scene::BlurHeight * g_extent.width / g_extent.height, 1u), Scene::BlurHeight};
}

vk::Extent2D AcrossExtent() {
    return {QuarterExtent().width, g_extent.height};
}

// The constants of the frame: the matrix as Ssao's (the game's pixels to NDC, then the inverse
// projection), the focus distance and 1 / the range, 1 / the target's size, and the scene's
// texels each pixel of the quarter targets covers across and down.
Constants FrameConstants(const Scene::Header& header) {
    const float w = static_cast<float>(g_extent.width);
    const float h = static_cast<float>(g_extent.height);
    const std::array<std::array<float, 4>, 4> to_ndc{{
        {2.0f / w, 0.0f, 0.0f, 0.0f},
        {0.0f, -2.0f / h, 0.0f, 0.0f},
        {0.0f, 0.0f, 2.0f, 0.0f},
        {-1.0f, 1.0f, -1.0f, 1.0f},
    }};
    std::array<std::array<float, 4>, 4> m{};
    for (u32 r = 0; r < 4; r++) {
        for (u32 c = 0; c < 4; c++) {
            for (u32 k = 0; k < 4; k++) {
                m[r][c] += to_ndc[r][k] * header.inverse_projection[k * 4 + c];
            }
        }
    }
    return {
        .z_column = {m[0][2], m[1][2], m[2][2], m[3][2]},
        .w_column = {m[0][3], m[1][3], m[2][3], m[3][3]},
        .focus = {header.dof_focus, header.dof_inverse_range, 0.0f, 0.0f},
        .step_size = {0.0f, 0.0f, 1.0f / w, 1.0f / h},
        .span = {w / QuarterExtent().width, h / QuarterExtent().height, w, h},
    };
}

// The depth of a view distance a hundredth under the focus, for the depths' rounding; 0 when the
// matrix gives none.
float DepthBeforeFocus(const Constants& constants) {
    const auto& z = constants.z_column;
    const auto& w = constants.w_column;
    const double distance = 0.99 * constants.focus[0];
    const double depth = (-distance * w[3] - z[3]) / (z[2] + distance * w[2]);
    const bool flat = z[0] == 0.0f && z[1] == 0.0f && w[0] == 0.0f && w[1] == 0.0f;
    return flat && distance > 0.0 && depth > 0.0 && depth < 1.0 ? static_cast<float>(depth) : 0.0f;
}

} // namespace

bool Create(const Device& device, Memory& memory, vk::RenderPass overlay_pass) {
    g_device = &device;
    g_memory = &memory;
    const auto& dl = device.dispatch;
    g_coc_pass = CreatePass(CocFormat);
    g_colour_pass = CreatePass(ColourFormat);
    const auto sampler = [&](vk::Filter filter, vk::SamplerAddressMode past) {
        return device.device
            .createSampler(
                {
                    .magFilter = filter,
                    .minFilter = filter,
                    .mipmapMode = vk::SamplerMipmapMode::eNearest,
                    .addressModeU = past,
                    .addressModeV = past,
                    .addressModeW = past,
                    .borderColor = vk::BorderColor::eFloatTransparentBlack,
                },
                nullptr, dl)
            .value;
    };
    g_point = sampler(vk::Filter::eNearest, vk::SamplerAddressMode::eClampToBorder);
    g_linear = sampler(vk::Filter::eLinear, vk::SamplerAddressMode::eClampToEdge);
    const std::array bindings{
        vk::DescriptorSetLayoutBinding{0, vk::DescriptorType::eCombinedImageSampler, 1,
                                       vk::ShaderStageFlagBits::eFragment},
        vk::DescriptorSetLayoutBinding{1, vk::DescriptorType::eCombinedImageSampler, 1,
                                       vk::ShaderStageFlagBits::eFragment},
        vk::DescriptorSetLayoutBinding{2, vk::DescriptorType::eStorageBuffer, 1,
                                       vk::ShaderStageFlagBits::eVertex},
    };
    g_set_layout =
        device.device
            .createDescriptorSetLayout(
                {.bindingCount = static_cast<u32>(bindings.size()), .pBindings = bindings.data()},
                nullptr, dl)
            .value;
    const std::array sizes{
        vk::DescriptorPoolSize{vk::DescriptorType::eCombinedImageSampler, 2 * SetCount},
        vk::DescriptorPoolSize{vk::DescriptorType::eStorageBuffer, SetCount},
    };
    g_pool = device.device
                 .createDescriptorPool({.maxSets = SetCount,
                                        .poolSizeCount = static_cast<u32>(sizes.size()),
                                        .pPoolSizes = sizes.data()},
                                       nullptr, dl)
                 .value;
    if (!g_coc_pass || !g_colour_pass || !g_point || !g_linear || !g_set_layout || !g_pool) {
        return false;
    }
    std::array<vk::DescriptorSetLayout, SetCount> layouts;
    layouts.fill(g_set_layout);
    const auto [result, sets] = device.device.allocateDescriptorSets(
        {.descriptorPool = g_pool, .descriptorSetCount = SetCount, .pSetLayouts = layouts.data()},
        dl);
    if (result != vk::Result::eSuccess) {
        return false;
    }
    std::ranges::copy(sets, g_sets.begin());
    const vk::PushConstantRange range{
        .stageFlags = ConstantStages,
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
    g_coc = CreatePipeline(GRR_DOF_COC_FRAG, g_coc_pass, false);
    g_across = CreatePipeline(GRR_DOF_ACROSS_FRAG, g_colour_pass, false);
    g_down = CreatePipeline(GRR_DOF_DOWN_FRAG, g_colour_pass, false);
    g_blur = CreatePipeline(GRR_DOF_BLUR_FRAG, g_colour_pass, false);
    g_apply = CreatePipeline(GRR_DOF_APPLY_FRAG, overlay_pass, true);
    if (!g_coc || !g_across || !g_down || !g_blur || !g_apply) {
        LOG_ERROR(Render_Vulkan, "GRRport: no pipelines for the depth of field");
        return false;
    }
    return true;
}

bool CreateTargets(vk::Extent2D extent, vk::ImageView depth,
                   const std::array<vk::ImageView, 2>& colours, vk::Buffer farthest) {
    g_extent = extent;
    const auto usage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled;
    const auto aspect = vk::ImageAspectFlagBits::eColor;
    g_coc_target = g_memory->CreateImage(CocFormat, extent, usage, aspect);
    g_across_target = g_memory->CreateImage(ColourFormat, AcrossExtent(), usage, aspect);
    g_quarter = g_memory->CreateImage(ColourFormat, QuarterExtent(), usage, aspect);
    g_blurred = g_memory->CreateImage(ColourFormat, QuarterExtent(), usage, aspect);
    if (!g_coc_target.image || !g_across_target.image || !g_quarter.image || !g_blurred.image) {
        return false;
    }
    g_framebuffers = {
        CreateFramebuffer(g_coc_pass, g_coc_target, extent),
        CreateFramebuffer(g_colour_pass, g_across_target, AcrossExtent()),
        CreateFramebuffer(g_colour_pass, g_quarter, QuarterExtent()),
        CreateFramebuffer(g_colour_pass, g_blurred, QuarterExtent()),
    };
    for (const vk::Framebuffer framebuffer : g_framebuffers) {
        if (!framebuffer) {
            return false;
        }
    }
    const auto read = vk::ImageLayout::eShaderReadOnlyOptimal;
    const auto depth_read = vk::ImageLayout::eDepthStencilReadOnlyOptimal;
    WriteSet(SetCoc, depth, depth_read, depth, depth_read, g_point);
    WriteSet(SetAcross, colours[0], read, g_coc_target.view, read, g_point);
    WriteSet(SetAcrossTurned, colours[1], read, g_coc_target.view, read, g_point);
    WriteSet(SetDown, g_across_target.view, read, g_across_target.view, read, g_point);
    WriteSet(SetBlurAcross, g_quarter.view, read, g_quarter.view, read, g_point);
    WriteSet(SetBlurDown, g_blurred.view, read, g_blurred.view, read, g_point);
    WriteSet(SetApply, g_coc_target.view, read, g_quarter.view, read, g_linear);
    const vk::DescriptorBufferInfo tiles{farthest, 0, vk::WholeSize};
    for (const vk::DescriptorSet set : g_sets) {
        g_device->device.updateDescriptorSets(
            vk::WriteDescriptorSet{.dstSet = set,
                                   .dstBinding = 2,
                                   .descriptorCount = 1,
                                   .descriptorType = vk::DescriptorType::eStorageBuffer,
                                   .pBufferInfo = &tiles},
            {}, g_device->dispatch);
    }
    return true;
}

void DestroyTargets() {
    for (vk::Framebuffer& framebuffer : g_framebuffers) {
        g_device->device.destroyFramebuffer(framebuffer, nullptr, g_device->dispatch);
        framebuffer = vk::Framebuffer{};
    }
    g_memory->Destroy(g_coc_target);
    g_memory->Destroy(g_across_target);
    g_memory->Destroy(g_quarter);
    g_memory->Destroy(g_blurred);
}

void Record(vk::CommandBuffer cmd, const Scene::Header& header, bool farthest_written, u32 turn) {
    if (header.dof == 0 || !g_coc_target.image) {
        return;
    }
    const auto& dl = g_device->dispatch;
    Constants constants = FrameConstants(header);
    // A blur reaches 3 quarter pixels past its own, which a tile holds up to a scene of 4320 lines.
    constants.focus[2] =
        farthest_written && constants.span[1] <= 16.0f ? DepthBeforeFocus(constants) : -1.0f;
    const vk::ClearValue clear{vk::ClearColorValue{std::array<float, 4>{}}};
    const u32 tiles = ((g_extent.width + TileSize - 1) / TileSize) *
                      ((g_extent.height + TileSize - 1) / TileSize);
    const auto pass = [&](vk::RenderPass render_pass, u32 target, vk::Extent2D size,
                          vk::Pipeline pipeline, SetIndex set) {
        cmd.beginRenderPass(
            {
                .renderPass = render_pass,
                .framebuffer = g_framebuffers[target],
                .renderArea = {.extent = size},
                .clearValueCount = 1,
                .pClearValues = &clear,
            },
            vk::SubpassContents::eInline, dl);
        cmd.setViewport(0,
                        vk::Viewport{.width = static_cast<float>(size.width),
                                     .height = static_cast<float>(size.height),
                                     .maxDepth = 1.0f},
                        dl);
        cmd.setScissor(0, vk::Rect2D{.extent = size}, dl);
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline, dl);
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, g_layout, 0, g_sets[set], {}, dl);
        cmd.pushConstants(g_layout, ConstantStages, 0, sizeof(constants), &constants, dl);
        cmd.draw(4, tiles, 0, 0, dl);
        cmd.endRenderPass(dl);
    };
    pass(g_coc_pass, 0, g_extent, g_coc, SetCoc);
    pass(g_colour_pass, 1, AcrossExtent(), g_across, turn == 0 ? SetAcross : SetAcrossTurned);
    pass(g_colour_pass, 2, QuarterExtent(), g_down, SetDown);
    const float across = 1.0f / QuarterExtent().width;
    const float down = 1.0f / QuarterExtent().height;
    constants.step_size = {across, 0.0f, across, down};
    pass(g_colour_pass, 3, QuarterExtent(), g_blur, SetBlurAcross);
    constants.step_size = {0.0f, down, across, down};
    pass(g_colour_pass, 2, QuarterExtent(), g_blur, SetBlurDown);
}

void RecordApply(vk::CommandBuffer cmd, const Scene::Header& header) {
    if (header.dof == 0 || !g_coc_target.image) {
        return;
    }
    const auto& dl = g_device->dispatch;
    const Constants constants = FrameConstants(header);
    // What is nearer than the focus stays as it is, so the depth test leaves it out.
    const float nearest = DepthBeforeFocus(constants);
    cmd.setViewport(0,
                    vk::Viewport{.width = static_cast<float>(g_extent.width),
                                 .height = static_cast<float>(g_extent.height),
                                 .minDepth = nearest,
                                 .maxDepth = nearest},
                    dl);
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, g_apply, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, g_layout, 0, g_sets[SetApply], {}, dl);
    cmd.pushConstants(g_layout, ConstantStages, 0, sizeof(constants), &constants, dl);
    cmd.draw(3, 1, 0, 0, dl);
}

} // namespace GrrPort::Grr::Dof
