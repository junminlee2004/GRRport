// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>

#include "common/logging/log.h"
#include "video_core/grrport/grr/screen.h"
#include "video_core/grrport/grr/shaders/grr_screen_frag.h"
#include "video_core/grrport/grr/shaders/grr_screen_mask_frag.h"
#include "video_core/grrport/grr/shaders/grr_screen_vert.h"
#include "video_core/grrport/grr/textures.h"
#include "video_core/grrport/hooks.h"

namespace GrrPort::Grr::Screen {

namespace {

// The executable's addresses assume this base.
constexpr u64 ImageBase = 0x400000;

// The device wrapper's draws: FUN_00413d30(device, primitive, first vertex, count) and
// FUN_004142c0(device, primitive, first index, count, instances), which draw nothing while
// +0xb98 is set or without a vertex program.
constexpr Hooks::Entry Draw{0x413d30, 6, Hooks::FramePrologue};
constexpr Hooks::Entry DrawIndexed{0x4142c0, 6, Hooks::FramePrologue};
// The graphics system and its back buffers: target objects of 0x78 bytes from +0x320, their
// colour registers at +0x18; FUN_004162f0 makes the one at index +0x2874 the 2D pass's target.
constexpr u64 Graphics = 0x22a9c50;
constexpr u64 BackBufferIndex = 0x2874;
constexpr u64 BackBuffers = 0x320;
constexpr u64 BackBufferBytes = 0x78;
constexpr u64 TargetColour = 0x18;
// The texture (FUN_00416180 of the 1920 x 1080 sRGB target 0x22d3a88, FUN_00467370) the 3D frame
// ends in, which the 2D pass's first quad (ScreenTexture_fso) puts on the back buffer: the
// composite already fills the screen's target with it.
constexpr u64 FrameTexture = 0x22d3b18;
// The device's state as its flush (FUN_00413dd0) sends it: CB_BLEND0_CONTROL; the viewport's x,
// y, width and height (FUN_004137b0); the colour target's registers (CB_COLOR_BASE, then
// CB_COLOR_INFO fifth), which +0x1e0 points at while there is one; the index buffer object, whose
// first word points at its address and size, with 32-bit indices when +0xc is set; the vertex
// binding, its V#s from +0x18; by slot, the texture objects, their T#s and S#s; the programs.
constexpr u64 DeviceBlend = 0x180;
constexpr u64 DeviceViewport = 0x1c8;
constexpr u64 DeviceColourTarget = 0x1e0;
constexpr u64 DeviceColourRegisters = 0x1f0;
constexpr u64 ColourInfo = 0x10;
constexpr u64 DeviceIndexBuffer = 0x250;
constexpr u64 IndexBufferWide = 0xc;
constexpr u64 IndexRecordBytes = 0x8;
constexpr u64 DeviceVertexBinding = 0x258;
constexpr u64 BindingSharps = 0x18;
constexpr u64 DeviceTextures = 0x4f8;
constexpr u64 DeviceTextureSharps = 0x684;
constexpr u64 TextureSharpBytes = 0x20;
constexpr u64 DeviceSamplers = 0xa84;
constexpr u64 DeviceVertexProgram = 0xb88;
constexpr u64 DevicePixelProgram = 0xb90;
constexpr u64 DeviceNoDraw = 0xb98;
// A program object's name, and its own constants, which FUN_00417e00 writes and FUN_00418620
// sends with each draw: their block's index (~0 without), their size in bytes and their memory.
constexpr u64 ProgramName = 0x8;
constexpr u64 ProgramBlock = 0x100;
constexpr u64 ProgramBlockBytes = 0x104;
constexpr u64 ProgramBlockData = 0x318;
constexpr u32 MaxBlockBytes = 1024;
constexpr u32 MaxNameBytes = 64;
// CB_COLOR_INFO's format field, and COLOR_8.
constexpr u32 FormatShift = 2;
constexpr u32 FormatMask = 0x1f;
constexpr u32 Colour8 = 1;
// VGT_PRIMITIVE_TYPE.
constexpr u32 PrimitiveMask = 0x3f;
constexpr u32 TriangleList = 4;
constexpr u32 TriangleStrip = 6;
// CB_BLEND0_CONTROL's enable bit and the blends' values (Scene::ScreenBlend*).
constexpr u32 BlendEnable = 1u << 30;
constexpr std::array<u32, Scene::ScreenBlends> BlendControls{0,          0x61000501, 0x41000501,
                                                             0x61000200, 0x41000504, 0x61000504};
// An S#'s CLAMP_X, 0 when it repeats.
constexpr u32 SamplerClampX = 7;

// What a draw reads of a V#: its base, stride, records, and its data and number formats.
struct Stream {
    u64 base;
    u32 stride;
    u32 records;
    u32 data_format;
    u32 number_format;
};
// BUF_DATA_FORMAT 32_32_32, 32_32 and 32_32_32_32, and BUF_NUM_FORMAT_FLOAT.
constexpr u32 Float3 = 13;
constexpr u32 Float2 = 11;
constexpr u32 Float4 = 14;
constexpr u32 FloatNumbers = 7;

// The vertex programs in Scene::ScreenVertex*'s order, with the V# each reads for the position,
// the texture coordinates and the colour (NoSlot without), and those attributes' formats.
constexpr u32 NoSlot = ~0u;
struct VertexProgram {
    std::string_view name;
    std::array<u32, 3> slots;
};
constexpr std::array<VertexProgram, 4> VertexPrograms{{
    {"Screen2DColor_vso", {0, 1, 2}},
    {"ComicDemo2DColor_vso", {0, NoSlot, 1}},
    {"ComicDemo3DMap1Color_vso", {0, 1, 2}},
    {"ComicDemo3D_vso", {0, NoSlot, NoSlot}},
}};
constexpr std::array<u32, 3> AttributeFormats{Float3, Float2, Float4};
constexpr std::array<u32, 3> AttributeBytes{12, 8, 16};
constexpr u32 NoAttribute = 0xff;

struct PixelProgram {
    std::string_view name;
    u32 id;
};
constexpr u32 Colmat = Scene::ScreenPixelColmat;
constexpr u32 Masked = Scene::ScreenPixelMasked;
constexpr u32 Scissor = Scene::ScreenPixelScissor;
constexpr std::array<PixelProgram, 20> PixelPrograms{{
    {"ScreenColor_fso", Scene::ScreenPixelColour},
    {"ScreenTexture_fso", Scene::ScreenPixelTexture},
    {"ScreenTextureGamma_fso", Scene::ScreenPixelTextureGamma},
    {"ComicDemoColor_fso", Scene::ScreenPixelComicColour},
    {"ComicDemoColorColmat_fso", Scene::ScreenPixelComicColour | Colmat},
    {"ComicDemoColorMasked_fso", Scene::ScreenPixelComicColour | Masked},
    {"ComicDemoColorMaskedColmat_fso", Scene::ScreenPixelComicColour | Masked | Colmat},
    {"ComicDemoMap1Bicubic_fso", Scene::ScreenPixelMap1},
    {"ComicDemoMap1ColmatBicubic_fso", Scene::ScreenPixelMap1 | Colmat},
    {"ComicDemoMap1MaskedBicubic_fso", Scene::ScreenPixelMap1 | Masked},
    {"ComicDemoMap1MaskedColmatBicubic_fso", Scene::ScreenPixelMap1 | Masked | Colmat},
    {"ComicDemoRamp_fso", Scene::ScreenPixelRamp},
    {"ComicDemoRampColmat_fso", Scene::ScreenPixelRamp | Colmat},
    {"ComicDemoRampMasked_fso", Scene::ScreenPixelRamp | Masked},
    {"ComicDemoRampMaskedColmat_fso", Scene::ScreenPixelRamp | Masked | Colmat},
    {"ComicDemoText_fso", Scene::ScreenPixelText},
    {"ComicDemoTextMasked_fso", Scene::ScreenPixelText | Masked},
    {"ComicDemoTextScissor_fso", Scene::ScreenPixelText | Scissor},
    {"ComicDemoTextMaskedScissor_fso", Scene::ScreenPixelText | Masked | Scissor},
    {"ComicDemoMask_fso", Scene::ScreenPixelMask},
}};
constexpr u32 Unknown = ~0u;

// Why a draw is left out.
enum Lost : u32 {
    LostProgram,
    LostTarget,
    LostPrimitive,
    LostBlend,
    LostVertices,
    LostConstants,
    LostTexture,
    LostRoom,
    LostReasons,
};
// A draw written into the slot, and the 3D frame's quad, which the composite stands for.
constexpr Lost Kept = LostReasons;
constexpr Lost Composited = static_cast<Lost>(LostReasons + 1);
constexpr u32 ReportPasses = 600;
constexpr u32 LoggedNames = 32;

template <typename T>
T Read(u64 address) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(T));
    return value;
}

// The game's render thread only.
u64 g_module_base = 0;
bool g_active = false;
u8* g_slot = nullptr;
Scene::Header* g_header = nullptr;
// The 2D passes so far; the frame's back buffer (CB_COLOR_BASE), and the comic's mask as its
// T# holds it, once a draw has drawn into it.
u64 g_passes = 0;
u32 g_back_buffer = 0;
u64 g_mask = 0;
// The programs met, by object: the name they had and what they are.
struct Known {
    u64 name;
    u32 id;
};
std::unordered_map<u64, Known> g_vertex_programs;
std::unordered_map<u64, Known> g_pixel_programs;
u32 g_logged_names = 0;
// Since the last report.
std::array<u32, LostReasons> g_lost{};
u32 g_peak_draws = 0;
u32 g_peak_words = 0;

std::string ReadName(u64 name) {
    std::string text;
    for (u32 i = 0; name != 0 && i < MaxNameBytes; i++) {
        const char c = Read<char>(name + i);
        if (c == 0) {
            break;
        }
        text += c;
    }
    return text;
}

// The id of a program object, by its name: its index in VertexPrograms, or its PixelProgram id.
u32 Resolve(u64 program, bool vertex) {
    if (program == 0) {
        return Unknown;
    }
    auto& known = vertex ? g_vertex_programs : g_pixel_programs;
    const u64 name = Read<u64>(program + ProgramName);
    const auto [it, inserted] = known.try_emplace(program);
    if (!inserted && it->second.name == name) {
        return it->second.id;
    }
    const std::string text = ReadName(name);
    u32 id = Unknown;
    if (vertex) {
        const auto found = std::ranges::find(VertexPrograms, text, &VertexProgram::name);
        id = found != VertexPrograms.end() ? static_cast<u32>(found - VertexPrograms.begin())
                                           : Unknown;
    } else {
        const auto found = std::ranges::find(PixelPrograms, text, &PixelProgram::name);
        id = found != PixelPrograms.end() ? found->id : Unknown;
    }
    it->second = {name, id};
    if (id == Unknown && g_logged_names < LoggedNames) {
        g_logged_names++;
        LOG_INFO(Render_Vulkan, "GRRport: 2D pass: {} program {} not drawn",
                 vertex ? "vertex" : "pixel", text.empty() ? "(unnamed)" : text);
    }
    return id;
}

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

// A program's own constants: where they lie and their size, 0 bytes without.
struct Block {
    u64 data;
    u32 bytes;
};
Block ReadBlock(u64 program) {
    if (Read<u32>(program + ProgramBlock) == ~0u) {
        return {};
    }
    return {Read<u64>(program + ProgramBlockData), Read<u32>(program + ProgramBlockBytes)};
}

u32 Words(u64 bytes) {
    return static_cast<u32>((bytes + 3) / 4);
}

// Copies bytes at address into the 2D data, whose room the caller checked; returns their word.
u32 Append(u64 address, u64 bytes) {
    Scene::Header& header = *g_header;
    const u32 first = header.screen_words;
    if (bytes != 0) {
        std::memcpy(g_slot + Scene::ScreenDataOffset + first * 4ull,
                    reinterpret_cast<const void*>(address), bytes);
    }
    header.screen_words += Words(bytes);
    return first;
}

u16 Clamp16(s64 value) {
    return static_cast<u16>(std::clamp<s64>(value, 0, 0xffff));
}

// Writes the draw the device is making into the slot, or says why it is left out.
Lost Capture(u64 device, bool indexed, u32 primitive, u32 first, u32 count) {
    Scene::Header& header = *g_header;
    if (header.screen_draws == Scene::MaxScreenDraws) {
        return LostRoom;
    }
    const u64 vertex_program = Read<u64>(device + DeviceVertexProgram);
    const u64 pixel_program = Read<u64>(device + DevicePixelProgram);
    const u32 vertex = Resolve(vertex_program, true);
    const u32 pixel = Resolve(pixel_program, false);
    if (vertex == Unknown || pixel == Unknown) {
        return LostProgram;
    }
    const u32 kind = pixel & 0xf;

    // The back buffer, or the comic's mask, the 8-bit target ComicDemoMask_fso draws into.
    if (Read<u64>(device + DeviceColourTarget) == 0) {
        return LostTarget;
    }
    const u32 base = Read<u32>(device + DeviceColourRegisters);
    const u32 info = Read<u32>(device + DeviceColourRegisters + ColourInfo);
    u32 target = Scene::ScreenTargetBack;
    if (base != g_back_buffer) {
        if (((info >> FormatShift) & FormatMask) != Colour8 || kind != Scene::ScreenPixelMask) {
            return LostTarget;
        }
        target = Scene::ScreenTargetMask;
        g_mask = u64{base} << 8;
    } else if (kind == Scene::ScreenPixelMask) {
        return LostTarget;
    }

    const u32 control = Read<u32>(device + DeviceBlend);
    u32 blend = Scene::ScreenBlendNone;
    if ((control & BlendEnable) != 0) {
        const auto found = std::ranges::find(BlendControls, control);
        if (found == BlendControls.end() || target == Scene::ScreenTargetMask) {
            return LostBlend;
        }
        blend = static_cast<u32>(found - BlendControls.begin());
    }

    const u32 type = primitive & PrimitiveMask;
    if ((type != TriangleList && type != TriangleStrip) || count < 3) {
        return LostPrimitive;
    }
    const bool strip = type == TriangleStrip;

    // The vertices: one stride for every attribute, each at its offset in the vertex.
    const u64 binding = Read<u64>(device + DeviceVertexBinding);
    if (binding == 0) {
        return LostVertices;
    }
    const VertexProgram& program = VertexPrograms[vertex];
    const Stream position = ReadStream(binding + BindingSharps + 16ull * program.slots[0]);
    const u32 stride = position.stride;
    if (stride == 0 || stride % 4 != 0 || position.base % 4 != 0) {
        return LostVertices;
    }
    u32 attributes = 0;
    for (u32 a = 0; a < program.slots.size(); a++) {
        u32 word = NoAttribute;
        if (program.slots[a] != NoSlot) {
            const Stream s = ReadStream(binding + BindingSharps + 16ull * program.slots[a]);
            const u64 offset = s.base - position.base;
            if (s.base < position.base || s.stride != stride || offset % 4 != 0 ||
                offset + AttributeBytes[a] > stride || s.data_format != AttributeFormats[a] ||
                s.number_format != FloatNumbers) {
                return LostVertices;
            }
            word = static_cast<u32>(offset / 4);
        }
        attributes |= word << (8 * a);
    }
    u64 indices = 0;
    u32 index_bytes = 0;
    u32 vertices = count;
    u64 vertex_data = position.base + u64{first} * stride;
    if (indexed) {
        const u64 buffer = Read<u64>(device + DeviceIndexBuffer);
        const u64 record = buffer != 0 ? Read<u64>(buffer) : 0;
        if (record == 0) {
            return LostVertices;
        }
        index_bytes = Read<u32>(buffer + IndexBufferWide) != 0 ? 4 : 2;
        const u64 address = Read<u64>(record);
        if (address == 0 ||
            (u64{first} + count) * index_bytes > Read<u32>(record + IndexRecordBytes)) {
            return LostVertices;
        }
        indices = address + u64{first} * index_bytes;
        u32 highest = 0;
        for (u32 i = 0; i < count; i++) {
            highest = std::max(highest, index_bytes == 4 ? Read<u32>(indices + i * 4ull)
                                                         : u32{Read<u16>(indices + i * 2ull)});
        }
        vertices = highest + 1;
        vertex_data = position.base;
        if (vertices > position.records) {
            return LostVertices;
        }
    } else if (u64{first} + count > position.records) {
        return LostVertices;
    }

    const Block vertex_block = ReadBlock(vertex_program);
    const Block pixel_block = ReadBlock(pixel_program);
    if (vertex_block.bytes > MaxBlockBytes || pixel_block.bytes > MaxBlockBytes ||
        (vertex_block.bytes != 0 && vertex_block.data == 0) ||
        (pixel_block.bytes != 0 && pixel_block.data == 0)) {
        return LostConstants;
    }

    // The texture the program samples, and the mask a Masked program reads.
    u32 texture = 0;
    u32 clamp = 0;
    if (kind == Scene::ScreenPixelTexture || kind == Scene::ScreenPixelTextureGamma ||
        kind == Scene::ScreenPixelMap1 || kind == Scene::ScreenPixelText) {
        const u64 object = Read<u64>(device + DeviceTextures);
        if (object == g_module_base + FrameTexture - ImageBase) {
            return Composited;
        }
        if (object != 0) {
            texture = Textures::Find(object);
            if (texture == 0) {
                texture = Textures::FindRuntime(object, g_passes);
            }
        }
        if (texture == 0) {
            return LostTexture;
        }
        clamp = (Read<u32>(device + DeviceSamplers) & SamplerClampX) != 0 ? 1 : 0;
    }
    if ((pixel & Masked) != 0) {
        const u32 slot = kind == Scene::ScreenPixelMap1 || kind == Scene::ScreenPixelText ? 1 : 0;
        const auto sharp =
            Read<std::array<u32, 2>>(device + DeviceTextureSharps + TextureSharpBytes * slot);
        if (g_mask == 0 || ((sharp[0] | (u64{sharp[1] & 0xff} << 32)) << 8) != g_mask) {
            return LostTexture;
        }
    }

    const u64 words = u64{Words(u64{count} * index_bytes)} + Words(u64{vertices} * stride) +
                      Words(vertex_block.bytes) + Words(pixel_block.bytes);
    if (header.screen_words + words > Scene::ScreenWords) {
        return LostRoom;
    }
    const u32 index_word = indexed ? Append(indices, u64{count} * index_bytes) : 0;
    const u32 vertex_word = Append(vertex_data, u64{vertices} * stride);
    const u32 vertex_constants = Append(vertex_block.data, vertex_block.bytes);
    const u32 pixel_constants = Append(pixel_block.data, pixel_block.bytes);

    const Scene::ScreenDraw draw{
        .programs = vertex | (pixel << 8) | (strip ? Scene::ScreenStrip : 0u) |
                    (indexed ? Scene::ScreenIndexed : 0u) |
                    (index_bytes == 4 ? Scene::ScreenIndex32 : 0u),
        .vertices = vertex_word,
        .stride = stride / 4,
        .attributes = attributes,
        .indices = index_word,
        .vertex_constants = vertex_constants,
        .pixel_constants = pixel_constants,
        .texture = texture,
        .clamp = clamp,
    };
    const auto viewport = Read<std::array<s32, 4>>(device + DeviceViewport);
    const Scene::ScreenCall call{
        .count = strip ? 3 * (count - 2) : count,
        .target = static_cast<u8>(target),
        .blend = static_cast<u8>(blend),
        .viewport = {Clamp16(viewport[0]), Clamp16(viewport[1]), Clamp16(viewport[2]),
                     Clamp16(viewport[3])},
    };
    const u32 n = header.screen_draws++;
    std::memcpy(g_slot + Scene::ScreenDrawsOffset + n * sizeof(draw), &draw, sizeof(draw));
    std::memcpy(g_slot + Scene::ScreenCallsOffset + n * sizeof(call), &call, sizeof(call));
    return Kept;
}

void PS4_SYSV_ABI OnDraw(u32 id, const Hooks::Registers* registers, u64) {
    if (!g_active) {
        return;
    }
    const u64 device = registers->rdi;
    // As the wrapper, which draws nothing then.
    if (Read<u64>(device + DeviceNoDraw) != 0 || Read<u64>(device + DeviceVertexProgram) == 0) {
        return;
    }
    const Lost lost = Capture(device, id == 1, static_cast<u32>(registers->rsi),
                              static_cast<u32>(registers->rdx), static_cast<u32>(registers->rcx));
    if (lost != Kept && lost != Composited) {
        g_lost[lost]++;
        g_header->lost_screen_draws++;
    }
}

void Report() {
    LOG_INFO(Render_Vulkan,
             "GRRport: 2D pass: peaks {} draws (room for {}) and {} words of data (room for {}); "
             "draws left out over the last {} passes: {} of other programs, {} into other "
             "targets, {} of other primitives, {} with other blends, {} with other vertices or "
             "indices, {} with constants past {} bytes, {} without a resident texture or the "
             "mask, {} without room",
             g_peak_draws, Scene::MaxScreenDraws, g_peak_words, Scene::ScreenWords, ReportPasses,
             g_lost[LostProgram], g_lost[LostTarget], g_lost[LostPrimitive], g_lost[LostBlend],
             g_lost[LostVertices], g_lost[LostConstants], MaxBlockBytes, g_lost[LostTexture],
             g_lost[LostRoom]);
    g_lost = {};
}

// Render thread only.
const Device* g_device = nullptr;
Image g_mask_target;
bool g_mask_cleared = false;
vk::RenderPass g_load_pass;
vk::RenderPass g_mask_pass;
vk::Framebuffer g_mask_framebuffer;
vk::Sampler g_mask_sampler;
vk::Sampler g_repeat_sampler;
vk::Sampler g_clamp_sampler;
vk::DescriptorSetLayout g_set_layout;
vk::DescriptorPool g_pool;
vk::DescriptorSet g_set;
vk::PipelineLayout g_layout;
std::array<vk::Pipeline, Scene::ScreenBlends> g_back_pipelines{};
vk::Pipeline g_mask_pipeline;

// screen.frag's push constants: 1 / the target's size, and the game's pixels per target pixel.
struct PushConstants {
    std::array<float, 4> pixel;
};

// A pass that draws over a target and keeps it, from and to the shader-read layout, after the
// earlier passes' writes and reads of the 2D targets, before the later ones'.
vk::RenderPass CreatePass(vk::Format format) {
    const auto& dl = g_device->dispatch;
    const vk::AttachmentDescription attachment{
        .format = format,
        .samples = vk::SampleCountFlagBits::e1,
        .loadOp = vk::AttachmentLoadOp::eLoad,
        .storeOp = vk::AttachmentStoreOp::eStore,
        .stencilLoadOp = vk::AttachmentLoadOp::eDontCare,
        .stencilStoreOp = vk::AttachmentStoreOp::eDontCare,
        .initialLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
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
    const auto stages = vk::PipelineStageFlagBits::eColorAttachmentOutput |
                        vk::PipelineStageFlagBits::eFragmentShader;
    const auto accesses = vk::AccessFlagBits::eColorAttachmentRead |
                          vk::AccessFlagBits::eColorAttachmentWrite |
                          vk::AccessFlagBits::eShaderRead;
    const std::array dependencies{
        vk::SubpassDependency{
            .srcSubpass = VK_SUBPASS_EXTERNAL,
            .dstSubpass = 0,
            .srcStageMask = stages,
            .dstStageMask = stages,
            .srcAccessMask = vk::AccessFlagBits::eColorAttachmentWrite,
            .dstAccessMask = accesses,
        },
        vk::SubpassDependency{
            .srcSubpass = 0,
            .dstSubpass = VK_SUBPASS_EXTERNAL,
            .srcStageMask = vk::PipelineStageFlagBits::eColorAttachmentOutput,
            .dstStageMask = stages,
            .srcAccessMask = vk::AccessFlagBits::eColorAttachmentWrite,
            .dstAccessMask = accesses,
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
            nullptr, dl)
        .value;
}

vk::Sampler CreateSampler(vk::Filter filter, vk::SamplerAddressMode address) {
    // The base level alone, as the game's S#s (MIP_FILTER none).
    return g_device->device
        .createSampler(
            {
                .magFilter = filter,
                .minFilter = filter,
                .mipmapMode = vk::SamplerMipmapMode::eNearest,
                .addressModeU = address,
                .addressModeV = address,
                .addressModeW = address,
                .maxLod = 0.0f,
            },
            nullptr, g_device->dispatch)
        .value;
}

bool CreateSet(vk::Buffer ring) {
    const auto& d = *g_device;
    const auto& dl = d.dispatch;
    const auto both = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment;
    const std::array bindings{
        vk::DescriptorSetLayoutBinding{0, vk::DescriptorType::eStorageBufferDynamic, 1, both},
        vk::DescriptorSetLayoutBinding{1, vk::DescriptorType::eStorageBufferDynamic, 1, both},
        vk::DescriptorSetLayoutBinding{2, vk::DescriptorType::eCombinedImageSampler, 1,
                                       vk::ShaderStageFlagBits::eFragment},
        vk::DescriptorSetLayoutBinding{3, vk::DescriptorType::eSampler, 1,
                                       vk::ShaderStageFlagBits::eFragment},
        vk::DescriptorSetLayoutBinding{4, vk::DescriptorType::eSampler, 1,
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
        vk::DescriptorPoolSize{vk::DescriptorType::eCombinedImageSampler, 1},
        vk::DescriptorPoolSize{vk::DescriptorType::eSampler, 2},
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
    const vk::DescriptorBufferInfo draws{ring, 0,
                                         Scene::MaxScreenDraws * sizeof(Scene::ScreenDraw)};
    const vk::DescriptorBufferInfo data{ring, 0, Scene::ScreenWords * 4ull};
    const vk::DescriptorImageInfo mask{
        .sampler = g_mask_sampler,
        .imageView = g_mask_target.view,
        .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
    };
    const vk::DescriptorImageInfo repeat{.sampler = g_repeat_sampler};
    const vk::DescriptorImageInfo clamp{.sampler = g_clamp_sampler};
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
        vk::WriteDescriptorSet{.dstSet = g_set,
                               .dstBinding = 2,
                               .descriptorCount = 1,
                               .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                               .pImageInfo = &mask},
        vk::WriteDescriptorSet{.dstSet = g_set,
                               .dstBinding = 3,
                               .descriptorCount = 1,
                               .descriptorType = vk::DescriptorType::eSampler,
                               .pImageInfo = &repeat},
        vk::WriteDescriptorSet{.dstSet = g_set,
                               .dstBinding = 4,
                               .descriptorCount = 1,
                               .descriptorType = vk::DescriptorType::eSampler,
                               .pImageInfo = &clamp},
    };
    d.device.updateDescriptorSets(writes, {}, dl);
    return true;
}

vk::PipelineColorBlendAttachmentState BlendState(u32 blend) {
    using Factor = vk::BlendFactor;
    vk::PipelineColorBlendAttachmentState state{
        .blendEnable = blend != Scene::ScreenBlendNone,
        .colorBlendOp = vk::BlendOp::eAdd,
        .alphaBlendOp = vk::BlendOp::eAdd,
        .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                          vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA,
    };
    // The target's alpha kept: Zero, One.
    const auto keep_alpha = [&state] {
        state.srcAlphaBlendFactor = Factor::eZero;
        state.dstAlphaBlendFactor = Factor::eOne;
    };
    switch (blend) {
    case Scene::ScreenBlendPremultiplied:
        state.srcColorBlendFactor = Factor::eOne;
        state.dstColorBlendFactor = Factor::eOneMinusSrcAlpha;
        keep_alpha();
        break;
    case Scene::ScreenBlendPremultipliedAlpha:
        state.srcColorBlendFactor = state.srcAlphaBlendFactor = Factor::eOne;
        state.dstColorBlendFactor = state.dstAlphaBlendFactor = Factor::eOneMinusSrcAlpha;
        break;
    case Scene::ScreenBlendMultiply:
        state.srcColorBlendFactor = Factor::eZero;
        state.dstColorBlendFactor = Factor::eSrcColor;
        keep_alpha();
        break;
    case Scene::ScreenBlendAlpha:
        state.srcColorBlendFactor = state.srcAlphaBlendFactor = Factor::eSrcAlpha;
        state.dstColorBlendFactor = state.dstAlphaBlendFactor = Factor::eOneMinusSrcAlpha;
        break;
    case Scene::ScreenBlendAlphaKept:
        state.srcColorBlendFactor = Factor::eSrcAlpha;
        state.dstColorBlendFactor = Factor::eOneMinusSrcAlpha;
        keep_alpha();
        break;
    default:
        break;
    }
    return state;
}

vk::Pipeline CreatePipeline(vk::ShaderModule vertex, vk::ShaderModule fragment, u32 blend,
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
    const vk::PipelineRasterizationStateCreateInfo raster{
        .polygonMode = vk::PolygonMode::eFill,
        .cullMode = vk::CullModeFlagBits::eNone,
        .lineWidth = 1.0f,
    };
    const vk::PipelineMultisampleStateCreateInfo multisample{.rasterizationSamples =
                                                                 vk::SampleCountFlagBits::e1};
    const vk::PipelineDepthStencilStateCreateInfo depth{};
    const vk::PipelineColorBlendAttachmentState attachment = BlendState(blend);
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

// The mask's first clear, which leaves it in the shader-read layout the passes expect.
void ClearMask(vk::CommandBuffer cmd) {
    const auto& dl = g_device->dispatch;
    const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
    vk::ImageMemoryBarrier barrier{
        .dstAccessMask = vk::AccessFlagBits::eTransferWrite,
        .oldLayout = vk::ImageLayout::eUndefined,
        .newLayout = vk::ImageLayout::eTransferDstOptimal,
        .image = g_mask_target.image,
        .subresourceRange = range,
    };
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTopOfPipe, vk::PipelineStageFlagBits::eTransfer,
                        {}, {}, {}, barrier, dl);
    cmd.clearColorImage(g_mask_target.image, vk::ImageLayout::eTransferDstOptimal,
                        vk::ClearColorValue{std::array<float, 4>{}}, range, dl);
    barrier.srcAccessMask = vk::AccessFlagBits::eTransferWrite;
    barrier.dstAccessMask =
        vk::AccessFlagBits::eShaderRead | vk::AccessFlagBits::eColorAttachmentWrite;
    barrier.oldLayout = vk::ImageLayout::eTransferDstOptimal;
    barrier.newLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer,
                        vk::PipelineStageFlagBits::eFragmentShader |
                            vk::PipelineStageFlagBits::eColorAttachmentOutput,
                        {}, {}, {}, barrier, dl);
}

} // namespace

bool Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    g_module_base = module_base;
    const auto ok = [](Hooks::Result r) {
        return r == Hooks::Result::Hooked || r == Hooks::Result::Chained;
    };
    if (!ok(Hooks::ObserveEntry(module_base, Draw, c, capacity, &OnDraw, 0)) ||
        !ok(Hooks::ObserveEntry(module_base, DrawIndexed, c, capacity, &OnDraw, 1))) {
        LOG_ERROR(Render_Vulkan, "GRRport: the device wrapper's draws are not the expected code");
        return false;
    }
    return true;
}

void Begin(u8* slot, Scene::Header& header) {
    const u64 graphics = Read<u64>(g_module_base + Graphics - ImageBase);
    if (graphics == 0) {
        return;
    }
    const u32 index = Read<u32>(graphics + BackBufferIndex);
    g_back_buffer = Read<u32>(graphics + BackBuffers + u64{index} * BackBufferBytes + TargetColour);
    g_slot = slot;
    g_header = &header;
    g_active = true;
    g_passes++;
}

void End() {
    if (!g_active) {
        return;
    }
    g_active = false;
    g_peak_draws = std::max(g_peak_draws, g_header->screen_draws);
    g_peak_words = std::max(g_peak_words, g_header->screen_words);
    if (g_passes % ReportPasses == 0) {
        Report();
    }
}

bool Create(const Device& device, Memory& memory, vk::Buffer ring) {
    g_device = &device;
    const auto& dl = device.dispatch;
    g_load_pass = CreatePass(vk::Format::eR8G8B8A8Srgb);
    g_mask_pass = CreatePass(vk::Format::eR8Unorm);
    g_mask_target = memory.CreateImage(vk::Format::eR8Unorm, {Scene::MaskWidth, Scene::MaskHeight},
                                       vk::ImageUsageFlagBits::eColorAttachment |
                                           vk::ImageUsageFlagBits::eSampled |
                                           vk::ImageUsageFlagBits::eTransferDst,
                                       vk::ImageAspectFlagBits::eColor);
    if (!g_load_pass || !g_mask_pass || !g_mask_target.image) {
        return false;
    }
    g_mask_framebuffer = device.device
                             .createFramebuffer(
                                 {
                                     .renderPass = g_mask_pass,
                                     .attachmentCount = 1,
                                     .pAttachments = &g_mask_target.view,
                                     .width = Scene::MaskWidth,
                                     .height = Scene::MaskHeight,
                                     .layers = 1,
                                 },
                                 nullptr, dl)
                             .value;
    // The game reads the mask by point (S# XY filters 0) and clamps it.
    g_mask_sampler = CreateSampler(vk::Filter::eNearest, vk::SamplerAddressMode::eClampToEdge);
    g_repeat_sampler = CreateSampler(vk::Filter::eLinear, vk::SamplerAddressMode::eRepeat);
    g_clamp_sampler = CreateSampler(vk::Filter::eLinear, vk::SamplerAddressMode::eClampToEdge);
    if (!g_mask_framebuffer || !g_mask_sampler || !g_repeat_sampler || !g_clamp_sampler ||
        !CreateSet(ring)) {
        return false;
    }
    const std::array set_layouts{Textures::SetLayout(), g_set_layout};
    const vk::PushConstantRange range{
        .stageFlags = vk::ShaderStageFlagBits::eFragment,
        .size = sizeof(PushConstants),
    };
    g_layout = device.device
                   .createPipelineLayout({.setLayoutCount = static_cast<u32>(set_layouts.size()),
                                          .pSetLayouts = set_layouts.data(),
                                          .pushConstantRangeCount = 1,
                                          .pPushConstantRanges = &range},
                                         nullptr, dl)
                   .value;
    if (!g_layout) {
        return false;
    }
    const vk::ShaderModule vertex = CreateModule(GRR_SCREEN_VERT);
    const vk::ShaderModule fragment = CreateModule(GRR_SCREEN_FRAG);
    const vk::ShaderModule mask = CreateModule(GRR_SCREEN_MASK_FRAG);
    bool built = vertex && fragment && mask;
    for (u32 blend = 0; built && blend < Scene::ScreenBlends; blend++) {
        g_back_pipelines[blend] = CreatePipeline(vertex, fragment, blend, g_load_pass);
        built = static_cast<bool>(g_back_pipelines[blend]);
    }
    if (built) {
        g_mask_pipeline = CreatePipeline(vertex, mask, Scene::ScreenBlendNone, g_mask_pass);
        built = static_cast<bool>(g_mask_pipeline);
    }
    device.device.destroyShaderModule(vertex, nullptr, dl);
    device.device.destroyShaderModule(fragment, nullptr, dl);
    device.device.destroyShaderModule(mask, nullptr, dl);
    if (!built) {
        LOG_ERROR(Render_Vulkan, "GRRport: no pipelines for the 2D pass");
    }
    return built;
}

vk::RenderPass LoadPass() {
    return g_load_pass;
}

void Record(vk::CommandBuffer cmd, const Scene::Header& header, const u8* slot, u64 offset,
            vk::Framebuffer framebuffer, vk::Extent2D extent) {
    const auto& dl = g_device->dispatch;
    if (!g_mask_cleared) {
        ClearMask(cmd);
        g_mask_cleared = true;
    }
    if (header.screen_draws == 0) {
        return;
    }
    const std::array sets{Textures::Set(), g_set};
    const std::array dynamic{static_cast<u32>(offset + Scene::ScreenDrawsOffset),
                             static_cast<u32>(offset + Scene::ScreenDataOffset)};
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, g_layout, 0, sets, dynamic, dl);
    const PushConstants constants{{1.0f / extent.width, 1.0f / extent.height,
                                   static_cast<float>(Scene::ScreenWidth) / extent.width,
                                   static_cast<float>(Scene::ScreenHeight) / extent.height}};
    cmd.pushConstants(g_layout, vk::ShaderStageFlagBits::eFragment, 0, sizeof(constants),
                      &constants, dl);
    std::array<Scene::ScreenCall, Scene::MaxScreenDraws> calls;
    std::memcpy(calls.data(), slot + Scene::ScreenCallsOffset,
                header.screen_draws * sizeof(Scene::ScreenCall));
    for (u32 i = 0; i < header.screen_draws;) {
        // A run of draws into one target.
        const bool back = calls[i].target == Scene::ScreenTargetBack;
        const vk::Extent2D size = back ? extent : vk::Extent2D{Scene::MaskWidth, Scene::MaskHeight};
        cmd.beginRenderPass(
            {
                .renderPass = back ? g_load_pass : g_mask_pass,
                .framebuffer = back ? framebuffer : g_mask_framebuffer,
                .renderArea = {.extent = size},
            },
            vk::SubpassContents::eInline, dl);
        cmd.setScissor(0, vk::Rect2D{.extent = size}, dl);
        // The game's viewports are in its targets' pixels: the back buffer's 1920 x 1080 become
        // the screen target's; the mask is the game's size. A negative height puts clip space's
        // +y at the top.
        const float x_scale = back ? static_cast<float>(extent.width) / Scene::ScreenWidth : 1.0f;
        const float y_scale = back ? static_cast<float>(extent.height) / Scene::ScreenHeight : 1.0f;
        vk::Pipeline bound;
        for (; i < header.screen_draws && (calls[i].target == Scene::ScreenTargetBack) == back;
             i++) {
            const Scene::ScreenCall& call = calls[i];
            const vk::Pipeline pipeline =
                back ? g_back_pipelines[std::min<u32>(call.blend, Scene::ScreenBlends - 1)]
                     : g_mask_pipeline;
            if (pipeline != bound) {
                cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline, dl);
                bound = pipeline;
            }
            const vk::Viewport viewport{
                .x = call.viewport[0] * x_scale,
                .y = (call.viewport[1] + call.viewport[3]) * y_scale,
                .width = call.viewport[2] * x_scale,
                .height = -(call.viewport[3] * y_scale),
                .maxDepth = 1.0f,
            };
            cmd.setViewport(0, viewport, dl);
            cmd.draw(call.count, 1, 0, i, dl);
        }
        cmd.endRenderPass(dl);
    }
}

} // namespace GrrPort::Grr::Screen
