// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cstring>
#include <span>
#include <string_view>

#include "common/logging/log.h"
#include "video_core/grrport/grr/particles.h"
#include "video_core/grrport/grr/shaders/grr_particle_frag.h"
#include "video_core/grrport/grr/shaders/grr_particle_vert.h"
#include "video_core/grrport/grr/textures.h"
#include "video_core/grrport/hooks.h"

namespace GrrPort::Grr::Particles {

namespace {

// The particle pass (FUN_006a6570, from FUN_00674930 with the frame packet's +0x4930) and the
// device wrapper's indexed draw, FUN_004142c0(device, primitive, first index, count, instances),
// which draws nothing while +0xb98 is set.
constexpr Hooks::Entry Pass{0x6a6570, 6, Hooks::FramePrologue};
constexpr Hooks::Entry DrawIndexed{0x4142c0, 6, Hooks::FramePrologue};
constexpr u64 ImageBase = 0x400000;
// The device's state as Screen reads it: CB_BLEND0_CONTROL, the index buffer object, the vertex
// binding and its V#s, slot 0's texture object and S#, the programs.
constexpr u64 DeviceBlend = 0x180;
constexpr u64 DeviceIndexBuffer = 0x250;
constexpr u64 DeviceVertexBinding = 0x258;
constexpr u64 BindingSharps = 0x18;
constexpr u64 DeviceTextures = 0x4f8;
constexpr u64 DeviceSamplers = 0xa84;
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
// The two pixel programs met, and whether each steps the alpha (JfParticle_AS_fso).
std::array<u64, 2> g_pixel_programs{};
std::array<bool, 2> g_alpha_step{};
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

// Whether the pixel program is one of JfParticle's two drawn here, and whether it steps the alpha.
bool PixelProgram(u64 program, bool& alpha_step) {
    for (u32 i = 0; i < g_pixel_programs.size(); i++) {
        if (g_pixel_programs[i] == program) {
            alpha_step = g_alpha_step[i];
            return true;
        }
    }
    const std::string_view name = Name(program);
    if (name != "JfParticle_fso" && name != "JfParticle_AS_fso") {
        return false;
    }
    alpha_step = name == "JfParticle_AS_fso";
    for (u32 i = 0; i < g_pixel_programs.size(); i++) {
        if (g_pixel_programs[i] == 0) {
            g_pixel_programs[i] = program;
            g_alpha_step[i] = alpha_step;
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
    bool alpha_step = false;
    if (vertex_program != Global(VertexProgram) ||
        !PixelProgram(Read<u64>(device + DevicePixelProgram), alpha_step)) {
        return LostProgram;
    }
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
    const u32 texture = Textures::Find(Read<u64>(device + DeviceTextures));
    if (texture == 0) {
        return LostTexture;
    }
    const auto found = std::ranges::find(BlendControls, Read<u32>(device + DeviceBlend));
    if (found == BlendControls.end()) {
        return LostBlend;
    }
    const u32 vertex_words = quads * QuadVertices * Scene::ParticleVertexWords;
    if (header.particle_draws == Scene::MaxParticleDraws ||
        header.particle_words + vertex_words + Scene::ParticleConstantWords >
            Scene::ParticleWords) {
        return LostRoom;
    }
    const auto words = Read<std::array<u32, 3>>(device + DeviceSamplers);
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
        .alpha_step = alpha_step ? 1u : 0u,
        .blend = static_cast<u32>(found - BlendControls.begin()),
        .scale = Read<float>(Global(ColourScale)),
    };
    std::memcpy(g_slot + header.layout.particle_draws + header.particle_draws * sizeof(draw), &draw,
                sizeof(draw));
    header.particle_draws++;
    g_quads += quads;
    return Kept;
}

void PS4_SYSV_ABI OnPass(u32, const Hooks::Registers*, u64) {
    g_active = g_slot != nullptr;
    g_quads = 0;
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

// The game's blend factors and functions (CB_BLEND0_CONTROL's) as Vulkan's.
vk::BlendFactor Factor(u32 factor) {
    constexpr std::array factors{
        vk::BlendFactor::eZero,     vk::BlendFactor::eOne,
        vk::BlendFactor::eSrcColor, vk::BlendFactor::eOneMinusSrcColor,
        vk::BlendFactor::eSrcAlpha, vk::BlendFactor::eOneMinusSrcAlpha,
        vk::BlendFactor::eDstAlpha, vk::BlendFactor::eOneMinusDstAlpha,
        vk::BlendFactor::eDstColor, vk::BlendFactor::eOneMinusDstColor,
    };
    return factors[factor];
}
vk::BlendOp Operation(u32 function) {
    constexpr std::array operations{vk::BlendOp::eAdd, vk::BlendOp::eSubtract, vk::BlendOp::eMin,
                                    vk::BlendOp::eMax, vk::BlendOp::eReverseSubtract};
    return operations[function];
}

vk::Pipeline CreatePipeline(vk::ShaderModule vertex, vk::ShaderModule fragment, u32 control,
                            vk::RenderPass pass) {
    const auto& dl = g_device->dispatch;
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
    const vk::PipelineColorBlendAttachmentState attachment{
        .blendEnable = VK_TRUE,
        .srcColorBlendFactor = Factor(control & 0x1f),
        .dstColorBlendFactor = Factor((control >> 8) & 0x1f),
        .colorBlendOp = Operation((control >> 5) & 7),
        .srcAlphaBlendFactor = Factor((control >> 16) & 0x1f),
        .dstAlphaBlendFactor = Factor((control >> 24) & 0x1f),
        .alphaBlendOp = Operation((control >> 21) & 7),
        .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                          vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA,
    };
    const vk::PipelineColorBlendStateCreateInfo blend_state{.attachmentCount = 1,
                                                            .pAttachments = &attachment};
    const std::array dynamic{vk::DynamicState::eViewport, vk::DynamicState::eScissor};
    const vk::PipelineDynamicStateCreateInfo dynamic_state{
        .dynamicStateCount = static_cast<u32>(dynamic.size()), .pDynamicStates = dynamic.data()};
    const auto [result, pipeline] =
        g_device->device.createGraphicsPipeline({},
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
    return result == vk::Result::eSuccess ? pipeline : vk::Pipeline{};
}

vk::ShaderModule CreateModule(std::span<const u32> code) {
    return g_device->device
        .createShaderModule({.codeSize = code.size_bytes(), .pCode = code.data()}, nullptr,
                            g_device->dispatch)
        .value;
}

// The set the programs read: the draws and the data (both at the packet's offset), and the
// samplers by ScreenSampler bits.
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
    };
    g_set_layout =
        d.device
            .createDescriptorSetLayout(
                {.bindingCount = static_cast<u32>(bindings.size()), .pBindings = bindings.data()},
                nullptr, dl)
            .value;
    const std::array sizes{
        vk::DescriptorPoolSize{vk::DescriptorType::eStorageBufferDynamic, 2},
        vk::DescriptorPoolSize{vk::DescriptorType::eSampler, 4},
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
        !ok(Hooks::ObserveEntry(module_base, DrawIndexed, c, capacity, &OnDraw, 0))) {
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

bool Create(const Device& device, vk::RenderPass overlay_pass) {
    g_device = &device;
    const auto& dl = device.dispatch;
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
    const vk::ShaderModule vertex = CreateModule(GRR_PARTICLE_VERT);
    const vk::ShaderModule fragment = CreateModule(GRR_PARTICLE_FRAG);
    bool built = vertex && fragment;
    for (u32 blend = 0; built && blend < Scene::ParticleBlends; blend++) {
        g_pipelines[blend] = CreatePipeline(vertex, fragment, BlendControls[blend], overlay_pass);
        built = static_cast<bool>(g_pipelines[blend]);
    }
    device.device.destroyShaderModule(vertex, nullptr, dl);
    device.device.destroyShaderModule(fragment, nullptr, dl);
    if (!built) {
        LOG_ERROR(Render_Vulkan, "GRRport: no pipelines for the particles");
    }
    return built;
}

void Record(vk::CommandBuffer cmd, const Scene::Header& header, const u8* slot, u64 offset) {
    if (header.particle_draws == 0 || header.particle_draws > Scene::MaxParticleDraws) {
        return;
    }
    const auto& dl = g_device->dispatch;
    const std::array sets{Textures::Set(), g_set};
    const std::array dynamic{static_cast<u32>(offset + header.layout.particle_draws),
                             static_cast<u32>(offset + header.layout.particle_data)};
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, g_layout, 0, sets, dynamic, dl);
    std::array<Scene::ParticleDraw, Scene::MaxParticleDraws> draws;
    std::memcpy(draws.data(), slot + header.layout.particle_draws,
                header.particle_draws * sizeof(Scene::ParticleDraw));
    u32 bound = Scene::ParticleBlends;
    for (u32 i = 0; i < header.particle_draws; i++) {
        const Scene::ParticleDraw& draw = draws[i];
        if (draw.blend >= Scene::ParticleBlends) {
            continue;
        }
        if (draw.blend != bound) {
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, g_pipelines[draw.blend], dl);
            bound = draw.blend;
        }
        cmd.draw(draw.quads * QuadIndexCount, 1, 0, i, dl);
    }
}

} // namespace GrrPort::Grr::Particles
