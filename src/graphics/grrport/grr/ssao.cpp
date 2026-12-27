// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <cmath>
#include <span>

#include "common/logging/log.h"
#include "graphics/grrport/grr/device.h"
#include "graphics/grrport/grr/shaders/grr_composite_vert.h"
#include "graphics/grrport/grr/shaders/grr_ssao_blur_apply_frag.h"
#include "graphics/grrport/grr/shaders/grr_ssao_blur_frag.h"
#include "graphics/grrport/grr/shaders/grr_ssao_csz_frag.h"
#include "graphics/grrport/grr/shaders/grr_ssao_gen_frag.h"
#include "graphics/grrport/grr/shaders/grr_ssao_half_apply_frag.h"
#include "graphics/grrport/grr/shaders/grr_ssao_half_blur_frag.h"
#include "graphics/grrport/grr/shaders/grr_ssao_half_csz_frag.h"
#include "graphics/grrport/grr/shaders/grr_ssao_half_gen_frag.h"
#include "graphics/grrport/grr/shaders/grr_ssao_minify_frag.h"
#include "graphics/grrport/grr/ssao.h"

namespace GrrPort::Grr::Ssao {

namespace {

// The game's targets (FUN_00652360): the camera-space depth in 4 levels, the first of which the
// scene's own depth stands for, and the occlusion with its depth key in two 8-bit halves, twice for
// the blur's turns.
constexpr vk::Format DepthFormat = vk::Format::eR32Sfloat;
constexpr vk::Format OcclusionFormat = vk::Format::eR8G8B8A8Unorm;
// The occlusion at half the size, its key a float.
constexpr vk::Format HalfOcclusionFormat = vk::Format::eR16G16Sfloat;
constexpr u32 Levels = 4;
// The depth key's scale (GenCSZ's constant 24): z over a far of -500. The samples' radius cap, in
// pixels of the game's 1080 lines.
constexpr float KeyScale = -0.002f;
constexpr float RadiusCap = 64.0f;
// More than the key's two 8-bit halves lose of it.
constexpr float KeySlack = 1.0f / 128.0f;

// ssao.glsl's push constants.
struct Constants {
    std::array<float, 4> depth_terms;
    std::array<float, 4> proj_info;
    std::array<float, 4> sample_terms;
    std::array<float, 4> scale;
    std::array<float, 4> pass_terms;
    std::array<float, 2> texel;
};
static_assert(sizeof(Constants) <= 128);

// The sets each pass reads: the scene's depth and the two levels after it, each of which the next
// minifies; every level after it; each occlusion target.
enum SetIndex : u32 {
    SetDepth,
    SetLevel1,
    SetLevel2,
    SetLevels,
    SetOcclusion0,
    SetOcclusion1,
    SetCount,
};

const Device* g_device = nullptr;
Memory* g_memory = nullptr;
vk::RenderPass g_depth_pass;
vk::RenderPass g_whole_depth_pass;
vk::RenderPass g_occlusion_pass;
vk::RenderPass g_half_occlusion_pass;
vk::RenderPass g_scene_pass;
vk::Sampler g_sampler;
vk::Sampler g_depth_sampler;
vk::Sampler g_edge_sampler;
vk::DescriptorSetLayout g_set_layout;
vk::DescriptorPool g_pool;
std::array<vk::DescriptorSet, SetCount> g_sets{};
vk::PipelineLayout g_layout;
// At the scene's size, and at half of it.
std::array<vk::Pipeline, 2> g_create;
vk::Pipeline g_minify;
std::array<vk::Pipeline, 2> g_generate;
std::array<vk::Pipeline, 2> g_blur;
std::array<vk::Pipeline, 2> g_apply;
vk::Extent2D g_extent{};
// Whether the targets are those of half the size.
bool g_half = false;
Image g_depth;
std::array<vk::ImageView, Levels - 1> g_level_views{};
std::array<vk::Framebuffer, Levels - 1> g_level_framebuffers{};
std::array<Image, 2> g_occlusion{};
std::array<vk::Framebuffer, 2> g_occlusion_framebuffers{};

// A pass that writes every pixel of one target, once the earlier passes' reads and writes of the
// SSAO targets are done, for the later passes' shaders to read.
vk::RenderPass CreatePass(vk::Format format, vk::AttachmentLoadOp load) {
    const vk::AttachmentDescription attachment{
        .format = format,
        .samples = vk::SampleCountFlagBits::e1,
        .loadOp = load,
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

vk::Pipeline CreatePipeline(std::span<const u32> fragment_code, vk::RenderPass pass,
                            bool multiply) {
    const auto& d = *g_device;
    const auto& dl = d.dispatch;
    const vk::ShaderModule vertex = CreateModule(d, GRR_COMPOSITE_VERT);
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
    // Apply's blend (FUN_006534c0): the scene's colour times the source's, its alpha kept.
    const vk::PipelineColorBlendAttachmentState attachment{
        .blendEnable = multiply,
        .srcColorBlendFactor = vk::BlendFactor::eDstColor,
        .dstColorBlendFactor = vk::BlendFactor::eZero,
        .colorBlendOp = vk::BlendOp::eAdd,
        .srcAlphaBlendFactor = vk::BlendFactor::eZero,
        .dstAlphaBlendFactor = vk::BlendFactor::eOne,
        .alphaBlendOp = vk::BlendOp::eAdd,
        .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                          vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA,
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

void WriteSet(SetIndex set, vk::ImageView view, vk::ImageLayout layout) {
    const bool to_edge = g_half && (set == SetOcclusion0 || set == SetOcclusion1);
    const vk::DescriptorImageInfo info{.sampler = set == SetDepth ? g_depth_sampler
                                                  : to_edge       ? g_edge_sampler
                                                                  : g_sampler,
                                       .imageView = view,
                                       .imageLayout = layout};
    g_device->device.updateDescriptorSets(
        vk::WriteDescriptorSet{
            .dstSet = g_sets[set],
            .dstBinding = 0,
            .descriptorCount = 1,
            .descriptorType = vk::DescriptorType::eCombinedImageSampler,
            .pImageInfo = &info,
        },
        {}, g_device->dispatch);
}

vk::Framebuffer CreateFramebuffer(vk::RenderPass pass, vk::ImageView view, vk::Extent2D size) {
    return g_device->device
        .createFramebuffer(
            {
                .renderPass = pass,
                .attachmentCount = 1,
                .pAttachments = &view,
                .width = size.width,
                .height = size.height,
                .layers = 1,
            },
            nullptr, g_device->dispatch)
        .value;
}

vk::Extent2D LevelExtent(u32 level) {
    return {std::max(g_extent.width >> level, 1u), std::max(g_extent.height >> level, 1u)};
}

// The size of a level's target: every level halves the one above, as at the game's 1920 x 1080, so
// that one scale takes a pixel into each. What LevelExtent leaves of it stays 0, past the image.
vk::Extent2D LevelTarget(u32 level) {
    constexpr u32 Last = 1u << (Levels - 1);
    return {(g_extent.width + Last - 1) / Last * Last >> level,
            (g_extent.height + Last - 1) / Last * Last >> level};
}

// The occlusion's targets.
vk::Extent2D OcclusionExtent() {
    return LevelExtent(g_half ? 1 : 0);
}

// How far down GenCSZ reads the levels after the first, by its outermost sample at the radius cap.
u32 LastLevel() {
    const float farthest = RadiusCap * static_cast<float>(g_extent.height) /
                           static_cast<float>(Scene::ScreenHeight) * (10.5f / 11.0f);
    u32 level = 1;
    while (level < Levels - 1 && farthest >= static_cast<float>(16u << level)) {
        level++;
    }
    return level;
}

// The passes' shared constants for the frame: the matrix from the target's pixels and [0, 1]
// depth to view space is the game's pixels to NDC (FUN_005fddd0: (2 x / W - 1, 1 - 2 y / H, 2 d -
// 1)) times the inverse projection, rows first.
Constants FrameConstants(const Scene::Header& header) {
    const float w = static_cast<float>(g_extent.width);
    const float h = static_cast<float>(g_extent.height);
    // The scene's pixels to one of the targets' along an axis; at half the size the middle of one
    // stands for that of the first of its pixels, a quarter of it before.
    const float step = g_half ? 2.0f : 1.0f;
    const float back = g_half ? 0.5f : 0.0f;
    const std::array<std::array<float, 4>, 4> to_ndc{{
        {2.0f * step / w, 0.0f, 0.0f, 0.0f},
        {0.0f, -2.0f * step / h, 0.0f, 0.0f},
        {0.0f, 0.0f, 2.0f, 0.0f},
        {-1.0f - 2.0f * back / w, 1.0f + 2.0f * back / h, -1.0f, 1.0f},
    }};
    std::array<std::array<float, 4>, 4> m{};
    for (u32 r = 0; r < 4; r++) {
        for (u32 c = 0; c < 4; c++) {
            for (u32 k = 0; k < 4; k++) {
                m[r][c] += to_ndc[r][k] * header.inverse_projection[k * 4 + c];
            }
        }
    }
    const float radius = header.ssao_radius;
    // GenCSZ multiplies eleven of these, at least the part past 1 each, which a float must hold;
    // the game's radius is 1.
    const float divisor = 1.0f + std::max(0.01f / (radius * radius), 0.001f);
    // Under any perspective z is m[3][2], -1, over a line in the depth: m[2][2] is 0.
    return {
        .depth_terms = {step / static_cast<float>(LevelTarget(0).width),
                        step / static_cast<float>(LevelTarget(0).height), m[2][3] / m[3][2],
                        m[3][3] / m[3][2]},
        .proj_info = {-m[0][0] / radius, -m[1][1] / radius, -m[3][0] / radius, -m[3][1] / radius},
        .sample_terms = {header.ssao_bias / radius, divisor, 1.0f / radius, 0.0f},
        .scale = {h * header.projection_y * 0.5f * radius / step, KeyScale,
                  RadiusCap * h / static_cast<float>(Scene::ScreenHeight) / step, 0.0f},
        .texel = {1.0f / static_cast<float>(OcclusionExtent().width),
                  1.0f / static_cast<float>(OcclusionExtent().height)},
    };
}

// A pass leaves out what lies past the fog's end by more than the later blurs' taps can tell.
float Limit(const Scene::Header& header, u32 later) {
    return header.fog_covers * -KeyScale + KeySlack +
           static_cast<float>(later) * (1.0f / header.ssao_edge + KeySlack);
}

Constants ApplyConstants(const Scene::Header& header) {
    Constants constants = FrameConstants(header);
    constants.pass_terms = {header.ssao_strength, header.ssao_offset,
                            1.0f / (header.ssao_offset + 1.0f), header.ssao_edge};
    constants.scale[3] = Limit(header, 0);
    return constants;
}

// The occlusion that is applied: an odd number of blurs leaves it in the second target.
SetIndex LastOcclusion() {
    return g_half ? SetOcclusion0 : SetOcclusion1;
}

// Draws a pipeline over size inside a render pass.
void Draw(vk::CommandBuffer cmd, const Constants& constants, vk::Extent2D size,
          vk::Pipeline pipeline, SetIndex set) {
    const auto& dl = g_device->dispatch;
    cmd.setViewport(0,
                    vk::Viewport{.width = static_cast<float>(size.width),
                                 .height = static_cast<float>(size.height),
                                 .maxDepth = 1.0f},
                    dl);
    cmd.setScissor(0, vk::Rect2D{.extent = size}, dl);
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, g_layout, 0, g_sets[set], {}, dl);
    cmd.pushConstants(g_layout, vk::ShaderStageFlagBits::eFragment, 0, sizeof(constants),
                      &constants, dl);
    cmd.draw(3, 1, 0, 0, dl);
}

} // namespace

bool Create(const Device& device, Memory& memory, vk::RenderPass scene_pass) {
    g_device = &device;
    g_memory = &memory;
    g_scene_pass = scene_pass;
    const auto& dl = device.dispatch;
    g_depth_pass = CreatePass(DepthFormat, vk::AttachmentLoadOp::eClear);
    g_whole_depth_pass = CreatePass(DepthFormat, vk::AttachmentLoadOp::eDontCare);
    g_occlusion_pass = CreatePass(OcclusionFormat, vk::AttachmentLoadOp::eDontCare);
    g_half_occlusion_pass = CreatePass(HalfOcclusionFormat, vk::AttachmentLoadOp::eDontCare);
    vk::SamplerCreateInfo sampler{
        .magFilter = vk::Filter::eNearest,
        .minFilter = vk::Filter::eNearest,
        .mipmapMode = vk::SamplerMipmapMode::eNearest,
        .addressModeU = vk::SamplerAddressMode::eClampToBorder,
        .addressModeV = vk::SamplerAddressMode::eClampToBorder,
        .addressModeW = vk::SamplerAddressMode::eClampToBorder,
        .maxLod = VK_LOD_CLAMP_NONE,
        .borderColor = vk::BorderColor::eFloatTransparentBlack,
    };
    g_sampler = device.device.createSampler(sampler, nullptr, dl).value;
    // Past the scene's depth lies the far plane.
    sampler.borderColor = vk::BorderColor::eFloatOpaqueWhite;
    g_depth_sampler = device.device.createSampler(sampler, nullptr, dl).value;
    sampler.addressModeU = vk::SamplerAddressMode::eClampToEdge;
    sampler.addressModeV = vk::SamplerAddressMode::eClampToEdge;
    g_edge_sampler = device.device.createSampler(sampler, nullptr, dl).value;
    const vk::DescriptorSetLayoutBinding binding{
        .binding = 0,
        .descriptorType = vk::DescriptorType::eCombinedImageSampler,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eFragment,
    };
    g_set_layout =
        device.device
            .createDescriptorSetLayout({.bindingCount = 1, .pBindings = &binding}, nullptr, dl)
            .value;
    const vk::DescriptorPoolSize size{vk::DescriptorType::eCombinedImageSampler, SetCount};
    g_pool = device.device
                 .createDescriptorPool(
                     {.maxSets = SetCount, .poolSizeCount = 1, .pPoolSizes = &size}, nullptr, dl)
                 .value;
    if (!g_depth_pass || !g_whole_depth_pass || !g_occlusion_pass || !g_half_occlusion_pass ||
        !g_sampler || !g_depth_sampler || !g_edge_sampler || !g_set_layout || !g_pool) {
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
    const vk::PushConstantRange range = PushRange();
    g_layout = device.device
                   .createPipelineLayout({.setLayoutCount = 2,
                                          .pSetLayouts = layouts.data(),
                                          .pushConstantRangeCount = 1,
                                          .pPushConstantRanges = &range},
                                         nullptr, dl)
                   .value;
    if (!g_layout) {
        return false;
    }
    g_create = {CreatePipeline(GRR_SSAO_CSZ_FRAG, g_depth_pass, false),
                CreatePipeline(GRR_SSAO_HALF_CSZ_FRAG, g_depth_pass, false)};
    g_minify = CreatePipeline(GRR_SSAO_MINIFY_FRAG, g_depth_pass, false);
    g_generate = {CreatePipeline(GRR_SSAO_GEN_FRAG, g_occlusion_pass, false),
                  CreatePipeline(GRR_SSAO_HALF_GEN_FRAG, g_half_occlusion_pass, false)};
    g_blur = {CreatePipeline(GRR_SSAO_BLUR_FRAG, g_occlusion_pass, false),
              CreatePipeline(GRR_SSAO_HALF_BLUR_FRAG, g_half_occlusion_pass, false)};
    g_apply = {CreatePipeline(GRR_SSAO_BLUR_APPLY_FRAG, g_scene_pass, true),
               CreatePipeline(GRR_SSAO_HALF_APPLY_FRAG, g_scene_pass, true)};
    const auto made = [](const std::array<vk::Pipeline, 2>& two) { return two[0] && two[1]; };
    if (!made(g_create) || !g_minify || !made(g_generate) || !made(g_blur) || !made(g_apply)) {
        LOG_ERROR(Render_Vulkan, "GRRport: no pipelines for SSAO");
        return false;
    }
    return true;
}

bool CreateTargets(vk::Extent2D extent, vk::ImageView depth, bool half) {
    const auto& dl = g_device->dispatch;
    g_extent = extent;
    g_half = half;
    const auto usage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled;
    g_depth = g_memory->CreateImage(DepthFormat, LevelTarget(1), usage,
                                    vk::ImageAspectFlagBits::eColor, 1, LastLevel());
    for (Image& image : g_occlusion) {
        image = g_memory->CreateImage(half ? HalfOcclusionFormat : OcclusionFormat,
                                      OcclusionExtent(), usage, vk::ImageAspectFlagBits::eColor);
    }
    if (!g_depth.image || !g_occlusion[0].image || !g_occlusion[1].image) {
        return false;
    }
    for (u32 level = 0; level < LastLevel(); level++) {
        g_level_views[level] =
            g_device->device
                .createImageView(
                    {
                        .image = g_depth.image,
                        .viewType = vk::ImageViewType::e2D,
                        .format = DepthFormat,
                        .subresourceRange = {vk::ImageAspectFlagBits::eColor, level, 1, 0, 1},
                    },
                    nullptr, dl)
                .value;
        g_level_framebuffers[level] =
            CreateFramebuffer(g_depth_pass, g_level_views[level], LevelTarget(level + 1));
        if (!g_level_views[level] || !g_level_framebuffers[level]) {
            return false;
        }
    }
    for (u32 i = 0; i < g_occlusion.size(); i++) {
        g_occlusion_framebuffers[i] =
            CreateFramebuffer(half ? g_half_occlusion_pass : g_occlusion_pass, g_occlusion[i].view,
                              OcclusionExtent());
        if (!g_occlusion_framebuffers[i]) {
            return false;
        }
    }
    const auto read = vk::ImageLayout::eShaderReadOnlyOptimal;
    WriteSet(SetDepth, depth, vk::ImageLayout::eDepthStencilReadOnlyOptimal);
    WriteSet(SetLevel1, g_level_views[0], read);
    if (g_level_views[1]) {
        WriteSet(SetLevel2, g_level_views[1], read);
    }
    WriteSet(SetLevels, g_depth.view, read);
    WriteSet(SetOcclusion0, g_occlusion[0].view, read);
    WriteSet(SetOcclusion1, g_occlusion[1].view, read);
    return true;
}

void DestroyTargets() {
    const auto& dl = g_device->dispatch;
    for (u32 level = 0; level < g_level_views.size(); level++) {
        g_device->device.destroyFramebuffer(g_level_framebuffers[level], nullptr, dl);
        g_device->device.destroyImageView(g_level_views[level], nullptr, dl);
        g_level_framebuffers[level] = vk::Framebuffer{};
        g_level_views[level] = vk::ImageView{};
    }
    for (u32 i = 0; i < g_occlusion.size(); i++) {
        g_device->device.destroyFramebuffer(g_occlusion_framebuffers[i], nullptr, dl);
        g_occlusion_framebuffers[i] = vk::Framebuffer{};
        g_memory->Destroy(g_occlusion[i]);
    }
    g_memory->Destroy(g_depth);
}

bool Runs(const Scene::Header& header) {
    return header.ssao != 0 && g_depth.image;
}

bool Half() {
    return g_half;
}

void Record(vk::CommandBuffer cmd, const Scene::Header& header,
            const std::function<void(Stage)>& begins) {
    if (!Runs(header)) {
        return;
    }
    const auto& dl = g_device->dispatch;
    Constants constants = FrameConstants(header);
    const vk::ClearValue clear{vk::ClearColorValue{std::array<float, 4>{}}};
    const auto pass = [&](vk::RenderPass render_pass, vk::Framebuffer framebuffer,
                          vk::Extent2D target, vk::Extent2D size, vk::Pipeline pipeline,
                          SetIndex set) {
        cmd.beginRenderPass(
            {
                .renderPass = render_pass,
                .framebuffer = framebuffer,
                .renderArea = {.extent = target},
                .clearValueCount = 1,
                .pClearValues = &clear,
            },
            vk::SubpassContents::eInline, dl);
        Draw(cmd, constants, size, pipeline, set);
        cmd.endRenderPass(dl);
    };
    // Each further level from the one above, the first from the scene's depth (FUN_00652d90).
    begins(Stage::Levels);
    for (u32 level = 1; level <= LastLevel(); level++) {
        const vk::Extent2D target = LevelTarget(level);
        const vk::Extent2D size = LevelExtent(level);
        pass(size == target ? g_whole_depth_pass : g_depth_pass, g_level_framebuffers[level - 1],
             target, size, level == 1 ? g_create[g_half] : g_minify,
             static_cast<SetIndex>(SetDepth + level - 1));
    }
    // What reads the occlusion after GenCSZ: the blurs, and at half the size what applies it.
    const u32 readers = 2 * header.ssao_blurs + (g_half ? 1 : 0);
    const vk::RenderPass occlusion_pass = g_half ? g_half_occlusion_pass : g_occlusion_pass;
    const vk::Extent2D extent = OcclusionExtent();
    // GenCSZ into the first occlusion target (FUN_006530b0).
    begins(Stage::Samples);
    constants.scale[3] = Limit(header, readers);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, g_layout, 1, g_sets[SetDepth], {}, dl);
    pass(occlusion_pass, g_occlusion_framebuffers[0], extent, extent, g_generate[g_half],
         SetLevels);
    // The blurs, across and down by turns, each from one target into the other (FUN_00653340), but
    // the last. The game sets one of each.
    begins(Stage::Blurs);
    for (u32 i = 0; i + 1 < readers; i++) {
        const u32 from = i & 1;
        constants.scale[3] = Limit(header, readers - 1 - i);
        constants.pass_terms = {from == 0 ? 1.0f : 0.0f, from == 0 ? 0.0f : 1.0f, header.ssao_edge,
                                0.0f};
        pass(occlusion_pass, g_occlusion_framebuffers[from ^ 1], extent, extent, g_blur[g_half],
             from == 0 ? SetOcclusion0 : SetOcclusion1);
    }
}

// The last blur, but at half the size, and Apply, multiplied into the scene's colour
// (FUN_006534c0).
void RecordApply(vk::CommandBuffer cmd, const Scene::Header& header) {
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, g_layout, 1, g_sets[SetDepth], {},
                           g_device->dispatch);
    Draw(cmd, ApplyConstants(header), g_extent, g_apply[g_half], LastOcclusion());
}

vk::DescriptorSetLayout SetLayout() {
    return g_set_layout;
}

vk::PushConstantRange PushRange() {
    return {.stageFlags = vk::ShaderStageFlagBits::eFragment, .size = sizeof(Constants)};
}

void BindApply(vk::CommandBuffer cmd, const Scene::Header& header, vk::PipelineLayout layout) {
    const Constants constants = ApplyConstants(header);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, layout, 1, g_sets[LastOcclusion()], {},
                           g_device->dispatch);
    cmd.pushConstants(layout, vk::ShaderStageFlagBits::eFragment, 0, sizeof(constants), &constants,
                      g_device->dispatch);
}

} // namespace GrrPort::Grr::Ssao
