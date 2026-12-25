// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <cmath>
#include <initializer_list>
#include <span>

#include "common/logging/log.h"
#include "graphics/grrport/grr/device.h"
#include "graphics/grrport/grr/shaders/grr_sgsr2_activate_comp.h"
#include "graphics/grrport/grr/shaders/grr_sgsr2_convert_comp.h"
#include "graphics/grrport/grr/shaders/grr_sgsr2_upscale_comp.h"
#include "graphics/grrport/grr/shaders/grr_upscale_easu_comp.h"
#include "graphics/grrport/grr/shaders/grr_upscale_inputs_comp.h"
#include "graphics/grrport/grr/shaders/grr_upscale_sharpen_comp.h"
#include "graphics/grrport/grr/upscale_passes.h"

namespace GrrPort::Grr::UpscalePasses {

namespace {

// Every pass runs in groups of 8 x 8 pixels.
constexpr u32 GroupPixels = 8;

// The constants of sgsr2.glsl.
struct Sgsr2Constants {
    std::array<u32, 2> render_size;
    std::array<u32, 2> display_size;
    std::array<float, 2> render_size_rcp;
    std::array<float, 2> display_size_rcp;
    std::array<float, 2> jitter;
    float camera_fov_angle_hor;
    u32 reset;
};
static_assert(sizeof(Sgsr2Constants) == 48);

enum Pass : u32 {
    PassCopies,
    PassConvert,
    PassActivate,
    PassUpscale,
    PassEasu,
    PassSharpen,
    PassCount,
};

// The descriptor sets of the passes: the activation has one for each turn of the histories, EASU
// one for each target (the picture, then upscaled), and the upscale one for each of both.
enum SetIndex : u32 {
    SetCopies,
    SetConvert,
    SetActivate,
    SetUpscale = SetActivate + 2,
    SetEasu = SetUpscale + 4,
    SetSharpen = SetEasu + 2,
    SetCount,
};

// Bindings 0 to 2 read images through a sampler, and 3 to 5 write them. A pass leaves the bindings
// it does not use unwritten.
constexpr u32 ReadBindings = 3;
constexpr u32 WriteBindings = 3;

const Device* g_device = nullptr;
Memory* g_memory = nullptr;
Settings::Upscaler g_upscaler = Settings::Upscaler::Off;
vk::Sampler g_nearest;
vk::Sampler g_linear;
vk::DescriptorSetLayout g_set_layout;
vk::DescriptorPool g_pool;
std::array<vk::DescriptorSet, SetCount> g_sets;
vk::PipelineLayout g_layout;
std::array<vk::Pipeline, PassCount> g_pipelines;
vk::Extent2D g_render;
vk::Extent2D g_output;
Copies g_copies;
// SGSR 2, at the render size: the colour in YCoCg, the motion with the depth and the alpha mask,
// then with the depth clip, and the luma history of this frame and the last, by turns. At the
// output size: the history of this frame and the last, by turns.
Image g_ycocg;
Image g_motion_depth;
Image g_motion_clip;
std::array<Image, 2> g_luma;
std::array<Image, 2> g_history;
// The turn the last frame wrote, and whether the images hold nothing yet.
u32 g_turn = 0;
bool g_fresh = true;

vk::Sampler CreateSampler(vk::Filter filter) {
    return g_device->device
        .createSampler(
            {
                .magFilter = filter,
                .minFilter = filter,
                .addressModeU = vk::SamplerAddressMode::eClampToEdge,
                .addressModeV = vk::SamplerAddressMode::eClampToEdge,
                .addressModeW = vk::SamplerAddressMode::eClampToEdge,
            },
            nullptr, g_device->dispatch)
        .value;
}

bool CreateLayouts() {
    const auto& dl = g_device->dispatch;
    g_nearest = CreateSampler(vk::Filter::eNearest);
    g_linear = CreateSampler(vk::Filter::eLinear);
    std::array<vk::DescriptorSetLayoutBinding, ReadBindings + WriteBindings> bindings;
    for (u32 i = 0; i < bindings.size(); i++) {
        bindings[i] = {i,
                       i < ReadBindings ? vk::DescriptorType::eCombinedImageSampler
                                        : vk::DescriptorType::eStorageImage,
                       1, vk::ShaderStageFlagBits::eCompute};
    }
    g_set_layout =
        g_device->device
            .createDescriptorSetLayout(
                {.bindingCount = static_cast<u32>(bindings.size()), .pBindings = bindings.data()},
                nullptr, dl)
            .value;
    const std::array sizes{
        vk::DescriptorPoolSize{vk::DescriptorType::eCombinedImageSampler, SetCount * ReadBindings},
        vk::DescriptorPoolSize{vk::DescriptorType::eStorageImage, SetCount * WriteBindings},
    };
    g_pool = g_device->device
                 .createDescriptorPool({.maxSets = SetCount,
                                        .poolSizeCount = static_cast<u32>(sizes.size()),
                                        .pPoolSizes = sizes.data()},
                                       nullptr, dl)
                 .value;
    if (!g_nearest || !g_linear || !g_set_layout || !g_pool) {
        return false;
    }
    std::array<vk::DescriptorSetLayout, SetCount> layouts;
    layouts.fill(g_set_layout);
    const vk::DescriptorSetAllocateInfo allocate{
        .descriptorPool = g_pool,
        .descriptorSetCount = SetCount,
        .pSetLayouts = layouts.data(),
    };
    if (g_device->device.allocateDescriptorSets(&allocate, g_sets.data(), dl) !=
        vk::Result::eSuccess) {
        return false;
    }
    const vk::PushConstantRange range{
        .stageFlags = vk::ShaderStageFlagBits::eCompute,
        .size = sizeof(Sgsr2Constants),
    };
    g_layout = g_device->device
                   .createPipelineLayout({.setLayoutCount = 1,
                                          .pSetLayouts = &g_set_layout,
                                          .pushConstantRangeCount = 1,
                                          .pPushConstantRanges = &range},
                                         nullptr, dl)
                   .value;
    return static_cast<bool>(g_layout);
}

bool CreatePass(Pass pass, std::span<const u32> code) {
    const auto& dl = g_device->dispatch;
    const vk::ShaderModule module = CreateModule(*g_device, code);
    if (!module) {
        return false;
    }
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
        LogNoPipeline(result);
        return false;
    }
    g_pipelines[pass] = pipeline;
    return true;
}

void Bind(u32 set, u32 binding, vk::DescriptorType type, const vk::DescriptorImageInfo& image) {
    g_device->device.updateDescriptorSets(vk::WriteDescriptorSet{.dstSet = g_sets[set],
                                                                 .dstBinding = binding,
                                                                 .descriptorCount = 1,
                                                                 .descriptorType = type,
                                                                 .pImageInfo = &image},
                                          {}, g_device->dispatch);
}

void BindRead(u32 set, u32 binding, vk::ImageView view, vk::Sampler sampler,
              vk::ImageLayout layout = vk::ImageLayout::eGeneral) {
    Bind(set, binding, vk::DescriptorType::eCombinedImageSampler, {sampler, view, layout});
}

void BindWrite(u32 set, u32 binding, vk::ImageView view) {
    Bind(set, binding, vk::DescriptorType::eStorageImage,
         {.imageView = view, .imageLayout = vk::ImageLayout::eGeneral});
}

bool ResizeCopies(const Upscaler::Inputs& inputs) {
    // DLSS clears one of the images it is given, which takes the transfer usage.
    constexpr auto Usage = vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled |
                           vk::ImageUsageFlagBits::eTransferDst;
    constexpr auto Colour = vk::ImageAspectFlagBits::eColor;
    g_copies.colour =
        g_memory->CreateImage(vk::Format::eR16G16B16A16Sfloat, g_render, Usage, Colour);
    g_copies.motion = g_memory->CreateImage(vk::Format::eR16G16Sfloat, g_render, Usage, Colour);
    g_copies.depth = g_memory->CreateImage(vk::Format::eR32Sfloat, g_render, Usage, Colour);
    if (!g_copies.colour.image || !g_copies.motion.image || !g_copies.depth.image) {
        return false;
    }
    constexpr auto Read = vk::ImageLayout::eShaderReadOnlyOptimal;
    BindRead(SetCopies, 0, inputs.colour_view, g_nearest, Read);
    BindRead(SetCopies, 1, inputs.motion_view, g_nearest);
    BindRead(SetCopies, 2, inputs.depth_view, g_nearest, Read);
    BindWrite(SetCopies, 3, g_copies.colour.view);
    BindWrite(SetCopies, 4, g_copies.motion.view);
    BindWrite(SetCopies, 5, g_copies.depth.view);
    return true;
}

bool ResizeSgsr2(const Upscaler::Inputs& inputs, const std::array<vk::ImageView, 2>& targets) {
    static constexpr auto Usage = vk::ImageUsageFlagBits::eStorage |
                                  vk::ImageUsageFlagBits::eSampled |
                                  vk::ImageUsageFlagBits::eTransferDst;
    const auto create = [](vk::Format format, vk::Extent2D extent) {
        return g_memory->CreateImage(format, extent, Usage, vk::ImageAspectFlagBits::eColor);
    };
    g_ycocg = create(vk::Format::eR32Uint, g_render);
    g_motion_depth = create(vk::Format::eR16G16B16A16Sfloat, g_render);
    g_motion_clip = create(vk::Format::eR16G16B16A16Sfloat, g_render);
    bool made = g_ycocg.image && g_motion_depth.image && g_motion_clip.image;
    for (u32 turn = 0; turn < 2; turn++) {
        g_luma[turn] = create(vk::Format::eR32Uint, g_render);
        g_history[turn] = create(vk::Format::eR16G16B16A16Sfloat, g_output);
        made = made && g_luma[turn].image && g_history[turn].image;
    }
    if (!made) {
        return false;
    }
    g_fresh = true;
    constexpr auto Read = vk::ImageLayout::eShaderReadOnlyOptimal;
    BindRead(SetConvert, 0, inputs.depth_view, g_nearest, Read);
    BindRead(SetConvert, 1, inputs.motion_view, g_nearest);
    BindRead(SetConvert, 2, inputs.colour_view, g_nearest, Read);
    BindWrite(SetConvert, 3, g_ycocg.view);
    BindWrite(SetConvert, 4, g_motion_depth.view);
    for (u32 turn = 0; turn < 2; turn++) {
        const u32 last = turn ^ 1;
        BindRead(SetActivate + turn, 0, g_luma[last].view, g_nearest);
        BindRead(SetActivate + turn, 1, g_motion_depth.view, g_nearest);
        BindRead(SetActivate + turn, 2, g_ycocg.view, g_nearest);
        BindWrite(SetActivate + turn, 3, g_motion_clip.view);
        BindWrite(SetActivate + turn, 4, g_luma[turn].view);
        for (u32 target = 0; target < 2; target++) {
            const u32 set = SetUpscale + 2 * turn + target;
            BindRead(set, 0, g_history[last].view, g_linear);
            BindRead(set, 1, g_motion_clip.view, g_linear);
            BindRead(set, 2, g_ycocg.view, g_nearest);
            BindWrite(set, 3, g_history[turn].view);
            BindWrite(set, 4, targets[target]);
        }
    }
    return true;
}

void Run(vk::CommandBuffer cmd, Pass pass, u32 set, vk::Extent2D extent,
         const void* constants = nullptr, u32 bytes = 0) {
    const auto& dl = g_device->dispatch;
    constexpr auto Compute = vk::PipelineBindPoint::eCompute;
    cmd.bindPipeline(Compute, g_pipelines[pass], dl);
    cmd.bindDescriptorSets(Compute, g_layout, 0, g_sets[set], {}, dl);
    if (bytes != 0) {
        cmd.pushConstants(g_layout, vk::ShaderStageFlagBits::eCompute, 0, bytes, constants, dl);
    }
    cmd.dispatch((extent.width + GroupPixels - 1) / GroupPixels,
                 (extent.height + GroupPixels - 1) / GroupPixels, 1, dl);
}

// Compute shaders after it see what those before it wrote, and may write what they read.
void Wait(vk::CommandBuffer cmd) {
    constexpr auto Compute = vk::PipelineStageFlagBits::eComputeShader;
    const vk::MemoryBarrier written{
        .srcAccessMask = vk::AccessFlagBits::eShaderWrite,
        .dstAccessMask = vk::AccessFlagBits::eShaderRead | vk::AccessFlagBits::eShaderWrite,
    };
    cmd.pipelineBarrier(Compute, Compute, {}, written, {}, {}, g_device->dispatch);
}

struct Move {
    vk::ImageLayout from;
    vk::ImageLayout to;
    vk::PipelineStageFlags before;
    vk::AccessFlags written;
    vk::PipelineStageFlags after;
    vk::AccessFlags used;
};

void MoveImages(vk::CommandBuffer cmd, std::initializer_list<const Image*> images,
                const Move& move) {
    std::array<vk::ImageMemoryBarrier, 7> barriers;
    u32 count = 0;
    for (const Image* image : images) {
        barriers[count++] = {
            .srcAccessMask = move.written,
            .dstAccessMask = move.used,
            .oldLayout = move.from,
            .newLayout = move.to,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = image->image,
            .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
        };
    }
    cmd.pipelineBarrier(move.before, move.after, {}, 0, nullptr, 0, nullptr, count, barriers.data(),
                        g_device->dispatch);
}

} // namespace

bool Create(const Device& device, Memory& memory, Settings::Upscaler upscaler) {
    g_device = &device;
    g_memory = &memory;
    g_upscaler = upscaler;
    if (!CreateLayouts() || !CreatePass(PassSharpen, GRR_UPSCALE_SHARPEN_COMP)) {
        return false;
    }
    switch (upscaler) {
    case Settings::Upscaler::Dlss:
    case Settings::Upscaler::Xess:
        return CreatePass(PassCopies, GRR_UPSCALE_INPUTS_COMP);
    case Settings::Upscaler::Sgsr2:
        return CreatePass(PassConvert, GRR_SGSR2_CONVERT_COMP) &&
               CreatePass(PassActivate, GRR_SGSR2_ACTIVATE_COMP) &&
               CreatePass(PassUpscale, GRR_SGSR2_UPSCALE_COMP);
    case Settings::Upscaler::Fsr1:
        return CreatePass(PassEasu, GRR_UPSCALE_EASU_COMP);
    default:
        return true;
    }
}

bool Resize(vk::Extent2D render, vk::Extent2D output, const Upscaler::Inputs& inputs,
            vk::ImageView picture, vk::ImageView upscaled) {
    Free();
    g_render = render;
    g_output = output;
    BindRead(SetSharpen, 0, upscaled, g_nearest);
    BindWrite(SetSharpen, 3, picture);
    const std::array targets{picture, upscaled};
    switch (g_upscaler) {
    case Settings::Upscaler::Dlss:
    case Settings::Upscaler::Xess:
        return ResizeCopies(inputs);
    case Settings::Upscaler::Sgsr2:
        return ResizeSgsr2(inputs, targets);
    case Settings::Upscaler::Fsr1:
        for (u32 target = 0; target < 2; target++) {
            BindRead(SetEasu + target, 0, inputs.colour_view, g_nearest,
                     vk::ImageLayout::eShaderReadOnlyOptimal);
            BindWrite(SetEasu + target, 3, targets[target]);
        }
        return true;
    default:
        return true;
    }
}

void Free() {
    for (Image* image :
         {&g_copies.colour, &g_copies.motion, &g_copies.depth, &g_ycocg, &g_motion_depth,
          &g_motion_clip, &g_luma[0], &g_luma[1], &g_history[0], &g_history[1]}) {
        g_memory->Destroy(*image);
    }
}

const Copies& SceneCopies() {
    return g_copies;
}

void RecordCopies(vk::CommandBuffer cmd) {
    constexpr auto Compute = vk::PipelineStageFlagBits::eComputeShader;
    const std::initializer_list<const Image*> copies{&g_copies.colour, &g_copies.motion,
                                                     &g_copies.depth};
    // The last frame's upscaler read them; DLSS may have cleared one.
    MoveImages(cmd, copies,
               {vk::ImageLayout::eUndefined, vk::ImageLayout::eGeneral,
                Compute | vk::PipelineStageFlagBits::eTransfer, vk::AccessFlagBits::eTransferWrite,
                Compute, vk::AccessFlagBits::eShaderWrite});
    Run(cmd, PassCopies, SetCopies, g_render);
    MoveImages(cmd, copies,
               {vk::ImageLayout::eGeneral, vk::ImageLayout::eShaderReadOnlyOptimal, Compute,
                vk::AccessFlagBits::eShaderWrite, Compute, vk::AccessFlagBits::eShaderRead});
}

void RecordSgsr2(vk::CommandBuffer cmd, Upscaler::Offset jitter, float fov, bool reset,
                 bool sharpened) {
    const auto& dl = g_device->dispatch;
    constexpr auto Compute = vk::PipelineStageFlagBits::eComputeShader;
    constexpr auto Transfer = vk::PipelineStageFlagBits::eTransfer;
    constexpr auto General = vk::ImageLayout::eGeneral;
    const bool empty = reset || g_fresh;
    if (empty) {
        // The histories start empty: a reset frame takes none of their colour, but a NaN in them
        // would still reach the picture.
        MoveImages(cmd,
                   {&g_ycocg, &g_motion_depth, &g_motion_clip, &g_luma[0], &g_luma[1],
                    &g_history[0], &g_history[1]},
                   {vk::ImageLayout::eUndefined, General, Compute, vk::AccessFlagBits::eShaderWrite,
                    Transfer | Compute,
                    vk::AccessFlagBits::eTransferWrite | vk::AccessFlagBits::eShaderWrite});
        const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
        const std::initializer_list<const Image*> histories{&g_luma[0], &g_luma[1], &g_history[0],
                                                            &g_history[1]};
        for (const Image* image : histories) {
            cmd.clearColorImage(image->image, General, vk::ClearColorValue{}, range, dl);
        }
        MoveImages(cmd, histories,
                   {General, General, Transfer, vk::AccessFlagBits::eTransferWrite, Compute,
                    vk::AccessFlagBits::eShaderRead | vk::AccessFlagBits::eShaderWrite});
        g_fresh = false;
    }
    g_turn ^= 1;
    const float width = static_cast<float>(g_render.width);
    const float height = static_cast<float>(g_render.height);
    const Sgsr2Constants constants{
        .render_size = {g_render.width, g_render.height},
        .display_size = {g_output.width, g_output.height},
        .render_size_rcp = {1.0f / width, 1.0f / height},
        .display_size_rcp = {1.0f / static_cast<float>(g_output.width),
                             1.0f / static_cast<float>(g_output.height)},
        .jitter = {jitter.x, jitter.y},
        .camera_fov_angle_hor = std::tan(0.5f * fov) * width / height,
        .reset = empty ? 1u : 0u,
    };
    // The last frame's passes read and wrote what these write.
    Wait(cmd);
    Run(cmd, PassConvert, SetConvert, g_render, &constants, sizeof(constants));
    Wait(cmd);
    Run(cmd, PassActivate, SetActivate + g_turn, g_render, &constants, sizeof(constants));
    Wait(cmd);
    Run(cmd, PassUpscale, SetUpscale + 2 * g_turn + (sharpened ? 1 : 0), g_output, &constants,
        sizeof(constants));
}

void RecordEasu(vk::CommandBuffer cmd, bool sharpened) {
    Run(cmd, PassEasu, SetEasu + (sharpened ? 1 : 0), g_output);
}

void RecordSharpen(vk::CommandBuffer cmd, float strength) {
    Run(cmd, PassSharpen, SetSharpen, g_output, &strength, sizeof(strength));
}

} // namespace GrrPort::Grr::UpscalePasses
