// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstring>
#include <deque>
#include <limits>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <fmt/format.h>
#include <xxhash.h>

#include "common/alignment.h"
#include "common/logging/log.h"
#include "graphics/grrport/grr/meshes.h"
#include "graphics/grrport/grr/scene.h"
#include "graphics/grrport/grr/scene_ring.h"
#include "graphics/grrport/grr/serial_table.h"
#include "graphics/grrport/grr/textures.h"
#include "graphics/grrport/hooks.h"

// After vk_common.h, which sets the Vulkan header options.
#include <vk_mem_alloc.h>

namespace GrrPort::Grr::Meshes {

namespace {

// FUN_00429f60(result, ?, mesh) builds one mesh of a .gfx file (FUN_00429d20): its vertex buffer
// and binding at +0x50, its index buffer at +0x168. FUN_0042ab10(result, ?, file) frees the
// buffers of a file's meshes, FUN_0042ae20(result, ?, mesh) those of one mesh.
constexpr Hooks::Entry Build{0x429f60, 6, Hooks::FramePrologue};
constexpr Hooks::Entry FreeFile{0x42ab10, 6, Hooks::FramePrologue};
constexpr Hooks::Entry FreeMesh{0x42ae20, 6, Hooks::FramePrologueR14};

// A .gfx file's mesh table: the count and the offset from the file's base of its entries, 10
// pointers each, the mesh first.
constexpr u64 FileMeshCount = 0x18;
constexpr u64 FileMeshOffset = 0x1c;
constexpr u64 FileBase = 0x90;
constexpr u64 FileEntryBytes = 0x50;

// A mesh. Its stream records: the element count, formats and slots. Its vertex binding
// (FUN_0041cc10): the per-vertex slots and a V# per slot. Its index buffer (FUN_00415a60): the
// buffer record, the serial of its creation and whether its indices are 32-bit.
constexpr u64 MeshStreamCount = 0x18;
constexpr u64 MeshStream = 0x180;
constexpr u64 StreamElements = 0x2a;
constexpr u64 StreamFormats = 0x30;
constexpr u64 StreamSlots = 0x50;
constexpr u64 MeshVertexSlots = 0x50 + 0xc;
constexpr u64 MeshSharps = 0x50 + 0x18;
constexpr u64 MeshIndexBuffer = 0x168;
// A skinned mesh's skin object, whose vertex binding at +0x48 holds the weights (BLENDWEIGHT, slot
// 1, 32_32_32_32 FLOAT) and bone indices (BLENDINDICES, slot 7, 16_16_16_16 SINT) of each vertex.
constexpr u64 MeshSkin = 0x178;
constexpr u64 SkinBinding = 0x48;
constexpr u32 WeightSlot = 1;
constexpr u32 BoneSlot = 7;
constexpr u64 MeshIndex32 = 0x174;

// Of a drawn range, by how many triangles ScreensOf goes at least, where it has as many.
constexpr u32 SharedTriangles = 16;

// A buffer record: the address, then the size in bytes.
constexpr u64 RecordBytes = 0x8;
// A mesh's index lists, the draw objects of its items (FUN_00670750): their count and pointers.
// A list's mesh, its first index in the index buffer, and the first index and count of its draw
// after that.
constexpr u64 MeshListCount = 0x1a;
constexpr u64 MeshLists = 0x200;
constexpr u64 ListMesh = 0x18;
constexpr u64 ListBase = 0x30;
constexpr u64 ListFirst = 0x90;
constexpr u64 ListCount = 0x94;

// The element formats FUN_00429f60 builds with the exponent -10: integers in 1/1024ths.
constexpr u32 FixedPointFirst = 0x1d;
constexpr u32 FixedPointLast = 0x20;

// The binding slots of the normal, the colour, the two texture coordinates, the tangent and the
// binormal (Cg's attribute numbering, which the meshes' slots follow: position 0, normal 2, colour
// 3, TEXCOORD0 8, TEXCOORD1 9, TANGENT 14, BINORMAL 15).
constexpr u32 NormalSlot = 2;
constexpr u32 ColourSlot = 3;
constexpr u32 TexcoordSlot = 8;
constexpr u32 Texcoord1Slot = 9;
constexpr u32 TangentSlot = 14;
constexpr u32 BinormalSlot = 15;

// V# formats: positions and normals in 16_16_16_16, 32_32_32 or 32_32_32_32 FLOAT; texture
// coordinates in 16_16 of any number format but SNORM_NZ, or 32_32 FLOAT.
constexpr u32 NumberUnorm = 0;
constexpr u32 NumberSnorm = 1;
constexpr u32 NumberUscaled = 2;
constexpr u32 NumberSscaled = 3;
constexpr u32 NumberUint = 4;
constexpr u32 NumberSint = 5;
constexpr u32 NumberSnormNz = 6;
constexpr u32 NumberFloat = 7;
constexpr u32 Data16x2 = 5;
constexpr u32 Data8x4 = 10;
constexpr u32 Data32x2 = 11;
constexpr u32 Data16x4 = 12;
constexpr u32 Data32x3 = 13;
constexpr u32 Data32x4 = 14;

// Resident meshes, and the table of their serials: an entry holds serial << 32, the ready bit
// once the mesh is uploaded, and its handle + 1. Handles index chunks of ChunkSize residents,
// made as handles are handed out and never moved.
constexpr u64 ReadyBit = 1ull << 31;
constexpr u64 HandleMask = ReadyBit - 1;
constexpr u32 ChunkBits = 12;
constexpr u32 ChunkSize = 1u << ChunkBits;
constexpr u32 Chunks = 1u << 19;

// The upload budget of one frame; a mesh larger than it is staged alone in a staging buffer grown
// to its size.
constexpr u64 StagingBytes = 32_MB;
// The pools hold a multiple of this many units, so that a cache line's first vertex starts it.
constexpr u64 PoolUnits = 64;
// The frames an upload is tried again while no memory is left for its pool to grow.
constexpr u32 UploadTries = 300;
constexpr u32 LoggedRejects = 6;
// The positions before a mesh's own: the least and the most of those its lists draw (cull.comp).
constexpr u32 BoxVertices = 2;
// What an index can name. The largest of the game's 24,301 meshes has 63,266 vertices.
constexpr u32 MaxVertices = 0x10000;

template <typename T>
T Read(u64 address) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(T));
    return value;
}

struct Sharp {
    u64 base;
    u32 stride;
    u32 records;
    u32 data_format;
    u32 number_format;
};

Sharp ReadSharp(u64 address) {
    const auto words = Read<std::array<u32, 4>>(address);
    return {
        .base = words[0] | (u64{words[1] & 0xfff} << 32),
        .stride = (words[1] >> 16) & 0x3fff,
        .records = words[2],
        .data_format = (words[3] >> 15) & 0xf,
        .number_format = (words[3] >> 12) & 0x7,
    };
}

float HalfToFloat(u16 half) {
    const u32 sign = u32{half & 0x8000u} << 16;
    const u32 exponent = (half >> 10) & 0x1f;
    const u32 mantissa = half & 0x3ff;
    if (exponent == 0) {
        // Zero or subnormal: mantissa * 2^-24.
        const float value = static_cast<float>(mantissa) * (1.0f / 16777216.0f);
        return sign != 0 ? -value : value;
    }
    const u32 bits = exponent == 31 ? sign | 0x7f800000u | (mantissa << 13)
                                    : sign | ((exponent + 112) << 23) | (mantissa << 13);
    return std::bit_cast<float>(bits);
}

// The position of vertex v.
std::array<float, 3> ReadPosition(const Sharp& position, u32 v) {
    const u64 address = position.base + u64{v} * position.stride;
    if (position.data_format == Data16x4) {
        const auto xyz = Read<std::array<u16, 3>>(address);
        return {HalfToFloat(xyz[0]), HalfToFloat(xyz[1]), HalfToFloat(xyz[2])};
    }
    return Read<std::array<float, 3>>(address);
}

// The fourth value of vertex v's position as the vertex programs read it: 1 where the format has
// three.
float ReadPositionW(const Sharp& position, u32 v) {
    const u64 address = position.base + u64{v} * position.stride;
    if (position.data_format == Data16x4) {
        return HalfToFloat(Read<u16>(address + 6));
    }
    if (position.data_format == Data32x4 && position.stride >= 16) {
        return Read<float>(address + 12);
    }
    return 1.0f;
}

// Whether a position or normal is in a format the renderer reads; bytes is the size of one.
bool VectorFormat(const Sharp& sharp, u32& bytes) {
    bytes = sharp.data_format == Data16x4 ? 8 : 12;
    return sharp.number_format == NumberFloat &&
           (sharp.data_format == Data16x4 || sharp.data_format == Data32x3 ||
            sharp.data_format == Data32x4) &&
           sharp.stride >= bytes && sharp.base != 0;
}

// The normal, tangent or binormal of vertex v at the length the game stores, which weighs the
// vertex in its triangles: some are thousands long. Zeros for one that is not finite.
std::array<u16, 4> ReadNormal(const Sharp& normal, u32 v) {
    const auto n = ReadPosition(normal, v);
    if (!std::isfinite(n[0] + n[1] + n[2])) {
        return {};
    }
    return {ToHalf(n[0]), ToHalf(n[1]), ToHalf(n[2]), 0};
}

bool TexcoordFormat(const Sharp& texcoord) {
    if (texcoord.base == 0 || texcoord.stride < 4) {
        return false;
    }
    if (texcoord.data_format == Data32x2) {
        return texcoord.number_format == NumberFloat && texcoord.stride >= 8;
    }
    return texcoord.data_format == Data16x2 && texcoord.number_format <= NumberFloat &&
           texcoord.number_format != NumberSnormNz;
}

float ConvertTexcoord(u16 raw, u32 number_format) {
    switch (number_format) {
    case NumberUnorm:
        return static_cast<float>(raw) / 65535.0f;
    case NumberSnorm:
        return std::max(static_cast<float>(static_cast<s16>(raw)) / 32767.0f, -1.0f);
    case NumberUscaled:
    case NumberUint:
        return static_cast<float>(raw);
    case NumberSscaled:
    case NumberSint:
        return static_cast<float>(static_cast<s16>(raw));
    default:
        return HalfToFloat(raw);
    }
}

// The skin of a skinned mesh: weights and bone indices per vertex, or none.
struct Skin {
    Sharp weights;
    Sharp bones;
};

bool ReadSkin(u64 mesh, Skin& skin) {
    const u64 object = Read<u64>(mesh + MeshSkin);
    if (object == 0) {
        return false;
    }
    const u64 binding = object + SkinBinding;
    skin.weights = ReadSharp(binding + 0x18 + WeightSlot * 16);
    skin.bones = ReadSharp(binding + 0x18 + BoneSlot * 16);
    return true;
}

bool SkinFormat(const Skin& skin) {
    return skin.weights.base != 0 && skin.bones.base != 0 && skin.weights.data_format == Data32x4 &&
           skin.weights.number_format == NumberFloat && skin.bones.data_format == Data16x4 &&
           skin.bones.number_format == NumberSint && skin.weights.stride >= 16 &&
           skin.bones.stride >= 8;
}

// The bones and weights vertex v follows; the first bone alone past the skin's records. A slot
// without weight may name any bone, as unused slots often hold -1. False when a weighted slot
// names a bone outside 0 to 255.
bool ReadVertexSkin(const Skin& skin, u32 v, std::array<u8, 4>& bones,
                    std::array<float, 4>& weights) {
    if (v >= skin.weights.records || v >= skin.bones.records) {
        bones = {};
        weights = {1.0f, 0.0f, 0.0f, 0.0f};
        return true;
    }
    const auto w = Read<std::array<float, 4>>(skin.weights.base + u64{v} * skin.weights.stride);
    const auto b = Read<std::array<s16, 4>>(skin.bones.base + u64{v} * skin.bones.stride);
    bool ok = true;
    for (u32 i = 0; i < 4; i++) {
        const bool weighted = w[i] > 0.0f;
        ok &= !weighted || (b[i] >= 0 && b[i] <= 255);
        bones[i] = weighted ? static_cast<u8>(std::clamp<s32>(b[i], 0, 255)) : u8{0};
        weights[i] = weighted ? w[i] : 0.0f;
    }
    return ok;
}

// The texture coordinates of vertex v, times scale.
std::array<float, 2> ReadTexcoord(const Sharp& texcoord, u32 v, float scale) {
    const u64 address = texcoord.base + u64{v} * texcoord.stride;
    if (texcoord.data_format == Data32x2) {
        const auto uv = Read<std::array<float, 2>>(address);
        return {uv[0] * scale, uv[1] * scale};
    }
    const auto raw = Read<std::array<u16, 2>>(address);
    return {ConvertTexcoord(raw[0], texcoord.number_format) * scale,
            ConvertTexcoord(raw[1], texcoord.number_format) * scale};
}

// The scale of the mesh's texture coordinates in slot: 1/1024 when the element's format is
// fixed-point.
float TexcoordScale(u64 mesh, u32 slot) {
    const u32 streams = std::min<u32>(Read<u16>(mesh + MeshStreamCount), 16);
    for (u32 s = 0; s < streams; s++) {
        const u64 stream = Read<u64>(mesh + MeshStream + s * 8);
        const u32 elements =
            stream != 0 ? std::min<u32>(Read<u16>(stream + StreamElements), 16) : 0;
        for (u32 i = 0; i < elements; i++) {
            if ((Read<u32>(stream + StreamSlots + i * 4) & 0xff) != slot) {
                continue;
            }
            const u32 format = Read<u32>(stream + StreamFormats + i * 4) & 0x3f;
            return format - FixedPointFirst <= FixedPointLast - FixedPointFirst ? 1.0f / 1024.0f
                                                                                : 1.0f;
        }
    }
    return 1.0f;
}

u64 Entry(u32 serial, u32 handle) {
    return (u64{serial} << 32) | (handle + 1);
}

struct Job {
    u32 handle;
    u32 serial;
    u32 vertices;
    u32 indices;
    bool skinned;
    // It has ShareSplits' list.
    bool split;
    // The positions, then the indices.
    std::vector<u8> data;
    u32 tries = 0;
};

SerialTable g_table;
// Written by the render thread before the ready bit, read by the draw thread after it.
std::array<std::atomic<Resident*>, Chunks> g_chunks{};
std::vector<std::unique_ptr<Resident[]>> g_chunk_memory;

Resident& ResidentAt(u32 handle) {
    return g_chunks[handle >> ChunkBits].load(std::memory_order_acquire)[handle & (ChunkSize - 1)];
}

// Guards the handles, the jobs, the unloaded handles and the counters below.
std::mutex g_mutex;
std::vector<u32> g_free;
u32 g_unused = 0;
std::deque<Job> g_jobs;
u64 g_job_bytes = 0;
std::vector<u32> g_unloaded;
Stats g_counts{};
std::atomic<u32> g_logged_rejects{0};

// Render thread only.
// A pool of device memory meshes take their place in, in units (a vertex, or a byte of indices):
// its buffer, and its regions, each a virtual block of the units from its first on. When full, it
// grows by a quarter: a larger buffer takes a copy of the old one and a region for its new part,
// and the old buffer is freed once no frame in flight reads it.
struct Region {
    VmaVirtualBlock block;
    u64 first;
};
struct Pool {
    const char* name;
    vk::BufferUsageFlags usage;
    u64 unit_bytes;
    u64 alignment;
    // The parts of a unit that lie apart: the buffer holds every unit's first, then every second.
    std::array<u64, 3> parts{1};
    Buffer buffer;
    std::vector<Region> regions;
    u64 units = 0;
};
struct Place {
    VmaVirtualAllocation allocation = VK_NULL_HANDLE;
    u32 region = 0;
};
struct Allocation {
    Place vertices;
    Place indices;
    u32 vertex_bytes = 0;
    u32 index_bytes = 0;
};
struct OldBuffer {
    Buffer buffer;
    // The last frame that reads it.
    u64 frame;
};
struct Retiring {
    u32 handle;
    // The last frame that can draw the mesh.
    u64 frame;
};
const Device* g_device = nullptr;
Memory* g_memory = nullptr;
constexpr u64 VertexSize = sizeof(Position) + sizeof(Surface) + sizeof(Vertex);
Pool g_vertices{"vertex",
                vk::BufferUsageFlagBits::eVertexBuffer | vk::BufferUsageFlagBits::eStorageBuffer,
                VertexSize,
                1,
                {sizeof(Position), sizeof(Surface), sizeof(Vertex)}};
Pool g_indices{
    "index", vk::BufferUsageFlagBits::eIndexBuffer | vk::BufferUsageFlagBits::eStorageBuffer, 1, 4};
// The device's largest buffer, and largest single allocation.
u64 g_max_buffer_bytes = 0;
// The last frame a pool could not grow in.
u64 g_failed_growth = ~u64{0};
std::vector<Buffer> g_staging;
std::vector<Allocation> g_allocations;
std::vector<OldBuffer> g_old_buffers;
std::vector<Retiring> g_retiring;
u32 g_resident_count = 0;
u64 g_vertex_used = 0;
u64 g_index_used = 0;

void LogMesh(const char* what, u64 mesh, u32 serial, const Sharp& position, u32 indices,
             bool wide) {
    const u64 stream = Read<u64>(mesh + MeshStream);
    const u32 elements = stream != 0 ? std::min<u32>(Read<u16>(stream + StreamElements), 16) : 0;
    std::string layout;
    for (u32 i = 0; i < elements; i++) {
        layout += fmt::format(" {:#x}@{}", Read<u32>(stream + StreamFormats + i * 4),
                              Read<u32>(stream + StreamSlots + i * 4));
    }
    LOG_INFO(Render_Vulkan,
             "GRRport: {} mesh {:#x} serial {}: slot 0 format {}/{} stride {}, {} vertices; {} "
             "{}-bit indices in {} lists; elements (format@slot){}",
             what, mesh, serial, position.data_format, position.number_format, position.stride,
             position.records, indices, wide ? 32 : 16, Read<u16>(mesh + MeshListCount), layout);
}

// Where a list of the mesh draws from in its indices, from begin on, up to end. False when the list
// is not the mesh's.
bool ListRange(u64 mesh, u32 l, size_t indices, s64& begin, s64& end) {
    const u64 list = Read<u64>(mesh + MeshLists + l * 8);
    if (list == 0 || Read<u64>(list + ListMesh) != mesh) {
        return false;
    }
    begin = s64{Read<s32>(list + ListBase)} + Read<s32>(list + ListFirst);
    end = std::min<s64>(begin + Read<u32>(list + ListCount), indices);
    return true;
}

// Marks the indices the mesh's lists draw. False when a list is not the mesh's.
bool MarkDrawn(u64 mesh, std::vector<u8>& drawn) {
    const u32 lists = Read<u16>(mesh + MeshListCount);
    for (u32 l = 0; l < lists; l++) {
        s64 begin;
        s64 end;
        if (!ListRange(mesh, l, drawn.size(), begin, end)) {
            return false;
        }
        for (s64 i = std::max<s64>(begin, 0); i < end; i++) {
            drawn[i] = 1;
        }
    }
    return true;
}

// Whether a weight of vertex v is not a number, as a few are in the game's files. Its position is
// then none either in the game's vertex programs, and the GPU drops its triangles.
bool Nowhere(const Skin& skin, u32 v) {
    if (v >= skin.weights.records) {
        return false;
    }
    const auto w = Read<std::array<float, 4>>(skin.weights.base + u64{v} * skin.weights.stride);
    return std::ranges::any_of(w, [](float weight) { return std::isnan(weight); });
}

// Shrinks the triangles of a skinned mesh's lists that have a vertex nowhere to a point.
void DropNowhere(u64 mesh, const Skin& skin, std::span<u16> indices) {
    const u32 lists = Read<u16>(mesh + MeshListCount);
    for (u32 l = 0; l < lists; l++) {
        s64 begin;
        s64 end;
        if (!ListRange(mesh, l, indices.size(), begin, end) || begin < 0) {
            continue;
        }
        for (s64 i = begin; i + 3 <= end; i += 3) {
            const auto triangle = indices.subspan(i, 3);
            if (std::ranges::any_of(triangle, [&](u32 v) { return Nowhere(skin, v); })) {
                triangle[1] = triangle[2] = triangle[0];
            }
        }
    }
}

// Writes to merged the indices with the first of the vertices in one place, bit for bit, for them
// all: the game's meshes split a vertex by its normal and coordinates, and depth needs neither.
// Those of a skinned mesh must also follow the same bones, which skins, empty for others, holds.
void MergePlaces(std::span<const Position> positions, std::span<const Vertex> skins,
                 std::span<const u16> indices, u16* merged) {
    const auto place = [&](size_t v) { return std::bit_cast<std::array<u32, 3>>(positions[v]); };
    const auto same = [&](size_t a, size_t b) {
        return place(a) == place(b) &&
               (skins.empty() || std::memcmp(&skins[a], &skins[b], offsetof(Vertex, colour)) == 0);
    };
    constexpr u32 None = ~0u;
    std::vector<u32> table(std::bit_ceil(positions.size() * 2), None);
    std::vector<u16> first(positions.size());
    for (u32 v = 0; v < positions.size(); v++) {
        size_t at = XXH3_64bits(&positions[v], sizeof(Position)) & (table.size() - 1);
        while (table[at] != None && !same(table[at], v)) {
            at = (at + 1) & (table.size() - 1);
        }
        table[at] = std::min(table[at], v);
        first[v] = static_cast<u16>(table[at]);
    }
    std::ranges::transform(indices, merged, [&](u16 v) { return first[v]; });
}

// The numbers of split.vert's vertices of as many indices end below NoNumber.
constexpr u32 MostSplitIndices = 32768;
constexpr u16 NoNumber = 0xffff;

// Behind a skinned mesh's two lists, the first of data's last ones, the four triangles that
// split.vert makes of each, by the numbers of its vertices. A corner or an edge that triangles
// share gets the number of the first to have it, so the GPU works it out once for all.
void ShareSplits(std::vector<u8>& data, u32 indices) {
    std::vector<u16> list(indices);
    const size_t size = data.size();
    std::memcpy(list.data(), data.data() + size - indices * 2 * sizeof(u16), indices * sizeof(u16));
    // By the corner or the edge's two ends, the lower first.
    struct Shared {
        u32 ends = 0;
        u16 number = NoNumber;
    };
    std::vector<Shared> table(std::bit_ceil(indices * 4));
    const auto number = [&](u32 ends, u16 its) {
        size_t at = XXH3_64bits(&ends, sizeof(ends)) & (table.size() - 1);
        while (table[at].number != NoNumber && table[at].ends != ends) {
            at = (at + 1) & (table.size() - 1);
        }
        if (table[at].number == NoNumber) {
            table[at] = {ends, its};
        }
        return table[at].number;
    };
    std::vector<u16> split;
    split.reserve(indices / 3 * Scene::SplitPattern.size());
    for (u32 first = 0; first + 3 <= indices; first += 3) {
        std::array<u16, Scene::SplitVertices> its;
        for (u32 i = 0; i < its.size(); i++) {
            const u32 a = list[first + i % 3];
            const u32 b = i < 3 ? a : list[first + (i + 1) % 3];
            its[i] = number(std::min(a, b) | std::max(a, b) << 16, static_cast<u16>(first * 2 + i));
        }
        for (const u32 i : Scene::SplitPattern) {
            split.push_back(its[i]);
        }
    }
    data.resize(size + split.size() * sizeof(u16));
    std::memcpy(data.data() + size, split.data(), split.size() * sizeof(u16));
}

// Moves the first vertex of each place before the others, in the order the lists' second half
// (MergePlaces) names them, so that a draw for depth alone fetches few positions it does not read.
void PlacesFirst(std::span<Position> positions, std::span<Surface> surfaces,
                 std::span<Vertex> vertices, std::span<u16> lists) {
    constexpr u32 None = ~0u;
    std::vector<u32> to(positions.size(), None);
    u32 count = 0;
    for (const u16 v : lists.last(lists.size() / 2)) {
        to[v] = to[v] == None ? count++ : to[v];
    }
    for (u32& v : to) {
        v = v == None ? count++ : v;
    }
    const auto move = [&](auto part) {
        const std::vector old(part.begin(), part.end());
        for (size_t v = 0; v < to.size(); v++) {
            part[to[v]] = old[v];
        }
    };
    move(positions);
    move(surfaces);
    move(vertices);
    std::ranges::transform(lists, lists.begin(), [&](u16 v) { return static_cast<u16>(to[v]); });
}

// Copies the positions and indices of the mesh the game just built into a job.
void Register(u64 mesh) {
    const u64 index_record = Read<u64>(mesh + MeshIndexBuffer);
    const u32 serial = Read<u32>(mesh + SerialOffset);
    const bool wide = Read<u32>(mesh + MeshIndex32) != 0;
    if (index_record == 0 || serial == 0 || (Read<u32>(mesh + MeshVertexSlots) & 1) == 0) {
        std::scoped_lock lock{g_mutex};
        g_counts.no_data++;
        return;
    }
    const u32 vertex_slots = Read<u32>(mesh + MeshVertexSlots);
    const Sharp position = ReadSharp(mesh + MeshSharps);
    const Sharp normal = ReadSharp(mesh + MeshSharps + NormalSlot * 16);
    const Sharp texcoord = ReadSharp(mesh + MeshSharps + TexcoordSlot * 16);
    const Sharp texcoord1 = ReadSharp(mesh + MeshSharps + Texcoord1Slot * 16);
    const Sharp tangent = ReadSharp(mesh + MeshSharps + TangentSlot * 16);
    const Sharp binormal = ReadSharp(mesh + MeshSharps + BinormalSlot * 16);
    const Sharp colour = ReadSharp(mesh + MeshSharps + ColourSlot * 16);
    const u64 index_address = Read<u64>(index_record);
    const u32 indices = Read<u32>(index_record + RecordBytes) >> (wide ? 2 : 1);
    u32 position_bytes;
    if (!VectorFormat(position, position_bytes) || position.records == 0 ||
        position.records > MaxVertices || index_address == 0 || indices == 0) {
        if (g_logged_rejects.fetch_add(1, std::memory_order_relaxed) < LoggedRejects) {
            LogMesh("not taken (format)", mesh, serial, position, indices, wide);
        }
        std::scoped_lock lock{g_mutex};
        g_counts.other_format++;
        return;
    }
    // Indices outside every list's draw are padding, never drawn, and are written as 0. When the
    // lists are not the mesh's, every index counts as drawn.
    std::vector<u8> drawn(indices, 0);
    if (!MarkDrawn(mesh, drawn)) {
        std::ranges::fill(drawn, u8{1});
    }
    Job job{
        .serial = serial,
        .vertices = BoxVertices + position.records,
        .indices = indices,
    };
    job.data.resize(job.vertices * VertexSize + u64{indices} * 2 * sizeof(u16));
    const bool has_texcoord = ((vertex_slots >> TexcoordSlot) & 1) != 0 &&
                              TexcoordFormat(texcoord) && texcoord.records >= position.records;
    const float scale = TexcoordScale(mesh, TexcoordSlot);
    const bool has_texcoord1 = ((vertex_slots >> Texcoord1Slot) & 1) != 0 &&
                               TexcoordFormat(texcoord1) && texcoord1.records >= position.records;
    const float scale1 = TexcoordScale(mesh, Texcoord1Slot);
    u32 normal_bytes;
    const auto has_vector = [&](u32 slot, const Sharp& sharp) {
        return ((vertex_slots >> slot) & 1) != 0 && VectorFormat(sharp, normal_bytes) &&
               sharp.records >= position.records;
    };
    const bool has_normal = has_vector(NormalSlot, normal);
    const bool has_tangents =
        has_vector(TangentSlot, tangent) && has_vector(BinormalSlot, binormal);
    // The effect material (G_EF_Main) reads the colour as 8_8_8_8 UNORM, 4 bytes.
    const bool colour_slot = ((vertex_slots >> ColourSlot) & 1) != 0;
    const bool has_colour = colour_slot && colour.base != 0 && colour.data_format == Data8x4 &&
                            colour.number_format == NumberUnorm && colour.stride >= 4 &&
                            colour.records >= position.records;
    Skin skin{};
    const bool has_skin = ReadSkin(mesh, skin);
    bool skinned = has_skin && SkinFormat(skin);
    // Vertices whose skin names no bone; the mesh keeps its skin unless a drawn index names one.
    std::vector<u8> no_skin(skinned ? position.records : 0, 0);
    auto* const positions = reinterpret_cast<Position*>(job.data.data());
    auto* const surfaces = reinterpret_cast<Surface*>(positions + job.vertices);
    u8* out = reinterpret_cast<u8*>(surfaces + job.vertices) + BoxVertices * sizeof(Vertex);
    for (u32 v = 0; v < position.records; v++) {
        positions[BoxVertices + v] = ReadPosition(position, v);
        Surface surface{
            .texcoord = has_texcoord ? ReadTexcoord(texcoord, v, scale) : std::array<float, 2>{},
            .normal = has_normal ? ReadNormal(normal, v) : std::array<u16, 4>{},
        };
        surface.texcoord1 = has_texcoord1 ? ReadTexcoord(texcoord1, v, scale1) : surface.texcoord;
        surface.normal[3] = ToHalf(ReadPositionW(position, v));
        surfaces[BoxVertices + v] = surface;
        Vertex vertex{
            .colour = has_colour ? Read<std::array<u8, 4>>(colour.base + u64{v} * colour.stride)
                                 : std::array<u8, 4>{255, 255, 255, 255},
            .tangent = has_tangents ? ReadNormal(tangent, v) : std::array<u16, 4>{},
            .binormal = has_tangents ? ReadNormal(binormal, v) : std::array<u16, 4>{},
        };
        if (skinned && !ReadVertexSkin(skin, v, vertex.bones, vertex.weights)) {
            no_skin[v] = 1;
            vertex.bones = {};
            vertex.weights = {1.0f, 0.0f, 0.0f, 0.0f};
        }
        std::memcpy(out, &vertex, sizeof(vertex));
        out += sizeof(vertex);
    }
    u32 bad = 0;
    u32 padding = 0;
    constexpr float Far = std::numeric_limits<float>::max();
    std::array<Position, BoxVertices> box{Position{Far, Far, Far}, Position{-Far, -Far, -Far}};
    for (u32 i = 0; i < indices; i++) {
        u32 index =
            wide ? Read<u32>(index_address + i * 4ull) : Read<u16>(index_address + i * 2ull);
        if (index >= position.records) {
            bad += drawn[i];
            padding += 1 - drawn[i];
            index = 0;
        }
        // A buffer's last records may be padding that no draw reads, its skin anything.
        skinned &= no_skin.empty() || drawn[i] == 0 || no_skin[index] == 0;
        for (u32 k = 0; k < 3 && drawn[i] != 0; k++) {
            box[0][k] = std::min(box[0][k], positions[BoxVertices + index][k]);
            box[1][k] = std::max(box[1][k], positions[BoxVertices + index][k]);
        }
        const u16 narrow = static_cast<u16>(index);
        std::memcpy(out, &narrow, sizeof(narrow));
        out += sizeof(narrow);
    }
    std::ranges::copy(box, positions);
    const std::span list{reinterpret_cast<u16*>(out) - indices, indices};
    if (skinned) {
        DropNowhere(mesh, skin, list);
    }
    const std::span vertices{reinterpret_cast<Vertex*>(surfaces + job.vertices) + BoxVertices,
                             position.records};
    MergePlaces({positions + BoxVertices, position.records},
                skinned ? vertices : std::span<Vertex>{}, list, list.data() + indices);
    PlacesFirst({positions + BoxVertices, position.records},
                {surfaces + BoxVertices, position.records}, vertices,
                {list.data(), u64{indices} * 2});
    job.split = skinned && indices <= MostSplitIndices;
    if (job.split) {
        ShareSplits(job.data, indices);
    }
    if (bad != 0 && g_logged_rejects.fetch_add(1, std::memory_order_relaxed) < LoggedRejects) {
        LogMesh("not taken (indices)", mesh, serial, position, indices, wide);
        LOG_INFO(Render_Vulkan, "GRRport: {} drawn indices past the vertices, {} padding", bad,
                 padding);
    }
    std::scoped_lock lock{g_mutex};
    g_counts.padding += padding;
    g_counts.no_texcoord += has_texcoord ? 0 : 1;
    g_counts.no_normal += has_normal ? 0 : 1;
    g_counts.other_colour += colour_slot && !has_colour ? 1 : 0;
    g_counts.skinned += skinned ? 1 : 0;
    job.skinned = skinned;
    g_counts.bad_skin += has_skin && !skinned ? 1 : 0;
    if (bad != 0) {
        g_counts.bad_indices++;
        return;
    }
    if (g_free.empty() && g_unused == Chunks * ChunkSize) {
        g_counts.no_room++;
        return;
    }
    if (g_free.empty()) {
        job.handle = g_unused++;
        if ((job.handle & (ChunkSize - 1)) == 0) {
            g_chunk_memory.push_back(std::make_unique<Resident[]>(ChunkSize));
            g_chunks[job.handle >> ChunkBits].store(g_chunk_memory.back().get(),
                                                    std::memory_order_release);
        }
    } else {
        job.handle = g_free.back();
        g_free.pop_back();
    }
    if (!g_table.Insert(Entry(serial, job.handle))) {
        g_free.push_back(job.handle);
        g_counts.collisions++;
        return;
    }
    g_job_bytes += job.data.size();
    g_jobs.push_back(std::move(job));
}

// Stops drawing the mesh the game is freeing, and hands its handle to the render thread.
void Unregister(u64 mesh) {
    if (Read<u64>(mesh + MeshIndexBuffer) == 0) {
        return;
    }
    const u32 serial = Read<u32>(mesh + SerialOffset);
    std::scoped_lock lock{g_mutex};
    const u64 value = g_table.Load(serial);
    if (value == 0 || !g_table.Exchange(value, 0)) {
        return;
    }
    g_unloaded.push_back(static_cast<u32>(value & HandleMask) - 1);
}

void PS4_SYSV_ABI OnBuilt(u32, const Hooks::Arguments* arguments, u64) {
    if (arguments->rdx != 0) {
        Register(arguments->rdx);
    }
}

void PS4_SYSV_ABI OnFreeFile(u32, const Hooks::Registers* registers, u64) {
    const u64 file = registers->rdx;
    if (file == 0) {
        return;
    }
    const s32 count = Read<s32>(file + FileMeshCount);
    const u64 entries = Read<u64>(file + FileBase) + Read<s32>(file + FileMeshOffset);
    for (s32 i = 0; i < count; i++) {
        const u64 mesh = Read<u64>(entries + i * FileEntryBytes);
        if (mesh != 0) {
            Unregister(mesh);
        }
    }
}

void PS4_SYSV_ABI OnFreeMesh(u32, const Hooks::Registers* registers, u64) {
    if (registers->rdx != 0) {
        Unregister(registers->rdx);
    }
}

Allocation& AllocationAt(u32 handle) {
    if (handle >= g_allocations.size()) {
        g_allocations.resize(handle + 1);
    }
    return g_allocations[handle];
}

void Free(Pool& pool, Place& place) {
    if (place.allocation != VK_NULL_HANDLE) {
        vmaVirtualFree(pool.regions[place.region].block, place.allocation);
        place = {};
    }
}

// Adds a quarter to pool, or room for units more when they are more: copies the old buffer into the
// new one in cmd. False when the device has no buffer or memory that large.
bool Grow(Pool& pool, u64 units, vk::CommandBuffer cmd, u64 frame) {
    // Hundreds of meshes may wait: a failed allocation for each would stall the frame.
    if (frame == g_failed_growth) {
        return false;
    }
    const auto& dl = g_device->dispatch;
    const u64 added = Common::AlignUp(std::max(pool.units / 4, units), PoolUnits);
    const u64 bytes = (pool.units + added) * pool.unit_bytes;
    Buffer bigger;
    VmaVirtualBlock block = VK_NULL_HANDLE;
    const VmaVirtualBlockCreateInfo info{.size = added};
    if (bytes <= g_max_buffer_bytes) {
        bigger = g_memory->CreateBuffer(bytes,
                                        pool.usage | vk::BufferUsageFlagBits::eTransferSrc |
                                            vk::BufferUsageFlagBits::eTransferDst,
                                        Placement::Device);
    }
    if (!bigger.buffer || vmaCreateVirtualBlock(&info, &block) != VK_SUCCESS) {
        if (bigger.buffer) {
            g_memory->Destroy(bigger);
        }
        LOG_WARNING(Render_Vulkan,
                    "GRRport: the mesh {} pool cannot grow to {} MB (the device's largest buffer "
                    "is {} MB)",
                    pool.name, bytes >> 20, g_max_buffer_bytes >> 20);
        g_failed_growth = frame;
        return false;
    }
    // The uploads into the old buffer, of earlier frames and this one, before its copy; the copy
    // before this frame's uploads into the same range.
    const vk::MemoryBarrier before{
        .srcAccessMask = vk::AccessFlagBits::eTransferWrite,
        .dstAccessMask = vk::AccessFlagBits::eTransferRead,
    };
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eTransfer,
                        {}, before, nullptr, nullptr, dl);
    std::array<vk::BufferCopy, 3> copies;
    u32 count = 0;
    for (u64 start = 0; const u64 part : pool.parts) {
        if (part != 0) {
            copies[count++] = {
                .srcOffset = pool.units * start,
                .dstOffset = (pool.units + added) * start,
                .size = pool.units * part,
            };
        }
        start += part;
    }
    cmd.copyBuffer(pool.buffer.buffer, bigger.buffer, count, copies.data(), dl);
    const vk::MemoryBarrier after{
        .srcAccessMask = vk::AccessFlagBits::eTransferWrite,
        .dstAccessMask = vk::AccessFlagBits::eTransferWrite,
    };
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eTransfer,
                        {}, after, nullptr, nullptr, dl);
    g_old_buffers.push_back({pool.buffer, frame});
    pool.buffer = bigger;
    pool.regions.push_back({block, pool.units});
    pool.units += added;
    LOG_INFO(Render_Vulkan, "GRRport: the mesh {} pool grew to {} MB", pool.name, bytes >> 20);
    return true;
}

// A place for units in pool, which grows when no region has room; false when it cannot.
bool Allocate(Pool& pool, u64 units, vk::CommandBuffer cmd, u64 frame, Place& place, u64& first) {
    const VmaVirtualAllocationCreateInfo info{.size = units, .alignment = pool.alignment};
    for (u32 r = 0; r < pool.regions.size(); r++) {
        VkDeviceSize offset = 0;
        if (vmaVirtualAllocate(pool.regions[r].block, &info, &place.allocation, &offset) ==
            VK_SUCCESS) {
            place.region = r;
            first = pool.regions[r].first + offset;
            return true;
        }
    }
    return Grow(pool, units, cmd, frame) && Allocate(pool, units, cmd, frame, place, first);
}

// Frees the memory of the unloaded meshes no frame in flight draws.
void Retire(u64 frame, u64 completed) {
    std::vector<u32> unloaded;
    {
        std::scoped_lock lock{g_mutex};
        unloaded.swap(g_unloaded);
    }
    // The scenes captured before the unload are this frame's and at most those of the ring's other
    // slots, drawn one a frame.
    for (const u32 handle : unloaded) {
        g_retiring.push_back({handle, frame + SceneRing::Slots - 1});
    }
    std::erase_if(g_retiring, [completed](const Retiring& r) {
        if (completed < r.frame) {
            return false;
        }
        Allocation& allocation = AllocationAt(r.handle);
        if (allocation.vertices.allocation != VK_NULL_HANDLE) {
            Free(g_vertices, allocation.vertices);
            Free(g_indices, allocation.indices);
            g_vertex_used -= allocation.vertex_bytes;
            g_index_used -= allocation.index_bytes;
            g_resident_count--;
        }
        allocation = {};
        std::scoped_lock lock{g_mutex};
        g_free.push_back(r.handle);
        return true;
    });
    std::erase_if(g_old_buffers, [completed](OldBuffer& old) {
        if (completed < old.frame) {
            return false;
        }
        g_memory->Destroy(old.buffer);
        return true;
    });
}

// Drops a job that will never be uploaded; its handle is retired with the unloaded ones.
void Drop(const Job& job, u64 frame) {
    std::scoped_lock lock{g_mutex};
    if (g_table.Exchange(Entry(job.serial, job.handle), 0)) {
        g_retiring.push_back({job.handle, frame});
    }
}

} // namespace

u16 ToHalf(float value) {
    const u32 bits = std::bit_cast<u32>(value);
    const u32 sign = (bits >> 16) & 0x8000u;
    const s32 exponent = static_cast<s32>((bits >> 23) & 0xff) - 127 + 15;
    if (exponent <= 0) {
        return static_cast<u16>(sign);
    }
    if (exponent >= 31) {
        return static_cast<u16>(sign | 0x7c00u);
    }
    // A carry out of the mantissa raises the exponent, as rounding should.
    return static_cast<u16>((sign | (static_cast<u32>(exponent) << 10)) +
                            (((bits & 0x7fffffu) + 0x1000u) >> 13));
}

bool Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    const auto ok = [](Hooks::Result r) {
        return r == Hooks::Result::Hooked || r == Hooks::Result::Chained;
    };
    if (!ok(Hooks::ObserveReturn(module_base, Build, c, capacity, &OnBuilt, 0)) ||
        !ok(Hooks::ObserveEntry(module_base, FreeFile, c, capacity, &OnFreeFile, 0)) ||
        !ok(Hooks::ObserveEntry(module_base, FreeMesh, c, capacity, &OnFreeMesh, 0))) {
        LOG_ERROR(Render_Vulkan, "GRRport: the mesh build or free is not the expected code");
        return false;
    }
    return true;
}

float ScreensOf(u64 mesh, u32 first_index, u32 index_count,
                const std::array<float, 16>& world_view_proj) {
    const Sharp position = ReadSharp(mesh + MeshSharps);
    const u64 indices = Read<u64>(Read<u64>(mesh + MeshIndexBuffer));
    const bool wide = Read<u32>(mesh + MeshIndex32) != 0;
    // By a few of its triangles, evenly apart.
    const u32 step = std::max(index_count / 3 / SharedTriangles, 1u);
    float screens = 0.0f;
    for (u32 t = 0; t < index_count / 3; t += step) {
        std::array<Position, 3> corners;
        for (u32 k = 0; k < corners.size(); k++) {
            const u64 i = u64{first_index} + t * 3 + k;
            const u32 v = wide ? Read<u32>(indices + i * 4) : Read<u16>(indices + i * 2);
            corners[k] = ReadPosition(position, v < position.records ? v : 0);
        }
        screens += Scene::ScreenShare(world_view_proj, corners);
    }
    return screens * step;
}

bool Find(u64 mesh, Resident& resident) {
    const u64 value = g_table.Load(Read<u32>(mesh + SerialOffset));
    if ((value & ReadyBit) == 0) {
        return false;
    }
    resident = ResidentAt(static_cast<u32>(value & HandleMask) - 1);
    return true;
}

void FetchEntry(u64 mesh) {
    g_table.Fetch(Read<u32>(mesh + SerialOffset));
}

void FetchResident(u64 mesh) {
    if (const u64 value = g_table.Load(Read<u32>(mesh + SerialOffset)); (value & ReadyBit) != 0) {
        const Resident& resident = ResidentAt(static_cast<u32>(value & HandleMask) - 1);
        __builtin_prefetch(&resident);
    }
}

bool Create(const Device& device, Memory& memory, u32 slots) {
    g_device = &device;
    g_memory = &memory;
    // The largest allocation (Vulkan 1.1), and the largest buffer where the driver states one
    // (VK_KHR_maintenance4, core in 1.3; the renderer asks for 1.2).
    g_max_buffer_bytes =
        device.gpu
            .getProperties2<vk::PhysicalDeviceProperties2,
                            vk::PhysicalDeviceMaintenance3Properties>(device.dispatch)
            .get<vk::PhysicalDeviceMaintenance3Properties>()
            .maxMemoryAllocationSize;
    const auto [result, extensions] =
        device.gpu.enumerateDeviceExtensionProperties(nullptr, device.dispatch);
    if (std::ranges::any_of(extensions, [](const vk::ExtensionProperties& e) {
            return std::string_view{e.extensionName.data()} == VK_KHR_MAINTENANCE_4_EXTENSION_NAME;
        })) {
        g_max_buffer_bytes =
            std::min(g_max_buffer_bytes,
                     device.gpu
                         .getProperties2<vk::PhysicalDeviceProperties2,
                                         vk::PhysicalDeviceMaintenance4Properties>(device.dispatch)
                         .get<vk::PhysicalDeviceMaintenance4Properties>()
                         .maxBufferSize);
    }
    // The vertex pool counts vertices: VMA's alignments are powers of two, a vertex is not.
    bool made = true;
    for (Pool* pool : {&g_vertices, &g_indices}) {
        pool->units = Common::AlignDown(
            (pool == &g_vertices ? VertexBytes : IndexBytes) / pool->unit_bytes, PoolUnits);
        pool->buffer = memory.CreateBuffer(pool->units * pool->unit_bytes,
                                           pool->usage | vk::BufferUsageFlagBits::eTransferSrc |
                                               vk::BufferUsageFlagBits::eTransferDst,
                                           Placement::Device);
        const VmaVirtualBlockCreateInfo info{.size = pool->units};
        VmaVirtualBlock block = VK_NULL_HANDLE;
        made = made && pool->buffer.buffer && vmaCreateVirtualBlock(&info, &block) == VK_SUCCESS;
        pool->regions.push_back({block, 0});
    }
    for (u32 i = 0; i < slots; i++) {
        g_staging.push_back(memory.CreateBuffer(StagingBytes, vk::BufferUsageFlagBits::eTransferSrc,
                                                Placement::Staging));
    }
    if (!made ||
        std::ranges::any_of(g_staging, [](const Buffer& b) { return b.mapped == nullptr; })) {
        LOG_ERROR(Render_Vulkan, "GRRport: no memory for the meshes");
        return false;
    }
    LOG_INFO(Render_Vulkan,
             "GRRport: meshes: {} MB of positions, {} MB of indices, {} MB of staging per frame",
             VertexBytes >> 20, IndexBytes >> 20, StagingBytes >> 20);
    return true;
}

void Upload(vk::CommandBuffer cmd, u32 slot, u64 frame, u64 completed) {
    Retire(frame, completed);

    // The frame's jobs within the staging buffer's size, or one larger job alone, for which the
    // slot's staging buffer grows (no frame in flight uses it).
    std::vector<Job> jobs;
    u64 staged = 0;
    {
        std::scoped_lock lock{g_mutex};
        while (!g_jobs.empty()) {
            const u64 bytes = g_jobs.front().data.size();
            if (staged != 0 && staged + bytes > g_staging[slot].size) {
                break;
            }
            staged += bytes;
            g_job_bytes -= bytes;
            jobs.push_back(std::move(g_jobs.front()));
            g_jobs.pop_front();
            if (staged > g_staging[slot].size) {
                break;
            }
        }
    }
    if (staged > g_staging[slot].size) {
        Buffer bigger = g_memory->CreateBuffer(staged, vk::BufferUsageFlagBits::eTransferSrc,
                                               Placement::Staging);
        if (bigger.mapped == nullptr) {
            LOG_WARNING(Render_Vulkan, "GRRport: no staging memory for a mesh of {} MB",
                        staged >> 20);
            std::scoped_lock lock{g_mutex};
            for (auto job = jobs.rbegin(); job != jobs.rend(); ++job) {
                g_job_bytes += job->data.size();
                g_jobs.push_front(std::move(*job));
            }
            return;
        }
        g_memory->Destroy(g_staging[slot]);
        g_staging[slot] = bigger;
    }

    const auto& dl = g_device->dispatch;
    const Buffer& staging = g_staging[slot];
    u64 offset = 0;
    std::vector<const Job*> uploaded;
    std::vector<Job> later;
    const u64 pools = g_vertices.units + g_indices.units;
    for (Job& job : jobs) {
        // A mesh freed since its build is retired with the unloaded ones.
        if (g_table.Load(job.serial) != Entry(job.serial, job.handle)) {
            continue;
        }
        const u32 vertex_bytes = job.vertices * static_cast<u32>(VertexSize);
        const u32 position_bytes = job.vertices * static_cast<u32>(sizeof(Position));
        const u32 surface_bytes = job.vertices * static_cast<u32>(sizeof(Surface));
        const u32 index_bytes = static_cast<u32>(job.data.size()) - vertex_bytes;
        Allocation allocation{.vertex_bytes = vertex_bytes, .index_bytes = index_bytes};
        u64 vertex_offset = 0;
        u64 index_offset = 0;
        if (!Allocate(g_vertices, job.vertices, cmd, frame, allocation.vertices, vertex_offset) ||
            !Allocate(g_indices, index_bytes, cmd, frame, allocation.indices, index_offset)) {
            Free(g_vertices, allocation.vertices);
            if (job.tries < UploadTries) {
                Textures::MakeRoom();
                job.tries++;
                later.push_back(std::move(job));
                continue;
            }
            {
                std::scoped_lock lock{g_mutex};
                g_counts.no_room++;
            }
            Drop(job, frame);
            continue;
        }
        std::memcpy(staging.mapped + offset, job.data.data(), job.data.size());
        const std::array vertex_copies{
            vk::BufferCopy{
                .srcOffset = offset,
                .dstOffset = vertex_offset * sizeof(Position),
                .size = position_bytes,
            },
            vk::BufferCopy{
                .srcOffset = offset + position_bytes,
                .dstOffset = SurfacesOffset() + vertex_offset * sizeof(Surface),
                .size = surface_bytes,
            },
            vk::BufferCopy{
                .srcOffset = offset + position_bytes + surface_bytes,
                .dstOffset = AttributesOffset() + vertex_offset * sizeof(Vertex),
                .size = vertex_bytes - position_bytes - surface_bytes,
            },
        };
        cmd.copyBuffer(staging.buffer, g_vertices.buffer.buffer, vertex_copies, dl);
        const vk::BufferCopy index_copy{
            .srcOffset = offset + vertex_bytes,
            .dstOffset = index_offset,
            .size = index_bytes,
        };
        cmd.copyBuffer(staging.buffer, g_indices.buffer.buffer, index_copy, dl);
        offset += job.data.size();
        AllocationAt(job.handle) = allocation;
        ResidentAt(job.handle) = {
            .first_vertex = static_cast<u32>(vertex_offset) + BoxVertices,
            .first_index = static_cast<u32>(index_offset / sizeof(u16)),
            .index_count = job.indices,
            .skinned = job.skinned,
            .split = job.split,
        };
        std::memcpy(&ResidentAt(job.handle).box, job.data.data(), sizeof(Resident::box));
        g_resident_count++;
        g_vertex_used += vertex_bytes;
        g_index_used += index_bytes;
        uploaded.push_back(&job);
    }
    if (!later.empty()) {
        std::scoped_lock lock{g_mutex};
        for (auto job = later.rbegin(); job != later.rend(); ++job) {
            g_job_bytes += job->data.size();
            g_jobs.push_front(std::move(*job));
        }
    }
    // A grown pool's copy is read by this frame's draws too.
    if (uploaded.empty() && g_vertices.units + g_indices.units == pools) {
        return;
    }
    const vk::MemoryBarrier barrier{
        .srcAccessMask = vk::AccessFlagBits::eTransferWrite,
        .dstAccessMask = vk::AccessFlagBits::eVertexAttributeRead | vk::AccessFlagBits::eIndexRead |
                         vk::AccessFlagBits::eShaderRead,
    };
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer,
                        vk::PipelineStageFlagBits::eVertexInput |
                            vk::PipelineStageFlagBits::eVertexShader |
                            vk::PipelineStageFlagBits::eComputeShader,
                        {}, barrier, nullptr, nullptr, dl);
    // A mesh freed during the upload keeps its memory until it is retired.
    std::scoped_lock lock{g_mutex};
    for (const Job* job : uploaded) {
        const u64 value = Entry(job->serial, job->handle);
        g_table.Exchange(value, value | ReadyBit);
    }
    g_counts.uploaded += static_cast<u32>(uploaded.size());
    g_counts.uploaded_bytes += offset;
}

vk::Buffer VertexBuffer() {
    return g_vertices.buffer.buffer;
}

vk::DeviceSize SurfacesOffset() {
    return g_vertices.units * sizeof(Position);
}

vk::DeviceSize AttributesOffset() {
    return g_vertices.units * (sizeof(Position) + sizeof(Surface));
}

vk::Buffer IndexBuffer() {
    return g_indices.buffer.buffer;
}

vk::DeviceSize IndexSize() {
    return g_indices.buffer.size;
}

vk::DeviceSize LargestBuffer() {
    return std::max(g_vertices.buffer.size, g_indices.buffer.size);
}

Stats TakeStats() {
    std::scoped_lock lock{g_mutex};
    Stats stats = g_counts;
    stats.resident = g_resident_count;
    stats.waiting = static_cast<u32>(g_jobs.size());
    stats.waiting_bytes = g_job_bytes;
    stats.vertex_bytes = g_vertex_used;
    stats.index_bytes = g_index_used;
    stats.vertex_pool_bytes = g_vertices.units * g_vertices.unit_bytes;
    stats.index_pool_bytes = g_indices.units * g_indices.unit_bytes;
    g_counts.uploaded = 0;
    g_counts.uploaded_bytes = 0;
    return stats;
}

} // namespace GrrPort::Grr::Meshes
