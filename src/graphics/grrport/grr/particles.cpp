// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>

#include "common/logging/log.h"
#include "graphics/grrport/grr/device.h"
#include "graphics/grrport/grr/particles.h"
#include "graphics/grrport/grr/screen.h"
#include "graphics/grrport/grr/shaders/grr_particle_distortion_frag.h"
#include "graphics/grrport/grr/shaders/grr_particle_frag.h"
#include "graphics/grrport/grr/shaders/grr_particle_half_frag.h"
#include "graphics/grrport/grr/shaders/grr_particle_vert.h"
#include "graphics/grrport/grr/textures.h"
#include "graphics/grrport/hooks.h"
#include "graphics/grrport/settings.h"

namespace GrrPort::Grr::Particles {

namespace {

// The particle pass (FUN_006a6570, from FUN_00674930 with the frame packet's +0x4930) and the
// device wrapper's indexed draw, FUN_004142c0(device, primitive, first index, count, instances),
// which draws nothing while +0xb98 is set.
constexpr Hooks::Entry Pass{0x6a6570, 6, Hooks::FramePrologue};
// The distortion particles' draw, FUN_006a6830(system, packet, list): the list at the system's
// +0xa0 after the scene's copy (FUN_006a6a20), +0x80 with the frame before's (FUN_006a6820).
constexpr Hooks::Entry DistortionPass{0x6a6830, 6, Hooks::FramePrologue};
constexpr u64 DistortionList = 0xa0;
constexpr u64 DistortionListBefore = 0x80;
constexpr Hooks::Entry DrawIndexed{0x4142c0, 6, Hooks::FramePrologue};
constexpr u64 ImageBase = 0x400000;
// The device's state as Screen reads it: the index buffer object, the vertex binding and its V#s,
// the texture objects and S#s by slot, the programs.
constexpr u64 DeviceIndexBuffer = 0x250;
constexpr u64 DeviceVertexBinding = 0x258;
constexpr u64 BindingSharps = 0x18;
constexpr u64 DeviceTextures = 0x4f8;
constexpr u64 DeviceSamplers = 0xa84;
constexpr u64 SamplerBytes = 16;
constexpr u64 DeviceVertexProgram = 0xb88;
constexpr u64 DevicePixelProgram = 0xb90;
constexpr u64 DeviceNoDraw = 0xb98;
// A program object's name and its own constants (FUN_00417e00 writes them): their block's index
// (~0 without), their size in bytes and their memory.
constexpr u64 ProgramName = 0x8;
constexpr u64 ProgramBlock = 0x100;
constexpr u64 ProgramBlockBytes = 0x104;
constexpr u64 ProgramBlockData = 0x318;
constexpr u32 MaxNameBytes = 64;
// JfParticle_vso's program object, the quads' index buffer object (FUN_006a5600) and the pixel
// programs' colour scale (1, or the frame's value when frame packet +0x414 is set), which
// FUN_006a6570 puts in their constant buffer 0.
constexpr u64 VertexProgram = 0x22fb078;
constexpr u64 QuadIndices = 0x22fbdf0;
constexpr u64 ColourScale = 0x22fc190;
// VGT_PRIMITIVE_TYPE's triangle list; a quad's indices.
constexpr u32 TriangleList = 4;
constexpr u32 QuadIndexCount = 6;
constexpr u32 QuadVertices = 4;
// By how many of a draw's quads its share of the screen goes at least, where it has as many.
constexpr u32 SharedQuads = 4;
// The vertices (FUN_006a5600's layout, 32 bytes): the position and z offset as 4 floats, then the
// colour as 4 snorm 16-bit values at 16, the texture coordinates as 2 floats at 24. The V#s'
// formats: BUF_DATA_FORMAT 32_32_32_32, 16_16_16_16 and 32_32; BUF_NUM_FORMAT FLOAT and SNORM.
constexpr u32 VertexBytes = Scene::ParticleVertexWords * 4;
constexpr u32 ColourOffset = 16;
constexpr u32 TexcoordOffset = 24;
constexpr u32 Float4 = 14;
constexpr u32 Short4 = 12;
constexpr u32 Float2 = 11;
constexpr u32 FloatNumbers = 7;
constexpr u32 SnormNumbers = 1;
// An S#'s CLAMP_X, 0 when it repeats, and its XY_MAG_FILTER, 0 for point sampling.
constexpr u32 SamplerClampX = 7;
constexpr u32 SamplerMagShift = 20;
constexpr u32 SamplerFilterMask = 3;
// The blends' CB_BLEND0_CONTROL (Scene::ParticleBlends' order): the colour's source factor, its
// function (bits 5 to 7) and its destination factor (8 to 12); the alpha's One, reverse-subtract,
// 1 - SrcAlpha (16 to 28); separate alpha and enable.
constexpr u32 BlendAlpha = (1u << 16) | (4u << 21) | (5u << 24) | (1u << 29) | (1u << 30);
constexpr std::array<u32, Scene::ParticleBlends> BlendControls{
    BlendAlpha | 4 | (5 << 8), BlendAlpha | 4 | (1 << 8), BlendAlpha | 4 | (4 << 5) | (1 << 8),
    BlendAlpha | 8 | (4 << 8), BlendAlpha | 0 | (4 << 8)};
// The same at half the scene's size; none for those that multiply the scene's colour.
// shortcut: the two that leave the scene's colour take twice their alpha from the ink contours'
// source, which is right where that is 0 or 1; give the source a factor of its own if it shows.
constexpr std::array<std::optional<HalfBlend>, Scene::ParticleBlends> HalfBlends{
    HalfBlend{vk::BlendOp::eAdd, 1.0f, 1.0f}, HalfBlend{vk::BlendOp::eAdd, 0.0f, 2.0f},
    HalfBlend{vk::BlendOp::eReverseSubtract, 0.0f, 2.0f}, std::nullopt, std::nullopt};
constexpr u32 ReportFrames = 600;

// Why a draw is left out.
enum Lost : u32 {
    LostProgram,
    LostPrimitive,
    LostVertices,
    LostConstants,
    LostTexture,
    LostBlend,
    LostRoom,
    LostReasons,
};
constexpr Lost Kept = LostReasons;

template <typename T>
T Read(u64 address) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(T));
    return value;
}

// The game's render thread only.
u64 g_module_base = 0;
u8* g_slot = nullptr;
Scene::Header* g_header = nullptr;
bool g_active = false;
// The distortion pass's list (Scene::ParticleDistortion*), while it draws.
u32 g_distortion = 0;
// The three pixel programs met, and each one's Scene::Particle*.
std::array<u64, 3> g_pixel_programs{};
std::array<u32, 3> g_program_kinds{};
// Since the last report.
u32 g_frames = 0;
std::array<u32, LostReasons> g_lost{};
u32 g_peak_draws = 0;
u32 g_peak_quads = 0;
u32 g_quads = 0;

u64 Global(u64 address) {
    return g_module_base + address - ImageBase;
}

std::string_view Name(u64 program) {
    const u64 name = Read<u64>(program + ProgramName);
    if (name == 0) {
        return {};
    }
    const char* text = reinterpret_cast<const char*>(name);
    return {text, strnlen(text, MaxNameBytes)};
}

// Whether the pixel program is one of JfParticle's three drawn here, and its Scene::Particle*.
bool PixelProgram(u64 program, u32& kind) {
    for (u32 i = 0; i < g_pixel_programs.size(); i++) {
        if (g_pixel_programs[i] == program) {
            kind = g_program_kinds[i];
            return true;
        }
    }
    const std::string_view name = Name(program);
    if (name == "JfParticle_fso") {
        kind = Scene::ParticlePlain;
    } else if (name == "JfParticle_AS_fso") {
        kind = Scene::ParticleAlphaStep;
    } else if (name == "JfParticle_Distortion_fso") {
        kind = Scene::ParticleDistortion;
    } else {
        return false;
    }
    for (u32 i = 0; i < g_pixel_programs.size(); i++) {
        if (g_pixel_programs[i] == 0) {
            g_pixel_programs[i] = program;
            g_program_kinds[i] = kind;
            break;
        }
    }
    return true;
}

struct Stream {
    u64 base;
    u32 stride;
    u32 records;
    u32 data_format;
    u32 number_format;
};
Stream ReadStream(u64 address) {
    const auto v = Read<std::array<u32, 4>>(address);
    return {
        .base = v[0] | (u64{v[1] & 0xfff} << 32),
        .stride = (v[1] >> 16) & 0x3fff,
        .records = v[2],
        .data_format = (v[3] >> 15) & 0xf,
        .number_format = (v[3] >> 12) & 0x7,
    };
}

// Copies bytes at address into the particle data, whose room the caller checked; returns their
// first word.
u32 Append(u64 address, u64 bytes) {
    const u32 first = g_header->particle_words;
    std::memcpy(g_slot + g_header->layout.particle_data + first * 4ull,
                reinterpret_cast<const void*>(address), bytes);
    g_header->particle_words += static_cast<u32>(bytes / 4);
    return first;
}

// Writes the draw the device is making into the slot, or says why it is left out.
Lost Capture(u64 device, u32 primitive, u32 first, u32 count) {
    Scene::Header& header = *g_header;
    const u64 vertex_program = Read<u64>(device + DeviceVertexProgram);
    u32 program = 0;
    if (vertex_program != Global(VertexProgram) ||
        !PixelProgram(Read<u64>(device + DevicePixelProgram), program) ||
        (program == Scene::ParticleDistortion) != (g_distortion != 0)) {
        return LostProgram;
    }
    // The distortion's map is in slot 1, the scene's copy in slot 0 (FUN_006a6830).
    const u64 slot = program == Scene::ParticleDistortion ? 1 : 0;
    program = program == Scene::ParticleDistortion ? g_distortion : program;
    if ((primitive & 0x3f) != TriangleList || count == 0 || first % QuadIndexCount != 0 ||
        count % QuadIndexCount != 0 ||
        Read<u64>(device + DeviceIndexBuffer) != Global(QuadIndices)) {
        return LostPrimitive;
    }
    const u64 binding = Read<u64>(device + DeviceVertexBinding);
    if (binding == 0) {
        return LostVertices;
    }
    const Stream position = ReadStream(binding + BindingSharps);
    const Stream colour = ReadStream(binding + BindingSharps + 16);
    const Stream texcoords = ReadStream(binding + BindingSharps + 32);
    const u32 quads = count / QuadIndexCount;
    const u32 first_vertex = first / QuadIndexCount * QuadVertices;
    if (position.stride != VertexBytes || position.data_format != Float4 ||
        position.number_format != FloatNumbers || colour.base != position.base + ColourOffset ||
        colour.stride != VertexBytes || colour.data_format != Short4 ||
        colour.number_format != SnormNumbers || texcoords.base != position.base + TexcoordOffset ||
        texcoords.stride != VertexBytes || texcoords.data_format != Float2 ||
        texcoords.number_format != FloatNumbers ||
        u64{first_vertex} + quads * QuadVertices > position.records) {
        return LostVertices;
    }
    if (Read<u32>(vertex_program + ProgramBlock) == ~0u ||
        Read<u32>(vertex_program + ProgramBlockBytes) < Scene::ParticleConstantWords * 4 ||
        Read<u64>(vertex_program + ProgramBlockData) == 0) {
        return LostConstants;
    }
    const u32 texture =
        Textures::Find(Read<u64>(device + DeviceTextures + slot * 8), Textures::Use::Sample);
    if (texture == 0) {
        return LostTexture;
    }
    // The distortion blends as FUN_00672ea0 and FUN_00673a30 set it (its pipeline in Create).
    const auto found = g_distortion != 0
                           ? BlendControls.begin()
                           : std::ranges::find(BlendControls, Screen::BlendControl(device));
    if (found == BlendControls.end()) {
        return LostBlend;
    }
    const u32 vertex_words = quads * QuadVertices * Scene::ParticleVertexWords;
    if (header.particle_draws == Scene::MaxParticleDraws ||
        header.particle_words + vertex_words + Scene::ParticleConstantWords >
            Scene::ParticleWords) {
        return LostRoom;
    }
    const auto words = Read<std::array<u32, 3>>(device + DeviceSamplers + slot * SamplerBytes);
    const Scene::ParticleDraw draw{
        .quads = quads,
        .vertices = Append(position.base + u64{first_vertex} * VertexBytes, vertex_words * 4ull),
        .constants = Append(Read<u64>(vertex_program + ProgramBlockData),
                            Scene::ParticleConstantWords * 4ull),
        .texture = texture,
        .sampler =
            ((words[0] & SamplerClampX) != 0 ? Scene::ScreenSamplerClamp : 0u) |
            (((words[2] >> SamplerMagShift) & SamplerFilterMask) == 0 ? Scene::ScreenSamplerPoint
                                                                      : 0u),
        .program = program,
        .blend = static_cast<u32>(found - BlendControls.begin()),
        .scale = Read<float>(Global(ColourScale)),
    };
    std::memcpy(g_slot + header.layout.particle_draws + header.particle_draws * sizeof(draw), &draw,
                sizeof(draw));
    SceneRing::NewLists().particle_draws.push_back(draw);
    header.particle_draws++;
    g_quads += quads;
    if (header.half_effects == 0 || g_distortion != 0) {
        return Kept;
    }
    // By a few of its quads, evenly apart.
    const auto matrix = Read<std::array<float, 16>>(Read<u64>(vertex_program + ProgramBlockData));
    const u32 step = std::max(quads / SharedQuads, 1u);
    for (u32 q = 0; q < quads; q += step) {
        std::array<std::array<float, 3>, QuadVertices> at;
        for (u32 v = 0; v < QuadVertices; v++) {
            at[v] = Read<std::array<float, 3>>(
                position.base + u64{first_vertex + q * QuadVertices + v} * VertexBytes);
        }
        header.effect_screens += step * (Scene::ScreenShare(matrix, {at[0], at[1], at[2]}) +
                                         Scene::ScreenShare(matrix, {at[0], at[2], at[3]}));
    }
    return Kept;
}

void PS4_SYSV_ABI OnPass(u32, const Hooks::Registers*, u64) {
    g_active = g_slot != nullptr;
    g_quads = 0;
}

void PS4_SYSV_ABI OnDistortionPass(u32, const Hooks::Registers* registers, u64) {
    const u64 list = registers->rdx - registers->rdi;
    g_distortion = list == DistortionList         ? Scene::ParticleDistortion
                   : list == DistortionListBefore ? Scene::ParticleDistortionBefore
                                                  : 0;
    g_active = g_slot != nullptr && g_distortion != 0 && Settings::LiveGraphics().distortion;
}

void PS4_SYSV_ABI OnDistortionPassEnd(u32, const Hooks::Arguments*, u64) {
    g_active = false;
    g_distortion = 0;
}

void Report() {
    LOG_INFO(Render_Vulkan,
             "GRRport: particles: peaks {} draws (room for {}) and {} quads (room for {}); draws "
             "left out over the last {} frames: {} of other programs, {} of other primitives or "
             "indices, {} with other vertices, {} without their constants, {} without a resident "
             "texture, {} with other blends, {} without room",
             g_peak_draws, Scene::MaxParticleDraws, g_peak_quads, Scene::MaxParticleQuads,
             ReportFrames, g_lost[LostProgram], g_lost[LostPrimitive], g_lost[LostVertices],
             g_lost[LostConstants], g_lost[LostTexture], g_lost[LostBlend], g_lost[LostRoom]);
    g_lost = {};
    g_peak_draws = 0;
    g_peak_quads = 0;
}

void PS4_SYSV_ABI OnPassEnd(u32, const Hooks::Arguments*, u64) {
    g_active = false;
    if (g_header != nullptr) {
        g_peak_draws = std::max(g_peak_draws, g_header->particle_draws);
        g_peak_quads = std::max(g_peak_quads, g_quads);
    }
    if (++g_frames == ReportFrames) {
        g_frames = 0;
        Report();
    }
}

void PS4_SYSV_ABI OnDraw(u32, const Hooks::Registers* registers, u64) {
    if (!g_active) {
        return;
    }
    const u64 device = registers->rdi;
    if (Read<u64>(device + DeviceNoDraw) != 0 || Read<u64>(device + DeviceVertexProgram) == 0) {
        return;
    }
    const Lost lost = Capture(device, static_cast<u32>(registers->rsi),
                              static_cast<u32>(registers->rdx), static_cast<u32>(registers->rcx));
    if (lost != Kept) {
        g_lost[lost]++;
        g_header->lost_particles++;
    }
}

// The render thread's.
const Device* g_device = nullptr;
vk::DescriptorSetLayout g_set_layout;
vk::DescriptorPool g_pool;
vk::DescriptorSet g_set;
vk::PipelineLayout g_layout;
std::array<vk::Sampler, 4> g_samplers{};
std::array<vk::Pipeline, Scene::ParticleBlends> g_pipelines{};
std::array<vk::Pipeline, Scene::ParticleBlends> g_half_pipelines{};
vk::Pipeline g_distortion_pipeline;

// The game's blend functions (CB_BLEND0_CONTROL's) as Vulkan's.
vk::BlendOp Operation(u32 function) {
    constexpr std::array operations{vk::BlendOp::eAdd, vk::BlendOp::eSubtract, vk::BlendOp::eMin,
                                    vk::BlendOp::eMax, vk::BlendOp::eReverseSubtract};
    return operations[function];
}

// A blend as CB_BLEND0_CONTROL holds it.
vk::PipelineColorBlendAttachmentState Attachment(u32 control) {
    return {
        .blendEnable = VK_TRUE,
        .srcColorBlendFactor = Screen::BlendFactor(control & 0x1f),
        .dstColorBlendFactor = Screen::BlendFactor((control >> 8) & 0x1f),
        .colorBlendOp = Operation((control >> 5) & 7),
        .srcAlphaBlendFactor = Screen::BlendFactor((control >> 16) & 0x1f),
        .dstAlphaBlendFactor = Screen::BlendFactor((control >> 24) & 0x1f),
        .alphaBlendOp = Operation((control >> 21) & 7),
        .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                          vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA,
    };
}

vk::Pipeline CreatePipeline(vk::ShaderModule vertex, vk::ShaderModule fragment,
                            const vk::PipelineColorBlendAttachmentState& attachment,
                            vk::RenderPass pass, const HalfBlend* half = nullptr) {
    const auto& dl = g_device->dispatch;
    const vk::SpecializationInfo constants = half ? HalfConstants(*half) : vk::SpecializationInfo{};
    const std::array stages{
        vk::PipelineShaderStageCreateInfo{
            .stage = vk::ShaderStageFlagBits::eVertex, .module = vertex, .pName = "main"},
        vk::PipelineShaderStageCreateInfo{.stage = vk::ShaderStageFlagBits::eFragment,
                                          .module = fragment,
                                          .pName = "main",
                                          .pSpecializationInfo = half ? &constants : nullptr},
    };
    const vk::PipelineVertexInputStateCreateInfo vertex_input{};
    const vk::PipelineInputAssemblyStateCreateInfo assembly{
        .topology = vk::PrimitiveTopology::eTriangleList};
    const vk::PipelineViewportStateCreateInfo viewport{.viewportCount = 1, .scissorCount = 1};
    // FUN_006a6570: culling off, the depth tested as the pass over the scene tests it, not written.
    const vk::PipelineRasterizationStateCreateInfo raster{
        .polygonMode = vk::PolygonMode::eFill,
        .cullMode = vk::CullModeFlagBits::eNone,
        .lineWidth = 1.0f,
    };
    const vk::PipelineMultisampleStateCreateInfo multisample{.rasterizationSamples =
                                                                 vk::SampleCountFlagBits::e1};
    const vk::PipelineDepthStencilStateCreateInfo depth{
        .depthTestEnable = VK_TRUE,
        .depthWriteEnable = VK_FALSE,
        .depthCompareOp = vk::CompareOp::eLessOrEqual,
    };
    const std::array attachments{attachment, attachment};
    const vk::PipelineColorBlendStateCreateInfo blend_state{.attachmentCount = half ? 2u : 1u,
                                                            .pAttachments = attachments.data()};
    const std::array dynamic{vk::DynamicState::eViewport, vk::DynamicState::eScissor};
    const vk::PipelineDynamicStateCreateInfo dynamic_state{
        .dynamicStateCount = static_cast<u32>(dynamic.size()), .pDynamicStates = dynamic.data()};
    const BuildNote note{vertex, fragment};
    const auto [result, pipeline] =
        g_device->device.createGraphicsPipeline(g_device->pipeline_cache,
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
    if (result != vk::Result::eSuccess) {
        LogNoPipeline(result);
        return {};
    }
    return pipeline;
}

// The set the programs read: the draws and the data (both at the packet's offset), the samplers
// by ScreenSampler bits and the scene's copy (BindCopy).
bool CreateSet() {
    const auto& d = *g_device;
    const auto& dl = d.dispatch;
    const auto both = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment;
    const std::array bindings{
        vk::DescriptorSetLayoutBinding{0, vk::DescriptorType::eStorageBufferDynamic, 1, both},
        vk::DescriptorSetLayoutBinding{1, vk::DescriptorType::eStorageBufferDynamic, 1,
                                       vk::ShaderStageFlagBits::eVertex},
        vk::DescriptorSetLayoutBinding{2, vk::DescriptorType::eSampler, 4,
                                       vk::ShaderStageFlagBits::eFragment},
        vk::DescriptorSetLayoutBinding{3, vk::DescriptorType::eSampledImage, 1,
                                       vk::ShaderStageFlagBits::eFragment},
    };
    std::array<vk::DescriptorBindingFlags, bindings.size()> flags{};
    flags[2] = SamplerArrayFlags(d);
    const vk::DescriptorSetLayoutBindingFlagsCreateInfo flags_info{
        .bindingCount = static_cast<u32>(flags.size()),
        .pBindingFlags = flags.data(),
    };
    g_set_layout = d.device
                       .createDescriptorSetLayout(
                           {
                               .pNext = &flags_info,
                               .bindingCount = static_cast<u32>(bindings.size()),
                               .pBindings = bindings.data(),
                           },
                           nullptr, dl)
                       .value;
    const std::array sizes{
        vk::DescriptorPoolSize{vk::DescriptorType::eStorageBufferDynamic, 2},
        vk::DescriptorPoolSize{vk::DescriptorType::eSampler, 4},
        vk::DescriptorPoolSize{vk::DescriptorType::eSampledImage, 1},
    };
    g_pool = d.device
                 .createDescriptorPool({.maxSets = 1,
                                        .poolSizeCount = static_cast<u32>(sizes.size()),
                                        .pPoolSizes = sizes.data()},
                                       nullptr, dl)
                 .value;
    if (!g_set_layout || !g_pool) {
        return false;
    }
    const auto [result, sets] = d.device.allocateDescriptorSets(
        {.descriptorPool = g_pool, .descriptorSetCount = 1, .pSetLayouts = &g_set_layout}, dl);
    if (result != vk::Result::eSuccess) {
        return false;
    }
    g_set = sets[0];
    std::array<vk::DescriptorImageInfo, 4> samplers;
    for (u32 i = 0; i < samplers.size(); i++) {
        samplers[i] = {.sampler = g_samplers[i]};
    }
    const vk::WriteDescriptorSet write{.dstSet = g_set,
                                       .dstBinding = 2,
                                       .descriptorCount = static_cast<u32>(samplers.size()),
                                       .descriptorType = vk::DescriptorType::eSampler,
                                       .pImageInfo = samplers.data()};
    d.device.updateDescriptorSets(write, {}, dl);
    return true;
}

} // namespace

bool Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    g_module_base = module_base;
    const auto ok = [](Hooks::Result r) {
        return r == Hooks::Result::Hooked || r == Hooks::Result::Chained;
    };
    if (!ok(Hooks::ObserveEntry(module_base, Pass, c, capacity, &OnPass, 0)) ||
        !ok(Hooks::ObserveReturn(module_base, Pass, c, capacity, &OnPassEnd, 0)) ||
        !ok(Hooks::ObserveEntry(module_base, DrawIndexed, c, capacity, &OnDraw, 0)) ||
        !ok(Hooks::ObserveEntry(module_base, DistortionPass, c, capacity, &OnDistortionPass, 0)) ||
        !ok(Hooks::ObserveReturn(module_base, DistortionPass, c, capacity, &OnDistortionPassEnd,
                                 0))) {
        LOG_ERROR(Render_Vulkan, "GRRport: the particle pass is not the expected code");
        return false;
    }
    return true;
}

void Begin(u8* slot, Scene::Header* header) {
    g_slot = slot;
    g_header = header;
    g_active = false;
}

void Rebind(vk::Buffer ring) {
    const vk::DescriptorBufferInfo draws{ring, 0,
                                         Scene::MaxParticleDraws * sizeof(Scene::ParticleDraw)};
    const vk::DescriptorBufferInfo data{ring, 0, Scene::ParticleWords * 4ull};
    const std::array writes{
        vk::WriteDescriptorSet{.dstSet = g_set,
                               .dstBinding = 0,
                               .descriptorCount = 1,
                               .descriptorType = vk::DescriptorType::eStorageBufferDynamic,
                               .pBufferInfo = &draws},
        vk::WriteDescriptorSet{.dstSet = g_set,
                               .dstBinding = 1,
                               .descriptorCount = 1,
                               .descriptorType = vk::DescriptorType::eStorageBufferDynamic,
                               .pBufferInfo = &data},
    };
    g_device->device.updateDescriptorSets(writes, {}, g_device->dispatch);
}

void BindCopy(vk::ImageView copy) {
    const vk::DescriptorImageInfo info{
        .imageView = copy,
        .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
    };
    const vk::WriteDescriptorSet write{.dstSet = g_set,
                                       .dstBinding = 3,
                                       .descriptorCount = 1,
                                       .descriptorType = vk::DescriptorType::eSampledImage,
                                       .pImageInfo = &info};
    g_device->device.updateDescriptorSets(write, {}, g_device->dispatch);
}

bool Create(const Device& device, vk::RenderPass overlay_pass, vk::RenderPass half_pass) {
    g_device = &device;
    const auto& dl = device.dispatch;
    // The game's filter: it keeps the lines of a streak, a long thin square, and their ends.
    const float anisotropy =
        std::min(16.0f, device.gpu.getProperties(dl).limits.maxSamplerAnisotropy);
    // By Scene::ScreenSampler bits: repeated or clamped, filtered or by point.
    for (u32 bits = 0; bits < g_samplers.size(); bits++) {
        const vk::Filter filter =
            (bits & Scene::ScreenSamplerPoint) != 0 ? vk::Filter::eNearest : vk::Filter::eLinear;
        const vk::SamplerAddressMode mode = (bits & Scene::ScreenSamplerClamp) != 0
                                                ? vk::SamplerAddressMode::eClampToEdge
                                                : vk::SamplerAddressMode::eRepeat;
        g_samplers[bits] = device.device
                               .createSampler(
                                   {
                                       .magFilter = filter,
                                       .minFilter = filter,
                                       .mipmapMode = vk::SamplerMipmapMode::eLinear,
                                       .addressModeU = mode,
                                       .addressModeV = mode,
                                       .addressModeW = mode,
                                       .anisotropyEnable = filter == vk::Filter::eLinear,
                                       .maxAnisotropy = anisotropy,
                                       .maxLod = VK_LOD_CLAMP_NONE,
                                   },
                                   nullptr, dl)
                               .value;
        if (!g_samplers[bits]) {
            return false;
        }
    }
    if (!CreateSet()) {
        return false;
    }
    const std::array set_layouts{Textures::SetLayout(), g_set_layout};
    g_layout = device.device
                   .createPipelineLayout({.setLayoutCount = static_cast<u32>(set_layouts.size()),
                                          .pSetLayouts = set_layouts.data()},
                                         nullptr, dl)
                   .value;
    if (!g_layout) {
        return false;
    }
    const vk::ShaderModule vertex = CreateModule(*g_device, GRR_PARTICLE_VERT);
    const vk::ShaderModule fragment = CreateModule(*g_device, GRR_PARTICLE_FRAG);
    const vk::ShaderModule half_fragment = CreateModule(*g_device, GRR_PARTICLE_HALF_FRAG);
    const vk::ShaderModule distortion = CreateModule(*g_device, GRR_PARTICLE_DISTORTION_FRAG);
    bool built = vertex && fragment && half_fragment && distortion;
    for (u32 blend = 0; built && blend < Scene::ParticleBlends; blend++) {
        g_pipelines[blend] =
            CreatePipeline(vertex, fragment, Attachment(BlendControls[blend]), overlay_pass);
        built = static_cast<bool>(g_pipelines[blend]);
        if (const auto& half = HalfBlends[blend]; built && half) {
            g_half_pipelines[blend] =
                CreatePipeline(vertex, half_fragment, HalfAttachment(*half), half_pass, &*half);
            built = static_cast<bool>(g_half_pipelines[blend]);
        }
    }
    // Over the scene by the alpha, the scene's alpha kept (FUN_00672ea0's blend 4, 5, 0, 1).
    if (built) {
        g_distortion_pipeline = CreatePipeline(
            vertex, distortion,
            {
                .blendEnable = VK_TRUE,
                .srcColorBlendFactor = vk::BlendFactor::eSrcAlpha,
                .dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha,
                .colorBlendOp = vk::BlendOp::eAdd,
                .srcAlphaBlendFactor = vk::BlendFactor::eZero,
                .dstAlphaBlendFactor = vk::BlendFactor::eOne,
                .alphaBlendOp = vk::BlendOp::eAdd,
                .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                                  vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA,
            },
            overlay_pass);
        built = static_cast<bool>(g_distortion_pipeline);
    }
    device.device.destroyShaderModule(vertex, nullptr, dl);
    device.device.destroyShaderModule(fragment, nullptr, dl);
    device.device.destroyShaderModule(half_fragment, nullptr, dl);
    device.device.destroyShaderModule(distortion, nullptr, dl);
    if (!built) {
        LOG_ERROR(Render_Vulkan, "GRRport: no pipelines for the particles");
    }
    return built;
}

vk::PipelineColorBlendAttachmentState HalfAttachment(const HalfBlend& blend) {
    return {
        .blendEnable = VK_TRUE,
        .srcColorBlendFactor = vk::BlendFactor::eOne,
        .dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha,
        .colorBlendOp = blend.colour,
        .srcAlphaBlendFactor = vk::BlendFactor::eZero,
        .dstAlphaBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha,
        .alphaBlendOp = vk::BlendOp::eAdd,
        .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                          vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA,
    };
}

vk::SpecializationInfo HalfConstants(const HalfBlend& blend) {
    static constexpr std::array entries{
        vk::SpecializationMapEntry{0, offsetof(HalfBlend, scene_share), sizeof(float)},
        vk::SpecializationMapEntry{1, offsetof(HalfBlend, ink_share), sizeof(float)},
    };
    return {.mapEntryCount = static_cast<u32>(entries.size()),
            .pMapEntries = entries.data(),
            .dataSize = sizeof(blend),
            .pData = &blend};
}

bool FitHalf(const SceneRing::Packet& packet) {
    bool any = false;
    for (const Scene::ParticleDraw& draw : SceneRing::ListsOf(packet.slot).particle_draws) {
        if (draw.program <= Scene::ParticleAlphaStep && draw.blend < Scene::ParticleBlends) {
            if (!HalfBlends[draw.blend]) {
                return false;
            }
            any = true;
        }
    }
    return any;
}

void Record(vk::CommandBuffer cmd, const SceneRing::Packet& packet, u32 program, bool half) {
    const Scene::Header& header = *packet.header;
    if (header.particle_draws == 0) {
        return;
    }
    const auto& dl = g_device->dispatch;
    const std::array sets{Textures::Set(), g_set};
    const std::array dynamic{static_cast<u32>(packet.offset + header.layout.particle_draws),
                             static_cast<u32>(packet.offset + header.layout.particle_data)};
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, g_layout, 0, sets, dynamic, dl);
    const auto& draws = SceneRing::ListsOf(packet.slot).particle_draws;
    const bool distortion = program != Scene::ParticlePlain;
    if (distortion) {
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, g_distortion_pipeline, dl);
    }
    u32 bound = Scene::ParticleBlends;
    for (u32 i = 0; i < draws.size(); i++) {
        const Scene::ParticleDraw& draw = draws[i];
        if (draw.blend >= Scene::ParticleBlends ||
            (distortion ? draw.program != program : draw.program > Scene::ParticleAlphaStep)) {
            continue;
        }
        if (!distortion && draw.blend != bound) {
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics,
                             (half ? g_half_pipelines : g_pipelines)[draw.blend], dl);
            bound = draw.blend;
        }
        cmd.draw(draw.quads * QuadIndexCount, 1, 0, i, dl);
    }
}

} // namespace GrrPort::Grr::Particles
