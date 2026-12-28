// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <span>
#include <vector>

#include "common/logging/log.h"
#include "graphics/grrport/grr/casters.h"
#include "graphics/grrport/grr/cull.h"
#include "graphics/grrport/grr/device.h"
#include "graphics/grrport/grr/meshes.h"
#include "graphics/grrport/grr/shaders/grr_caster_triangles_comp.h"
#include "graphics/grrport/grr/shaders/grr_casters_comp.h"
#include "graphics/grrport/grr/shaders/grr_looking_boxes_comp.h"
#include "graphics/grrport/grr/shaders/grr_looking_levels_comp.h"
#include "graphics/grrport/grr/shaders/grr_looking_skinned_comp.h"
#include "graphics/grrport/grr/shaders/grr_looking_tiles_comp.h"

namespace GrrPort::Grr::Casters {

namespace {

// receivers.glsl's cells: a side of the first level's and of the last's, those of a cascade, and
// the cascades of two frames.
constexpr u32 Cells = 64;
constexpr u32 LastCells = 8;
constexpr u32 CascadeCells = 5440;
constexpr u64 TurnBytes = u64{Scene::MaxCascades} * CascadeCells * sizeof(u32);
// The lanes a group of the shaders, and the cascades from FirstCascade on.
constexpr u32 GroupLanes = 64;
constexpr u32 LookedCascades = Scene::MaxCascades - FirstCascade;
// mesh.frag's four taps reach a texel and a half, and the filter another.
constexpr float TapTexels = 3.0f;
// Below this many triangles in a frame's cascades, finding those that shade nothing costs more
// than drawing them.
constexpr u32 LeastTriangles = 250'000;
// chunks.glsl's: the triangles of a chunk, the room for triangles and what comes before the chunks.
constexpr u32 ChunkTriangles = 64;
constexpr u32 MostTriangles = 1 << 20;
struct Chunked {
    vk::DispatchIndirectCommand chunks;
    u32 triangles;
    vk::DrawIndirectCommand draw;
    u32 whole;
};
struct ChunksHead {
    std::array<Chunked, Scene::MaxCascades> cascades;
    std::array<u32, 4> asked;
};

// The programs that take the set and the constants: the shaders here and placed.vert.
constexpr vk::ShaderStageFlags Stages =
    vk::ShaderStageFlagBits::eCompute | vk::ShaderStageFlagBits::eVertex;

const Device* g_device = nullptr;
Memory* g_memory = nullptr;
vk::DescriptorSetLayout g_set_layout;
vk::DescriptorPool g_pool;
std::vector<vk::DescriptorSet> g_sets;
vk::PipelineLayout g_layout;
vk::Pipeline g_tiles;
vk::Pipeline g_boxes;
vk::Pipeline g_skinned;
vk::Pipeline g_levels;
vk::Pipeline g_casters;
vk::Pipeline g_triangles;
u64 g_max_range = 0;
// Whether the culling can cost the GPU less than it saves.
bool g_pays = true;
Buffer g_cells;
Buffer g_commands;
Buffer g_chunks;
Buffer g_listed;
// The half of the cells the last Record marked.
u32 g_turn = 0;

// looking.glsl's.
struct Looking {
    std::array<float, 16> clip_to_world;
    std::array<float, Scene::MaxCascades> from;
    std::array<float, Scene::MaxCascades> to;
    std::array<float, 2> depth_terms;
    vk::Extent2D extent;
    float taps;
    u32 turn;
    u32 receivers;
    u32 kept;
};

// casters.comp's.
struct Cascade {
    View view;
    u32 count;
    u32 solid;
    u32 first;
    u32 cascade;
    u32 turn;
    u32 kept;
    u32 first_chunk;
    float texels;
};
// What the last Record took and gave casters.comp.
vk::DescriptorSet g_set;
std::array<Cascade, Scene::MaxCascades> g_cascades;

// The most chunks of a cascade: every caster's last one may be short.
u32 MostChunks(const Scene::Layout& layout) {
    return layout.size.casters + MostTriangles / ChunkTriangles;
}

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
        LOG_ERROR(Render_Vulkan, "GRRport: no pipeline for the casters; modules {}", BeingBuilt());
        return {};
    }
    return pipeline;
}

// The parts of the view, by the clip w, that look into each cascade (mesh.frag's Shadow): the
// next one too from 0.9 of the way on. The shadow's offset, a part of the distance, moves a lookup
// along the view as well.
void FindParts(const Scene::Header& header, Looking& looking) {
    const std::array<float, 4>& split = header.shadow_split;
    const std::array<float, 4>& offset = header.shadow_offset;
    const double moved = std::hypot(offset[0], offset[1], offset[2]) + 0.0001;
    const auto at = [&](double cascade) {
        const double near = (std::exp2(cascade / split[2]) - 1.0) / split[3];
        return near < 1.0 ? near / split[1] - split[0] : std::numeric_limits<double>::infinity();
    };
    for (u32 c = 0; c < Scene::MaxCascades; c++) {
        looking.from[c] = c == 0 ? 0.0f : static_cast<float>(at(c - 0.1) / (1.0 + moved));
        looking.to[c] = static_cast<float>(at(c + 1.0) / (1.0 - moved));
    }
    looking.to.back() = std::numeric_limits<float>::infinity();
}

// Scene::FrameConstants::to_cascades: the way of a clip position to the world (clip_to_world) and
// on to the shadow's coordinates (slide.glsl's ShadowPoint), then into the cascade's layer
// (mesh.frag's CascadeTaps), of which the frame looks at the part used.
void WriteWays(const Scene::Header& header, float used, const std::optional<Kept>& kept,
               Scene::FrameConstants& frame) {
    const auto& back = header.clip_to_world;
    const auto& shadow = header.character_shadow;
    // Rows of the shadow's x, y and depth by the clip x, y and w and 1.
    std::array<std::array<double, 4>, 3> to_shadow{};
    for (u32 k = 0; k < 3; k++) {
        to_shadow[k][3] = shadow[12 + k];
        for (u32 r = 0; r < 3; r++) {
            const double by = shadow[r * 4 + k];
            to_shadow[k][0] += by * back[r];
            to_shadow[k][1] += by * back[4 + r];
            to_shadow[k][2] += by * (double{back[12 + r]} + header.shadow_offset[r]);
            to_shadow[k][3] += by * header.eye[r];
        }
    }
    const double cells = Cells / used;
    std::array<std::array<std::array<float, 4>, 3>, Scene::MaxCascades> ways;
    for (u32 c = 0; c < Scene::MaxCascades; c++) {
        const bool keep = kept && kept->cascade == c;
        const auto& at = keep ? kept->texture : header.cascade_texture[c];
        const auto turn = keep ? kept->turn : std::array{0.0f, 0.0f, 1.0f, 0.0f};
        for (u32 i = 0; i < 4; i++) {
            const double one = i == 3 ? 1.0 : 0.0;
            const auto [x, y, z] = std::array{to_shadow[0][i], to_shadow[1][i], to_shadow[2][i]};
            ways[c][0][i] = static_cast<float>(cells * (x * at[0] + y * turn[0] + one * at[2]));
            ways[c][1][i] = static_cast<float>(cells * (y * at[1] + x * turn[1] + one * at[3]));
            ways[c][2][i] = static_cast<float>(z * turn[2] + one * turn[3]);
        }
    }
    frame.to_cascades = ways;
}

using Stage = vk::PipelineStageFlagBits;
using Access = vk::AccessFlagBits;
void Wait(vk::CommandBuffer cmd, vk::PipelineStageFlags last, vk::AccessFlags wrote,
          vk::PipelineStageFlags next, vk::AccessFlags uses) {
    const vk::MemoryBarrier barrier{.srcAccessMask = wrote, .dstAccessMask = uses};
    cmd.pipelineBarrier(last, next, {}, barrier, {}, {}, g_device->dispatch);
}

// With Record's set.
void PlaceTriangles(vk::CommandBuffer cmd, u32 cascade) {
    const auto& dl = g_device->dispatch;
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_triangles, dl);
    cmd.pushConstants(g_layout, Stages, 0, sizeof(Cascade), &g_cascades[cascade], dl);
    cmd.dispatchIndirect(g_chunks.buffer, cascade * sizeof(Chunked), dl);
}

} // namespace

// The clip z is a times the clip w and b under any perspective, and the depth half of their
// quotient and one half.
std::array<float, 2> DepthTerms(const Scene::Header& header) {
    const auto& m = header.view_proj;
    double zw = 0.0;
    double ww = 0.0;
    for (u32 r = 0; r < 3; r++) {
        zw += double{m[r * 4 + 2]} * m[r * 4 + 3];
        ww += double{m[r * 4 + 3]} * m[r * 4 + 3];
    }
    const double a = zw / ww;
    const double b = m[14] - a * m[15];
    return {static_cast<float>(0.5 * b), static_cast<float>(0.5 * a + 0.5)};
}

bool Create(const Device& device, Memory& memory, u32 slots) {
    g_device = &device;
    g_memory = &memory;
    const auto& dl = device.dispatch;
    const vk::PhysicalDeviceProperties properties = device.gpu.getProperties(dl);
    g_max_range = properties.limits.maxStorageBufferRange;
    // On Intel's integrated GPUs it costs more.
    g_pays = device.driver_id != vk::DriverId::eIntelProprietaryWindows ||
             properties.deviceType != vk::PhysicalDeviceType::eIntegratedGpu;
    std::array<vk::DescriptorSetLayoutBinding, 15> bindings;
    for (u32 b = 0; b < bindings.size(); b++) {
        bindings[b] = {
            b, b == 1 ? vk::DescriptorType::eUniformBuffer : vk::DescriptorType::eStorageBuffer, 1,
            Stages};
    }
    g_set_layout =
        device.device
            .createDescriptorSetLayout(
                {.bindingCount = static_cast<u32>(bindings.size()), .pBindings = bindings.data()},
                nullptr, dl)
            .value;
    const std::array sizes{
        vk::DescriptorPoolSize{vk::DescriptorType::eUniformBuffer, slots},
        vk::DescriptorPoolSize{vk::DescriptorType::eStorageBuffer,
                               slots * (static_cast<u32>(bindings.size()) - 1)},
    };
    g_pool = device.device
                 .createDescriptorPool({.maxSets = slots,
                                        .poolSizeCount = static_cast<u32>(sizes.size()),
                                        .pPoolSizes = sizes.data()},
                                       nullptr, dl)
                 .value;
    if (!g_set_layout || !g_pool) {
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
        .stageFlags = Stages,
        .size = std::max(sizeof(Looking), sizeof(Cascade)),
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
    g_tiles = CreatePipeline(GRR_LOOKING_TILES_COMP);
    g_boxes = CreatePipeline(GRR_LOOKING_BOXES_COMP);
    g_skinned = CreatePipeline(GRR_LOOKING_SKINNED_COMP);
    g_levels = CreatePipeline(GRR_LOOKING_LEVELS_COMP);
    g_casters = CreatePipeline(GRR_CASTERS_COMP);
    g_triangles = CreatePipeline(GRR_CASTER_TRIANGLES_COMP);
    g_cells = memory.CreateBuffer(2 * TurnBytes,
                                  vk::BufferUsageFlagBits::eStorageBuffer |
                                      vk::BufferUsageFlagBits::eTransferDst,
                                  Placement::Device);
    g_listed = memory.CreateBuffer(u64{MostTriangles} * sizeof(u32),
                                   vk::BufferUsageFlagBits::eStorageBuffer, Placement::Device);
    return g_tiles && g_boxes && g_skinned && g_levels && g_casters && g_triangles &&
           g_cells.buffer && g_listed.buffer;
}

bool Resize(const Scene::Layout& layout) {
    for (Buffer* const buffer : {&g_commands, &g_chunks}) {
        if (buffer->buffer) {
            g_memory->Destroy(*buffer);
        }
    }
    g_commands = g_memory->CreateBuffer(Scene::MaxCascades * layout.cascade_commands_bytes,
                                        vk::BufferUsageFlagBits::eStorageBuffer |
                                            vk::BufferUsageFlagBits::eIndirectBuffer,
                                        Placement::Device);
    g_chunks = g_memory->CreateBuffer(
        sizeof(ChunksHead) + u64{Scene::MaxCascades} * MostChunks(layout) * 3 * sizeof(u32),
        vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eIndirectBuffer |
            vk::BufferUsageFlagBits::eTransferDst,
        Placement::Device);
    return g_commands.buffer && g_chunks.buffer;
}

bool Runs(const Scene::Header& header) {
    const auto& light = header.light_view_proj;
    return g_pays && header.cascades == Scene::MaxCascades && header.commands != 0 &&
           g_commands.buffer && light[3] == 0.0f && light[7] == 0.0f && light[11] == 0.0f &&
           light[15] == 1.0f &&
           std::accumulate(header.cascade_triangles.begin() + FirstCascade,
                           header.cascade_triangles.end(), 0u) >= LeastTriangles &&
           std::max(Meshes::SurfacesOffset(), Meshes::IndexSize()) <= g_max_range;
}

void Clear(vk::CommandBuffer cmd) {
    const auto& dl = g_device->dispatch;
    g_turn ^= 1;
    cmd.fillBuffer(g_cells.buffer, g_turn * TurnBytes, TurnBytes, 0, dl);
    // The last frame's draws read what this one overwrites.
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eDrawIndirect,
                        vk::PipelineStageFlagBits::eTransfer, {}, {}, {}, {}, dl);
    ChunksHead head{};
    head.cascades.fill({.chunks = {0, 1, 1}, .draw = {.instanceCount = 1}});
    cmd.updateBuffer(g_chunks.buffer, 0, sizeof(head), &head, dl);
}

void Record(vk::CommandBuffer cmd, u32 slot, const SceneRing::Packet& packet, const Buffer& ring,
            vk::Extent2D extent, float used, const std::optional<Kept>& kept) {
    const auto& dl = g_device->dispatch;
    const Scene::Header& header = *packet.header;
    const Scene::Layout& where = header.layout;
    const auto in_ring = [&](u64 at, u64 bytes) {
        return vk::DescriptorBufferInfo{ring.buffer, packet.offset + at, bytes};
    };
    const u64 command_bytes = Scene::MaxCascades * where.cascade_commands_bytes;
    const vk::DescriptorBufferInfo frame = in_ring(where.frame, sizeof(Scene::FrameConstants));
    const vk::DescriptorBufferInfo spans{Cull::Spans(), 0, VK_WHOLE_SIZE};
    const std::array buffers{
        vk::DescriptorBufferInfo{g_cells.buffer, 0, g_cells.size},
        vk::DescriptorBufferInfo{Meshes::VertexBuffer(), 0, Meshes::SurfacesOffset()},
        in_ring(where.draws, where.size.draws * sizeof(Scene::Draw)),
        in_ring(where.commands, where.size.draws * sizeof(Scene::DrawCommand)),
        in_ring(where.receivers, where.size.draws * sizeof(u32)),
        in_ring(where.bones, where.size.bone_rows * 16ull),
        in_ring(where.pixels, where.size.pixel_rows * 16ull),
        in_ring(where.caster_draws, where.size.casters * sizeof(Scene::Draw)),
        in_ring(where.caster_commands, command_bytes),
        vk::DescriptorBufferInfo{g_commands.buffer, 0, command_bytes},
        vk::DescriptorBufferInfo{Meshes::IndexBuffer(), 0, Meshes::IndexSize()},
        vk::DescriptorBufferInfo{g_chunks.buffer, 0, g_chunks.size},
        vk::DescriptorBufferInfo{g_listed.buffer, 0, g_listed.size},
    };
    const vk::DescriptorSet set = g_set = g_sets[slot];
    const std::array writes{
        vk::WriteDescriptorSet{
            .dstSet = set,
            .dstBinding = 0,
            .descriptorCount = 1,
            .descriptorType = vk::DescriptorType::eStorageBuffer,
            .pBufferInfo = &spans,
        },
        vk::WriteDescriptorSet{
            .dstSet = set,
            .dstBinding = 1,
            .descriptorCount = 1,
            .descriptorType = vk::DescriptorType::eUniformBuffer,
            .pBufferInfo = &frame,
        },
        vk::WriteDescriptorSet{
            .dstSet = set,
            .dstBinding = 2,
            .descriptorCount = static_cast<u32>(buffers.size()),
            .descriptorType = vk::DescriptorType::eStorageBuffer,
            .pBufferInfo = buffers.data(),
        },
    };
    g_device->device.updateDescriptorSets(writes, {}, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, g_layout, 0, set, {}, dl);
    const auto push = [&](const auto& constants) {
        cmd.pushConstants(g_layout, Stages, 0, sizeof(constants), &constants, dl);
    };
    constexpr vk::AccessFlags shader = Access::eShaderRead | Access::eShaderWrite;
    Wait(cmd, Stage::eComputeShader, Access::eShaderWrite, Stage::eComputeShader, shader);
    Looking looking{
        .clip_to_world = header.clip_to_world,
        .depth_terms = DepthTerms(header),
        .extent = extent,
        .taps = TapTexels * Cells / header.shadow_size,
        .turn = g_turn,
        .receivers = header.receivers,
        .kept = kept ? kept->cascade : Scene::NoCascade,
    };
    FindParts(header, looking);
    WriteWays(header, used, kept,
              *reinterpret_cast<Scene::FrameConstants*>(ring.mapped + packet.offset + where.frame));
    push(looking);
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_tiles, dl);
    cmd.dispatch((Cull::SpanTiles() * 2 * LookedCascades + GroupLanes - 1) / GroupLanes, 1, 1, dl);
    if (header.receivers != 0) {
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_boxes, dl);
        const u32 lanes = header.receivers * Scene::FewDraws * LookedCascades;
        cmd.dispatch((lanes + GroupLanes - 1) / GroupLanes, 1, 1, dl);
    }
    if (header.skinned_receivers != 0) {
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_skinned, dl);
        cmd.dispatch(header.skinned_receivers, 1, 1, dl);
    }
    Wait(cmd, Stage::eComputeShader, Access::eShaderWrite, Stage::eComputeShader, shader);
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_levels, dl);
    cmd.dispatch(LastCells, LastCells, Scene::MaxCascades, dl);
    Wait(cmd, Stage::eComputeShader, Access::eShaderWrite, Stage::eComputeShader, shader);
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_casters, dl);
    for (u32 c = FirstCascade; c < Scene::MaxCascades; c++) {
        const bool keep = kept && kept->cascade == c;
        const u32 count = header.cascade_commands[c];
        g_cascades[c] = {
            .view = keep ? kept->view : View{header.light_view_proj, header.cascade_crops[c]},
            .count = count,
            .solid = header.solid_casters[c],
            .first = c * where.size.casters,
            .cascade = c,
            .turn = g_turn,
            .kept = keep ? 1u : 0u,
            .first_chunk = c * MostChunks(where),
            .texels = static_cast<float>(header.shadow_size),
        };
        push(g_cascades[c]);
        cmd.dispatch((count * Scene::CasterRun + GroupLanes - 1) / GroupLanes, 1, 1, dl);
    }
    Wait(cmd, Stage::eComputeShader, Access::eShaderWrite,
         Stage::eDrawIndirect | Stage::eComputeShader, Access::eIndirectCommandRead | shader);
    PlaceTriangles(cmd, FirstCascade);
}

void Finish(vk::CommandBuffer cmd, u32 cascade) {
    // The transfer is the next frame's Clear.
    Wait(cmd, Stage::eComputeShader, Access::eShaderWrite,
         Stage::eDrawIndirect | Stage::eVertexShader | Stage::eTransfer,
         Access::eIndirectCommandRead | Access::eShaderRead | Access::eTransferWrite);
    if (cascade + 1 < Scene::MaxCascades) {
        PlaceTriangles(cmd, cascade + 1);
    }
}

vk::Buffer Commands() {
    return g_commands.buffer;
}

vk::PipelineLayout TrianglesLayout() {
    return g_layout;
}

vk::Buffer Counts() {
    return g_chunks.buffer;
}

vk::DeviceSize CountOffset(u32 cascade) {
    return cascade * sizeof(Chunked) + offsetof(Chunked, whole);
}

void DrawTriangles(vk::CommandBuffer cmd, u32 cascade) {
    const auto& dl = g_device->dispatch;
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, g_layout, 0, g_set, {}, dl);
    cmd.pushConstants(g_layout, Stages, 0, sizeof(Cascade), &g_cascades[cascade], dl);
    cmd.drawIndirect(g_chunks.buffer, cascade * sizeof(Chunked) + offsetof(Chunked, draw), 1,
                     sizeof(vk::DrawIndirectCommand), dl);
}

} // namespace GrrPort::Grr::Casters
