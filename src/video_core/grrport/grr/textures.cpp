// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include <queue>
#include <xxhash.h>

#include "common/logging/log.h"
#include "video_core/amdgpu/pixel_format.h"
#include "video_core/amdgpu/resource.h"
#include "video_core/amdgpu/tiling.h"
#include "video_core/grrport/grr/device.h"
#include "video_core/grrport/grr/scene_ring.h"
#include "video_core/grrport/grr/serial_table.h"
#include "video_core/grrport/grr/shaders/grr_detile_macro_128_comp.h"
#include "video_core/grrport/grr/shaders/grr_detile_macro_32_comp.h"
#include "video_core/grrport/grr/shaders/grr_detile_macro_64_comp.h"
#include "video_core/grrport/grr/shaders/grr_detile_micro_128_comp.h"
#include "video_core/grrport/grr/shaders/grr_detile_micro_32_comp.h"
#include "video_core/grrport/grr/shaders/grr_detile_micro_64_comp.h"
#include "video_core/grrport/grr/textures.h"
#include "video_core/grrport/hooks.h"
#include "video_core/grrport/settings.h"
#include "video_core/renderer_vulkan/liverpool_to_vk.h"
#include "video_core/texture_cache/tile.h"

namespace GrrPort::Grr::Textures {

namespace {

// FUN_00415e60(owner, texture, gnf, index, ?) builds a texture object from texture index of GNF
// data (FUN_0041bd20): its memory record at +0x18, the serial of its creation at +0x20 and its T#
// at +0x28, whose data the memory holds. FUN_0041c040(texture, owner) frees the memory and clears
// the serial.
constexpr Hooks::Entry Build{0x415e60, 6, Hooks::FramePrologueR14};
// Its copy of the pixels into the memory, which only a GPU read: here they come from the file.
constexpr Hooks::Entry CopyPixels{0x41bdde, 5, {0xe8, 0x7d, 0x54, 0xff, 0xff}};
// GNF data: "GNF ", the bytes after the first 8 up to the pixels, the count of textures and their
// T#s, each with the offset of its pixels first and their size last. A build from other data makes
// a stand-in of 4 x 4 texels, which it writes to the memory.
constexpr u32 GnfMagic = 0x20464e47;
constexpr u64 GnfContents = 0x4;
constexpr u64 GnfCount = 0x9;
constexpr u64 GnfSharps = 0x10;
constexpr u64 SharpBytes = 0x20;
constexpr u64 SharpSize = 0x1c;
// FUN_0041ba60(texture, owner, serial, format, width, height, ...) builds a texture whose data the
// game writes afterwards (the fonts' glyphs through sceFont, the movies' planes, solid colours, a
// failed GNF build's stand-in); FUN_0041bb70(texture, owner, serial, header, ?) one from an image
// header, whose pixels its caller writes. Both store the serial at +0x20 as they return.
constexpr Hooks::Entry RuntimeBuild{0x41ba60, 6, Hooks::FramePrologue};
constexpr Hooks::Entry HeaderBuild{0x41bb70, 6, Hooks::FramePrologue};
// FUN_0041bef0(texture, owner, serial, source) builds a texture from a copy of source's data: the
// still a comic's panel or the UI keeps of a movie.
constexpr Hooks::Entry StillBuild{0x41bef0, 6, Hooks::FramePrologue};
// The serials of run-time textures' copies, above the game's.
constexpr u32 CopySerials = 0x80000000;
constexpr u32 CopySerialTries = 16;
// push rbp; mov rbp, rsp; push rbx.
constexpr Hooks::Entry Free{0x41c040, 5, {0x55, 0x48, 0x89, 0xe5, 0x53}};

constexpr u64 TextureMemory = 0x18;
constexpr u64 TextureSerial = 0x20;
constexpr u64 TextureSharp = 0x28;
constexpr u64 TextureSampler = 0x48;
// A buffer record: the address, then the size in bytes.
constexpr u64 RecordBytes = 0x8;

// Resident textures, and the table of their serials: an entry holds serial << 32, the ready bit
// once the texture is uploaded, and its handle + 1, which is its descriptor. The array leaves
// ReservedImages of the device's sampled images a stage to the other bindings; a driver that
// states no limit (AMD's 2^32 - 1) gets LargestArray, the most NVIDIA's state, which keeps the
// layout's size clear of overflow in drivers.
constexpr u32 ReservedImages = 64;
constexpr u32 LargestArray = 1u << 20;
constexpr u64 ReadyBit = 1ull << 31;
constexpr u64 HandleMask = ReadyBit - 1;

// The upload budget of one frame and the most detiles it records; a texture larger than it is
// staged alone in staging and scratch buffers grown to its size. Each upload in the staging buffer
// holds the detile parameters, then the texture data.
constexpr u64 StagingBytes = 32_MB;
constexpr u32 DetilesPerFrame = 256;
constexpr u64 ParamsBytes = 256;
constexpr u64 Alignment = 256;
// The workgroups of one detile dispatch: the least maxComputeWorkGroupCount[0] Vulkan allows.
constexpr u32 GroupsPerDispatch = 65535;
constexpr u32 LoggedRejects = 8;

// The tilings the detile shaders convert, and the bits per texel or block of each shader.
constexpr std::array<AmdGpu::TileMode, 4> TileModes{
    AmdGpu::TileMode::Display1DThin,
    AmdGpu::TileMode::Display2DThin,
    AmdGpu::TileMode::Thin1DThin,
    AmdGpu::TileMode::Thin2DThin,
};
constexpr std::array<u32, 3> BlockBits{32, 64, 128};
// 8-bit texels in 1D thin tiling (8 x 8 tiles, no bank or pipe swizzle), untiled on the CPU while
// staged: the shaders would need 8-bit storage, a feature not every GPU has.
constexpr u32 ByteBits = 8;

// detile.comp's parameters. For block-compressed formats the pitch and height count blocks.
struct DetileParams {
    u32 micro_tiled_mips;
    u32 num_mips;
    std::array<VideoCore::MipInfo, VideoCore::MAX_MIPS> mips;
};
static_assert(sizeof(DetileParams) <= ParamsBytes);

namespace LiverpoolToVK = Vulkan::LiverpoolToVK;

template <typename T>
T Read(u64 address) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(T));
    return value;
}

u64 AlignUp(u64 value, u64 alignment) {
    return (value + alignment - 1) & ~(alignment - 1);
}

// A texture's data, as its T# lays it out, and its image.
struct Layout {
    vk::Format format;
    vk::ComponentMapping mapping;
    vk::Extent2D extent;
    // The levels of the data, and of the image: at most a full chain.
    u32 data_levels;
    u32 levels;
    u32 bits;
    bool block;
    AmdGpu::TileMode tile_mode;
    u32 size;
    u32 micro_tiled_mips;
    std::array<VideoCore::MipInfo, VideoCore::MAX_MIPS> mips;
};

enum class Kind {
    Converted,
    Not2d,
    Unsupported,
};

bool ValidSwizzle(AmdGpu::CompSwizzle swizzle) {
    const u32 raw = static_cast<u32>(swizzle);
    return raw <= 1 || (raw >= 4 && raw <= 7);
}

bool Tiled(AmdGpu::TileMode tile_mode) {
    return tile_mode != AmdGpu::TileMode::DisplayLinearAligned;
}

// Whether the renderer converts the texture sharp describes, and its layout when it does.
Kind Describe(const AmdGpu::Image& sharp, Layout& layout) {
    if (sharp.GetType() != AmdGpu::ImageType::Color2D || sharp.NumLayers() != 1 ||
        sharp.base_level != 0 || sharp.alt_tile_mode != 0 || sharp.Address() == 0) {
        return Kind::Not2d;
    }
    const AmdGpu::TileMode tile_mode = sharp.GetTileMode();
    if ((Tiled(tile_mode) && std::ranges::find(TileModes, tile_mode) == TileModes.end()) ||
        static_cast<u32>(sharp.GetDataFmt()) >= 64 ||
        static_cast<u32>(sharp.GetNumberFmt()) >= 16) {
        return Kind::Unsupported;
    }
    const AmdGpu::CompMapping select = sharp.DstSelect();
    layout.format = LiverpoolToVK::surface_format_table[LiverpoolToVK::GetSurfaceFormatTableIndex(
        sharp.GetDataFmt(), sharp.GetNumberFmt())];
    layout.bits = AmdGpu::NumBitsPerBlock(sharp.GetDataFmt());
    // Linear textures are copied as they are, whatever their texel size.
    const bool bytes = layout.bits == ByteBits && tile_mode == AmdGpu::TileMode::Thin1DThin;
    if (layout.format == vk::Format::eUndefined ||
        (std::ranges::find(BlockBits, layout.bits) == BlockBits.end() && !bytes &&
         Tiled(tile_mode)) ||
        !ValidSwizzle(select.r) || !ValidSwizzle(select.g) || !ValidSwizzle(select.b) ||
        !ValidSwizzle(select.a)) {
        return Kind::Unsupported;
    }
    layout.mapping = LiverpoolToVK::ComponentMapping(select);
    layout.extent = {static_cast<u32>(sharp.width) + 1, static_cast<u32>(sharp.height) + 1};
    layout.data_levels = std::max(sharp.NumLevels(), 1u);
    layout.levels = std::min<u32>(
        layout.data_levels, std::bit_width(std::max(layout.extent.width, layout.extent.height)));
    layout.block = AmdGpu::IsBlockCoded(sharp.GetDataFmt());
    layout.tile_mode = tile_mode;
    VideoCore::ComputeImageSize(sharp.Pitch(), layout.extent.height, 1, layout.data_levels, 1,
                                layout.bits, layout.block, sharp.pow2pad != 0, tile_mode,
                                AmdGpu::GetArrayMode(tile_mode), &layout.size,
                                &layout.micro_tiled_mips, layout.mips.data());
    return Kind::Converted;
}

u64 Entry(u32 serial, u32 handle) {
    return (u64{serial} << 32) | (handle + 1);
}

// Copies 8-bit texels in 1D thin tiling to rows of each level's pitch. In a tile of 8 x 8 texels,
// texel i lies at x = bits 0, 2, 4 of i and y = bits 1, 3, 5 (ADDR_SURF_THIN_MICRO_TILING); the
// tiles of a level follow each other along its rows.
void UntileBytes(const Layout& layout, std::span<const u8> tiled, u8* linear) {
    for (u32 level = 0; level < layout.data_levels; level++) {
        const VideoCore::MipInfo& mip = layout.mips[level];
        const u32 tiles_across = mip.pitch / 8;
        const u64 end = u64{mip.offset} + u64{mip.pitch} * mip.height;
        if (tiles_across == 0 || end > tiled.size()) {
            continue;
        }
        for (u32 tile = 0; tile < tiles_across * (mip.height / 8u); tile++) {
            const u32 x0 = tile % tiles_across * 8;
            const u32 y0 = tile / tiles_across * 8;
            const u8* const source = tiled.data() + mip.offset + tile * 64ull;
            for (u32 i = 0; i < 64; i++) {
                const u32 x = (i & 1) | ((i >> 1) & 2) | ((i >> 2) & 4);
                const u32 y = ((i >> 1) & 1) | ((i >> 2) & 2) | ((i >> 3) & 4);
                linear[mip.offset + u64{y0 + y} * mip.pitch + x0 + x] = source[i];
            }
        }
    }
}

struct Job {
    u32 handle;
    u32 serial;
    Layout layout;
    std::vector<u8> data;
};

SerialTable g_table;
// The device's most descriptors for the array (FirstDescriptors until Create).
u32 g_max_descriptors = FirstDescriptors;
// By handle, whether the texture is opaque (IsOpaque), set before its table entry.
std::array<std::atomic<bool>, LargestArray> g_opaque{};

// Guards the handles, the jobs, the unloaded handles and the counters below.
std::mutex g_mutex;
// The lowest goes first: below FirstDescriptors a queued texture already has a descriptor.
std::priority_queue<u32, std::vector<u32>, std::greater<>> g_free;
u32 g_unused = 0;
std::deque<Job> g_jobs;
u64 g_job_bytes = 0;
std::vector<u32> g_unloaded;
Stats g_counts{};
// The run-time textures by the game's serial: the serial of their current copy, 0 before the
// first; the last copy drawn, drawn until the current one is resident; the hash of the copied
// data, the T# it was copied from, and the frame it was last checked.
struct Runtime {
    u32 copy = 0;
    u32 previous = 0;
    u64 hash = 0;
    std::array<u32, 8> sharp{};
    u64 checked = ~0ull;
};
std::unordered_map<u32, Runtime> g_runtime;
u32 g_next_copy = CopySerials;
std::atomic<u32> g_logged_rejects{0};

// Render thread only.
struct Slot {
    Buffer staging;
    Buffer scratch;
    vk::DescriptorPool pool;
};
struct Retiring {
    u32 handle;
    // The last frame that can sample the texture.
    u64 frame;
};
const Device* g_device = nullptr;
Memory* g_memory = nullptr;
std::vector<Slot> g_slots;
std::vector<Image> g_images;
std::vector<Retiring> g_retiring;
vk::DescriptorSetLayout g_set_layout;
vk::DescriptorPool g_set_pool;
vk::DescriptorSet g_set;
u32 g_descriptors = 0;
// Sets and pools replaced by larger ones, and the last frame that binds them.
struct OldSet {
    vk::DescriptorPool pool;
    u64 frame;
};
std::vector<OldSet> g_old_sets;

Image& ImageAt(u32 handle) {
    if (handle >= g_images.size()) {
        g_images.resize(handle + 1);
    }
    return g_images[handle];
}
// By a map's top bits (Textures::FindMap): repeated or clamped across, then down.
std::array<vk::Sampler, 4> g_samplers;
Image g_white;
bool g_white_cleared = false;
// The descriptors of queued textures that scenes draw with already, under g_mutex, and whether an
// upload left one of them behind.
std::unordered_set<u32> g_awaited;
bool g_left_behind = false;
vk::DescriptorSetLayout g_detile_set_layout;
vk::PipelineLayout g_detile_layout;
std::array<std::array<vk::Pipeline, BlockBits.size()>, TileModes.size()> g_detile{};
std::unordered_map<VkFormat, bool> g_format_support;
u32 g_resident_count = 0;
u64 g_image_bytes = 0;

void LogReject(const char* what, u64 texture, const AmdGpu::Image& sharp) {
    if (g_logged_rejects.fetch_add(1, std::memory_order_relaxed) >= LoggedRejects) {
        return;
    }
    LOG_INFO(Render_Vulkan,
             "GRRport: texture {:#x} not taken ({}): type {}, {}x{}, {} levels, {} layers, data "
             "format {}, number format {}, tile mode {}",
             texture, what, static_cast<u32>(sharp.GetType()), sharp.width + 1, sharp.height + 1,
             sharp.NumLevels(), sharp.NumLayers(), static_cast<u32>(sharp.GetDataFmt()),
             static_cast<u32>(sharp.GetNumberFmt()), static_cast<u32>(sharp.GetTileMode()));
}

// Whether each texel in data has more than half its alpha. The blocks may lie in any order; padding
// among them counts too. False for the formats it does not read.
bool ReadsOpaque(const Layout& layout, std::span<const u8> data) {
    // Over a half by more than filtering between such texels rounds.
    constexpr u32 Least = 0x88;
    if (layout.mapping.a == vk::ComponentSwizzle::eOne) {
        return true;
    }
    if (layout.mapping.a != vk::ComponentSwizzle::eA &&
        layout.mapping.a != vk::ComponentSwizzle::eIdentity) {
        return false;
    }
    const auto all = [&]<typename T>(auto opaque) {
        for (size_t at = 0; at + sizeof(T) <= data.size(); at += sizeof(T)) {
            T block;
            std::memcpy(&block, &data[at], sizeof(T));
            if (!opaque(block)) {
                return false;
            }
        }
        return true;
    };
    using Halves = std::array<u64, 2>;
    switch (layout.format) {
    case vk::Format::eR8G8B8A8Unorm:
    case vk::Format::eR8G8B8A8Srgb:
        return all.operator()<u32>([](u32 texel) { return texel >> 24 >= Least; });
    case vk::Format::eBc1RgbaUnormBlock:
    case vk::Format::eBc1RgbaSrgbBlock:
        // With the first colour at most the second, texels of the value 3 are clear.
        return all.operator()<u64>([](u64 block) {
            const u64 codes = block >> 32;
            return (block & 0xffff) > ((block >> 16) & 0xffff) ||
                   (codes & (codes >> 1) & 0x55555555) == 0;
        });
    case vk::Format::eBc3UnormBlock:
    case vk::Format::eBc3SrgbBlock:
        // The alphas between two ends; with the first at most the second the value 6 is 0.
        return all.operator()<Halves>([](const Halves& block) {
            const u32 first = block[0] & 0xff;
            const u32 second = (block[0] >> 8) & 0xff;
            const u64 codes = block[0] >> 16;
            // The mask holds the lowest bit of each of the 16 codes.
            return std::min(first, second) >= Least &&
                   (first > second || ((codes >> 2) & (codes >> 1) & ~codes & 0x249249249249) == 0);
        });
    default:
        return false;
    }
}

// Copies the data of the texture the game just built into a job.
void Register(u64 texture, u64 gnf, u32 index) {
    const u32 serial = Read<u32>(texture + TextureSerial);
    const u64 record = Read<u64>(texture + TextureMemory);
    if (serial == 0 || record == 0) {
        std::scoped_lock lock{g_mutex};
        g_counts.no_data++;
        return;
    }
    const auto sharp = Read<AmdGpu::Image>(texture + TextureSharp);
    Layout layout{};
    const Kind kind = Describe(sharp, layout);
    if (kind != Kind::Converted) {
        LogReject(kind == Kind::Not2d ? "not a 2D image" : "format or tiling", texture, sharp);
        std::scoped_lock lock{g_mutex};
        (kind == Kind::Not2d ? g_counts.not_2d : g_counts.unsupported)++;
        return;
    }
    const u64 memory = Read<u64>(record);
    const u64 memory_bytes = Read<u32>(record + RecordBytes);
    const u64 data = sharp.Address();
    if (data < memory || data + layout.size > memory + memory_bytes) {
        LogReject("past its memory", texture, sharp);
        std::scoped_lock lock{g_mutex};
        g_counts.past_memory++;
        return;
    }
    Job job{
        .serial = serial,
        .layout = layout,
        .data = std::vector<u8>(layout.size),
    };
    u64 pixels = data;
    u64 bytes = layout.size;
    if (Read<u32>(gnf) == GnfMagic && index < Read<u8>(gnf + GnfCount)) {
        const u64 entry = gnf + GnfSharps + index * SharpBytes;
        const u64 skipped = data - memory;
        pixels = gnf + 8 + Read<s32>(gnf + GnfContents) + Read<s32>(entry) + skipped;
        bytes = std::min(bytes, std::max<u64>(Read<u32>(entry + SharpSize), skipped) - skipped);
    }
    std::memcpy(job.data.data(), reinterpret_cast<const void*>(pixels), bytes);
    const bool opaque = ReadsOpaque(layout, job.data);
    std::scoped_lock lock{g_mutex};
    if (g_free.empty() && g_unused + 1 >= g_max_descriptors) {
        g_counts.no_room++;
        return;
    }
    if (g_free.empty()) {
        job.handle = g_unused++;
    } else {
        job.handle = g_free.top();
        g_free.pop();
    }
    g_opaque[job.handle].store(opaque, std::memory_order_relaxed);
    if (!g_table.Insert(Entry(serial, job.handle))) {
        g_free.push(job.handle);
        g_counts.collisions++;
        return;
    }
    g_job_bytes += job.data.size();
    g_jobs.push_back(std::move(job));
}

// Takes the serial's entry out of the table and hands its handle to the render thread.
void Unload(u32 serial) {
    std::scoped_lock lock{g_mutex};
    const u64 value = g_table.Load(serial);
    if (value == 0 || !g_table.Exchange(value, 0)) {
        return;
    }
    g_unloaded.push_back(static_cast<u32>(value & HandleMask) - 1);
    // While the window is minimised no upload takes the jobs of the copies made each frame.
    if (serial >= CopySerials) {
        std::erase_if(g_jobs, [serial](const Job& job) {
            g_job_bytes -= job.serial == serial ? job.data.size() : 0;
            return job.serial == serial;
        });
    }
}

// Stops sampling the texture the game is freeing, and its copies.
void Unregister(u64 texture) {
    const u32 serial = Read<u32>(texture + TextureSerial);
    if (serial == 0) {
        return;
    }
    Unload(serial);
    Runtime runtime;
    {
        std::scoped_lock lock{g_mutex};
        const auto it = g_runtime.find(serial);
        if (it == g_runtime.end()) {
            return;
        }
        runtime = it->second;
        g_runtime.erase(it);
    }
    for (const u32 copy : {runtime.copy, runtime.previous}) {
        if (copy != 0) {
            Unload(copy);
        }
    }
}

// The serial's entry, or 0.
u64 Load(u32 serial) {
    const u64 value = g_table.Load(serial);
    return serial != 0 && (value >> 32) == serial ? value : 0;
}

// The descriptor of the serial's entry once its texture is resident, else 0.
u32 Resident(u32 serial) {
    const u64 value = Load(serial);
    return (value & ReadyBit) != 0 ? static_cast<u32>(value & HandleMask) : 0;
}

// The descriptor of the serial's entry, its texture resident or queued, or 0.
u32 Queued(u32 serial) {
    return static_cast<u32>(Load(serial) & HandleMask);
}

// Queues a copy of a run-time texture's data under a serial of its own, which it returns; 0 when
// it found no handle or table entry. A first one goes before the jobs that wait.
u32 Copy(const Layout& layout, u64 data, bool first = false) {
    Job job{
        .layout = layout,
        .data = std::vector<u8>(layout.size),
    };
    std::memcpy(job.data.data(), reinterpret_cast<const void*>(data), layout.size);
    const bool opaque = ReadsOpaque(layout, job.data);
    std::scoped_lock lock{g_mutex};
    if (g_free.empty() && g_unused + 1 >= g_max_descriptors) {
        g_counts.no_room++;
        return 0;
    }
    if (g_free.empty()) {
        job.handle = g_unused++;
    } else {
        job.handle = g_free.top();
        g_free.pop();
    }
    g_opaque[job.handle].store(opaque, std::memory_order_relaxed);
    for (u32 i = 0; i < CopySerialTries; i++) {
        const u32 serial = g_next_copy;
        g_next_copy = g_next_copy == ~0u ? CopySerials : g_next_copy + 1;
        if (g_table.Insert(Entry(serial, job.handle))) {
            job.serial = serial;
            g_job_bytes += job.data.size();
            g_jobs.insert(first ? g_jobs.begin() : g_jobs.end(), std::move(job));
            g_counts.runtime_copies++;
            return serial;
        }
    }
    g_free.push(job.handle);
    g_counts.collisions++;
    return 0;
}

// A movie's frame: copies of its planes, unloaded with the last picture that shows it, and the part
// of their width it fills.
struct MovieFrame {
    MovieFrame(u32 chroma_, u32 luma_, u32 crop_) : chroma{chroma_}, luma{luma_}, crop{crop_} {}
    ~MovieFrame() {
        for (const u32 plane : {chroma, luma}) {
            if (plane != 0) {
                Unload(plane);
            }
        }
    }
    MovieFrame(const MovieFrame&) = delete;
    MovieFrame& operator=(const MovieFrame&) = delete;

    bool Shown() const {
        return Resident(chroma) != 0 && Resident(luma) != 0;
    }

    u32 chroma;
    u32 luma;
    u32 crop;
};
// So many of a movie's frames wait only while nothing is drawn, as in a minimised window. The one
// in the middle goes then: a scene that waits shows one of the first or of the last.
constexpr size_t MostMovieFrames = 16;
// The textures that show a movie, by their serial: the picture of its player's target, whose owner
// is the serial of the player's chroma plane, and the stills taken of it, which have none. Each
// shows its newest resident frame: its frames, oldest first, are that one and the later ones.
struct Picture {
    u32 owner = 0;
    std::vector<std::shared_ptr<MovieFrame>> frames;

    const MovieFrame* Show() {
        for (size_t i = frames.size(); i-- > 0;) {
            if (frames[i]->Shown()) {
                frames.erase(frames.begin(), frames.begin() + i);
                return frames[0].get();
            }
        }
        return nullptr;
    }
};
// Taken before g_mutex.
std::mutex g_picture_mutex;
std::unordered_map<u32, Picture> g_pictures;

// Forgets the still of serial, or the picture of the player whose chroma plane it is.
void DropPictures(u32 serial) {
    if (serial == 0) {
        return;
    }
    std::scoped_lock lock{g_picture_mutex};
    std::erase_if(g_pictures, [serial](const auto& picture) {
        return picture.first == serial || picture.second.owner == serial;
    });
}

void PS4_SYSV_ABI OnStillBuild(u32, const Hooks::Registers* registers, u64) {
    const u32 serial = static_cast<u32>(registers->rdx);
    const u32 source = Read<u32>(registers->rcx + TextureSerial);
    std::scoped_lock lock{g_picture_mutex};
    const auto it = g_pictures.find(source);
    if (it != g_pictures.end()) {
        const Picture still{0, it->second.frames};
        g_pictures.erase(Read<u32>(registers->rdi + TextureSerial));
        g_pictures.insert_or_assign(serial, still);
    }
}

void PS4_SYSV_ABI OnRuntimeBuild(u32, const Hooks::Registers* registers, u64) {
    const u32 serial = static_cast<u32>(registers->rdx);
    if (serial != 0) {
        std::scoped_lock lock{g_mutex};
        g_runtime.try_emplace(serial);
    }
}

void PS4_SYSV_ABI OnBuilt(u32, const Hooks::Arguments* arguments, u64) {
    if (arguments->rsi != 0) {
        Register(arguments->rsi, arguments->rdx, static_cast<u32>(arguments->rcx));
    }
}

void PS4_SYSV_ABI OnFree(u32, const Hooks::Registers* registers, u64) {
    if (registers->rdi != 0) {
        DropPictures(Read<u32>(registers->rdi + TextureSerial));
        Unregister(registers->rdi);
    }
}

void WriteDescriptor(u32 descriptor, vk::ImageView view) {
    const vk::DescriptorImageInfo info{
        .imageView = view,
        .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
    };
    const vk::WriteDescriptorSet write{
        .dstSet = g_set,
        .dstBinding = 2,
        .dstArrayElement = descriptor,
        .descriptorCount = 1,
        .descriptorType = vk::DescriptorType::eSampledImage,
        .pImageInfo = &info,
    };
    g_device->device.updateDescriptorSets(write, {}, g_device->dispatch);
}

// Frees the images of the unloaded textures no frame in flight samples.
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
        Image& image = ImageAt(r.handle);
        if (image.image) {
            WriteDescriptor(r.handle + 1, g_white.view);
            g_image_bytes -= image.size;
            g_memory->Destroy(image);
            g_resident_count--;
        }
        image = {};
        std::scoped_lock lock{g_mutex};
        g_awaited.erase(r.handle + 1);
        g_free.push(r.handle);
        return true;
    });
}

// Drops a job whose texture will not be converted; its handle is retired with the unloaded ones.
void Drop(const Job& job, u64 frame) {
    std::scoped_lock lock{g_mutex};
    if (g_table.Exchange(Entry(job.serial, job.handle), 0)) {
        g_retiring.push_back({job.handle, frame + SceneRing::Slots - 1});
    }
}

// Whether the GPU samples and fills images of format, asked once per format.
bool FormatSupported(vk::Format format) {
    const auto [it, inserted] = g_format_support.try_emplace(static_cast<VkFormat>(format), false);
    if (inserted) {
        const auto features = g_device->gpu.getFormatProperties(format, g_device->dispatch);
        const auto needed =
            vk::FormatFeatureFlagBits::eSampledImage | vk::FormatFeatureFlagBits::eTransferDst;
        it->second = (features.optimalTilingFeatures & needed) == needed;
    }
    return it->second;
}

vk::Pipeline DetilePipeline(const Layout& layout) {
    const auto mode = std::ranges::find(TileModes, layout.tile_mode) - TileModes.begin();
    const auto bits = std::ranges::find(BlockBits, layout.bits) - BlockBits.begin();
    return g_detile[mode][bits];
}

// Records the detile of the staged data of layout at data into slot's scratch at destination.
void RecordDetile(vk::CommandBuffer cmd, Slot& slot, const Layout& layout, u64 params, u64 data,
                  u64 destination) {
    const auto& dl = g_device->dispatch;
    const auto [result, sets] = g_device->device.allocateDescriptorSets(
        {.descriptorPool = slot.pool, .descriptorSetCount = 1, .pSetLayouts = &g_detile_set_layout},
        dl);
    if (result != vk::Result::eSuccess) {
        return;
    }
    const std::array buffers{
        vk::DescriptorBufferInfo{slot.staging.buffer, data, layout.size},
        vk::DescriptorBufferInfo{slot.scratch.buffer, destination, layout.size},
        vk::DescriptorBufferInfo{slot.staging.buffer, params, sizeof(DetileParams)},
    };
    std::array<vk::WriteDescriptorSet, 3> writes{};
    for (u32 i = 0; i < writes.size(); i++) {
        writes[i] = vk::WriteDescriptorSet{
            .dstSet = sets[0],
            .dstBinding = i,
            .descriptorCount = 1,
            .descriptorType = vk::DescriptorType::eStorageBuffer,
            .pBufferInfo = &buffers[i],
        };
    }
    g_device->device.updateDescriptorSets(writes, {}, dl);
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, DetilePipeline(layout), dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, g_detile_layout, 0, sets[0], {}, dl);
    // One invocation per texel or block, 64 a group; tiled sizes are whole 8x8 tiles.
    const u32 groups = layout.size / (layout.bits / 8) / 64;
    for (u32 base = 0; base < groups; base += GroupsPerDispatch) {
        cmd.dispatchBase(base, 0, 0, std::min(GroupsPerDispatch, groups - base), 1, 1, dl);
    }
}

bool CreateDetile(const Device& d) {
    const auto& dl = d.dispatch;
    std::array<vk::DescriptorSetLayoutBinding, 3> bindings{};
    for (u32 i = 0; i < bindings.size(); i++) {
        bindings[i] = vk::DescriptorSetLayoutBinding{
            .binding = i,
            .descriptorType = vk::DescriptorType::eStorageBuffer,
            .descriptorCount = 1,
            .stageFlags = vk::ShaderStageFlagBits::eCompute,
        };
    }
    g_detile_set_layout =
        d.device
            .createDescriptorSetLayout(
                {.bindingCount = static_cast<u32>(bindings.size()), .pBindings = bindings.data()},
                nullptr, dl)
            .value;
    g_detile_layout =
        d.device
            .createPipelineLayout({.setLayoutCount = 1, .pSetLayouts = &g_detile_set_layout},
                                  nullptr, dl)
            .value;
    if (!g_detile_set_layout || !g_detile_layout) {
        return false;
    }
    for (size_t m = 0; m < TileModes.size(); m++) {
        const AmdGpu::TileMode tile_mode = TileModes[m];
        const AmdGpu::ArrayMode array_mode = AmdGpu::GetArrayMode(tile_mode);
        const auto micro_tile_mode = AmdGpu::GetMicroTileMode(tile_mode);
        const bool macro = AmdGpu::IsMacroTiled(array_mode);
        for (size_t b = 0; b < BlockBits.size(); b++) {
            const u32 bits = BlockBits[b];
            // detile.comp's specialisation for one sample, detiling.
            std::array<u32, 12> constants{1, static_cast<u32>(micro_tile_mode),
                                          AmdGpu::GetMicroTileThickness(array_mode), 0};
            if (macro) {
                const auto macro_tile_mode = AmdGpu::CalculateMacrotileMode(tile_mode, bits, 1);
                constants[4] = static_cast<u32>(array_mode);
                constants[5] = static_cast<u32>(AmdGpu::GetPipeConfig(tile_mode));
                constants[6] = AmdGpu::GetBankWidth(macro_tile_mode);
                constants[7] = AmdGpu::GetBankHeight(macro_tile_mode);
                constants[8] = AmdGpu::GetNumBanks(macro_tile_mode);
                constants[9] = std::bit_width(constants[8]) - 1;
                constants[10] =
                    AmdGpu::CalculateTileSplit(tile_mode, array_mode, micro_tile_mode, bits);
                constants[11] = AmdGpu::GetMacrotileAspect(macro_tile_mode);
            }
            std::span<const u32> code;
            switch (bits) {
            case 32:
                code = macro ? std::span<const u32>{GRR_DETILE_MACRO_32_COMP}
                             : std::span<const u32>{GRR_DETILE_MICRO_32_COMP};
                break;
            case 64:
                code = macro ? std::span<const u32>{GRR_DETILE_MACRO_64_COMP}
                             : std::span<const u32>{GRR_DETILE_MICRO_64_COMP};
                break;
            default:
                code = macro ? std::span<const u32>{GRR_DETILE_MACRO_128_COMP}
                             : std::span<const u32>{GRR_DETILE_MICRO_128_COMP};
                break;
            }
            std::array<vk::SpecializationMapEntry, 12> entries{};
            for (u32 i = 0; i < entries.size(); i++) {
                entries[i] =
                    vk::SpecializationMapEntry{i, i * static_cast<u32>(sizeof(u32)), sizeof(u32)};
            }
            const u32 count = macro ? 12 : 4;
            const vk::SpecializationInfo specialization{
                .mapEntryCount = count,
                .pMapEntries = entries.data(),
                .dataSize = count * sizeof(u32),
                .pData = constants.data(),
            };
            const vk::ShaderModule module = CreateModule(d, code);
            const BuildNote note{module};
            const vk::ComputePipelineCreateInfo info{
                .flags = vk::PipelineCreateFlagBits::eDispatchBase,
                .stage = {.stage = vk::ShaderStageFlagBits::eCompute,
                          .module = module,
                          .pName = "main",
                          .pSpecializationInfo = &specialization},
                .layout = g_detile_layout,
            };
            const auto [result, pipeline] = d.device.createComputePipeline({}, info, nullptr, dl);
            d.device.destroyShaderModule(module, nullptr, dl);
            if (result != vk::Result::eSuccess) {
                LOG_ERROR(Render_Vulkan,
                          "GRRport: no detile pipeline for tile mode {}, {} bits; modules {}",
                          static_cast<u32>(tile_mode), bits, BeingBuilt());
                return false;
            }
            g_detile[m][b] = pipeline;
        }
    }
    return true;
}

// A set of count descriptors in the texture array, from a pool of its own.
bool MakeSet(const Device& d, u32 count, vk::DescriptorPool& pool, vk::DescriptorSet& set) {
    const auto& dl = d.dispatch;
    const std::array sizes{
        vk::DescriptorPoolSize{vk::DescriptorType::eSampledImage, count},
        vk::DescriptorPoolSize{vk::DescriptorType::eSampler, static_cast<u32>(g_samplers.size())},
    };
    pool = d.device
               .createDescriptorPool(
                   {
                       .flags = vk::DescriptorPoolCreateFlagBits::eUpdateAfterBind,
                       .maxSets = 1,
                       .poolSizeCount = static_cast<u32>(sizes.size()),
                       .pPoolSizes = sizes.data(),
                   },
                   nullptr, dl)
               .value;
    if (!pool) {
        return false;
    }
    const vk::DescriptorSetVariableDescriptorCountAllocateInfo variable{
        .descriptorSetCount = 1,
        .pDescriptorCounts = &count,
    };
    const auto [result, sets] = d.device.allocateDescriptorSets({.pNext = &variable,
                                                                 .descriptorPool = pool,
                                                                 .descriptorSetCount = 1,
                                                                 .pSetLayouts = &g_set_layout},
                                                                dl);
    if (result != vk::Result::eSuccess) {
        d.device.destroyDescriptorPool(pool, nullptr, dl);
        pool = nullptr;
        return false;
    }
    set = sets[0];
    return true;
}

// Writes the white texture into descriptors first to end.
void FillWhite(u32 first, u32 end) {
    const std::vector<vk::DescriptorImageInfo> whites(
        end - first,
        {.imageView = g_white.view, .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal});
    const vk::WriteDescriptorSet fill{
        .dstSet = g_set,
        .dstBinding = 2,
        .dstArrayElement = first,
        .descriptorCount = end - first,
        .descriptorType = vk::DescriptorType::eSampledImage,
        .pImageInfo = whites.data(),
    };
    g_device->device.updateDescriptorSets(fill, {}, g_device->dispatch);
}

// Makes the scene's samplers, with at most anisotropy samples of anisotropic filtering, and points
// the set at them in place of the ones before, with the GPU idle.
bool MakeSamplers(const Device& d, u32 anisotropy) {
    const auto& dl = d.dispatch;
    const auto limits = d.gpu.getProperties(dl).limits;
    std::array<vk::Sampler, 4> made{};
    std::array<vk::DescriptorImageInfo, 4> samplers;
    for (u32 i = 0; i < samplers.size(); i++) {
        const auto mode = [i](u32 bit) {
            return (i & bit) != 0 ? vk::SamplerAddressMode::eClampToEdge
                                  : vk::SamplerAddressMode::eRepeat;
        };
        made[i] = d.device
                      .createSampler(
                          {
                              .magFilter = vk::Filter::eLinear,
                              .minFilter = vk::Filter::eLinear,
                              .mipmapMode = vk::SamplerMipmapMode::eLinear,
                              .addressModeU = mode(1),
                              .addressModeV = mode(2),
                              .addressModeW = vk::SamplerAddressMode::eRepeat,
                              .anisotropyEnable = anisotropy != 0,
                              .maxAnisotropy = std::clamp(static_cast<float>(anisotropy), 1.0f,
                                                          limits.maxSamplerAnisotropy),
                              .maxLod = VK_LOD_CLAMP_NONE,
                          },
                          nullptr, dl)
                      .value;
        if (!made[i]) {
            for (const vk::Sampler sampler : made) {
                d.device.destroySampler(sampler, nullptr, dl);
            }
            return false;
        }
        samplers[i] = {.sampler = made[i]};
    }
    for (const vk::Sampler sampler : std::exchange(g_samplers, made)) {
        d.device.destroySampler(sampler, nullptr, dl);
    }
    const vk::WriteDescriptorSet write{
        .dstSet = g_set,
        .dstBinding = 1,
        .descriptorCount = static_cast<u32>(samplers.size()),
        .descriptorType = vk::DescriptorType::eSampler,
        .pImageInfo = samplers.data(),
    };
    d.device.updateDescriptorSets(write, {}, dl);
    return true;
}

bool CreateSet(const Device& d) {
    const auto& dl = d.dispatch;
    const auto properties =
        d.gpu.getProperties2<vk::PhysicalDeviceProperties2, vk::PhysicalDeviceVulkan12Properties>(
            dl);
    const auto& limits12 = properties.get<vk::PhysicalDeviceVulkan12Properties>();
    const u32 most =
        std::min({limits12.maxPerStageDescriptorUpdateAfterBindSampledImages,
                  limits12.maxDescriptorSetUpdateAfterBindSampledImages, LargestArray}) -
        ReservedImages;
    {
        std::scoped_lock lock{g_mutex};
        g_max_descriptors = most;
    }
    const std::array bindings{
        // The enemies' vertex program samples their displacement map.
        vk::DescriptorSetLayoutBinding{
            .binding = 1,
            .descriptorType = vk::DescriptorType::eSampler,
            .descriptorCount = static_cast<u32>(g_samplers.size()),
            .stageFlags = vk::ShaderStageFlagBits::eFragment | vk::ShaderStageFlagBits::eVertex,
        },
        vk::DescriptorSetLayoutBinding{
            .binding = 2,
            .descriptorType = vk::DescriptorType::eSampledImage,
            .descriptorCount = most,
            .stageFlags = vk::ShaderStageFlagBits::eFragment | vk::ShaderStageFlagBits::eVertex,
        },
    };
    const std::array<vk::DescriptorBindingFlags, 2> binding_flags{
        vk::DescriptorBindingFlags{},
        vk::DescriptorBindingFlagBits::ePartiallyBound |
            vk::DescriptorBindingFlagBits::eUpdateAfterBind |
            vk::DescriptorBindingFlagBits::eUpdateUnusedWhilePending |
            vk::DescriptorBindingFlagBits::eVariableDescriptorCount,
    };
    const vk::DescriptorSetLayoutBindingFlagsCreateInfo flags_info{
        .bindingCount = static_cast<u32>(binding_flags.size()),
        .pBindingFlags = binding_flags.data(),
    };
    g_set_layout = d.device
                       .createDescriptorSetLayout(
                           {
                               .pNext = &flags_info,
                               .flags = vk::DescriptorSetLayoutCreateFlagBits::eUpdateAfterBindPool,
                               .bindingCount = static_cast<u32>(bindings.size()),
                               .pBindings = bindings.data(),
                           },
                           nullptr, dl)
                       .value;
    if (!g_set_layout || !MakeSet(d, FirstDescriptors, g_set_pool, g_set)) {
        return false;
    }
    g_descriptors = FirstDescriptors;
    return MakeSamplers(d, Settings::LiveGraphics().anisotropic_filtering);
}

// Records the clear of the white texture, which every descriptor without a texture shows.
void ClearWhite(vk::CommandBuffer cmd) {
    const auto& dl = g_device->dispatch;
    const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
    vk::ImageMemoryBarrier barrier{
        .dstAccessMask = vk::AccessFlagBits::eTransferWrite,
        .oldLayout = vk::ImageLayout::eUndefined,
        .newLayout = vk::ImageLayout::eTransferDstOptimal,
        .image = g_white.image,
        .subresourceRange = range,
    };
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTopOfPipe, vk::PipelineStageFlagBits::eTransfer,
                        {}, {}, {}, barrier, dl);
    const vk::ClearColorValue white{std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f}};
    cmd.clearColorImage(g_white.image, vk::ImageLayout::eTransferDstOptimal, white, range, dl);
    barrier.srcAccessMask = vk::AccessFlagBits::eTransferWrite;
    barrier.dstAccessMask = vk::AccessFlagBits::eShaderRead;
    barrier.oldLayout = vk::ImageLayout::eTransferDstOptimal;
    barrier.newLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer,
                        vk::PipelineStageFlagBits::eVertexShader |
                            vk::PipelineStageFlagBits::eFragmentShader,
                        {}, {}, {}, barrier, dl);
}

// An upload recorded this frame: its job, its image, and where its linear data lies.
struct Pending {
    const Job* job;
    Image image;
    vk::Buffer source;
    u64 offset;
};

} // namespace

bool Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    const auto ok = [](Hooks::Result r) {
        return r == Hooks::Result::Hooked || r == Hooks::Result::Chained;
    };
    u8* const copy = reinterpret_cast<u8*>(module_base + CopyPixels.address - Hooks::CodeBase);
    if (!std::equal(copy, copy + CopyPixels.size, CopyPixels.bytes.begin()) ||
        !ok(Hooks::ObserveReturn(module_base, Build, c, capacity, &OnBuilt, 0)) ||
        !ok(Hooks::ObserveEntry(module_base, Free, c, capacity, &OnFree, 0)) ||
        !ok(Hooks::ObserveEntry(module_base, RuntimeBuild, c, capacity, &OnRuntimeBuild, 0)) ||
        !ok(Hooks::ObserveEntry(module_base, HeaderBuild, c, capacity, &OnRuntimeBuild, 1)) ||
        !ok(Hooks::ObserveEntry(module_base, StillBuild, c, capacity, &OnStillBuild, 0))) {
        LOG_ERROR(Render_Vulkan, "GRRport: the texture build or free is not the expected code");
        return false;
    }
    constexpr std::array<u8, 5> Nop{0x0f, 0x1f, 0x44, 0x00, 0x00};
    std::ranges::copy(Nop, copy);
    return true;
}

u32 Find(u64 texture) {
    return Resident(Read<u32>(texture + TextureSerial));
}

bool IsOpaque(u32 descriptor) {
    return g_opaque[descriptor - 1].load(std::memory_order_relaxed);
}

u32 FindMap(u64 texture, u64 frame) {
    u32 descriptor = Find(texture);
    if (descriptor == 0) {
        descriptor = FindRuntime(texture, frame);
    }
    if (descriptor == 0) {
        // shortcut: a queued one past the smallest descriptor set stays white until its upload, as
        // the set may not hold it yet; worth more once a scene holds that many textures.
        const u32 queued = FindQueued(texture);
        descriptor = queued < FirstDescriptors ? queued : 0;
    }
    // The S#'s clamp_x and clamp_y, 0 to repeat.
    const u32 modes = Read<u32>(texture + TextureSampler) & 0x3f;
    return descriptor == 0 ? 0
                           : descriptor | ((modes & 7) != 0 ? 1u << 30 : 0u) |
                                 ((modes >> 3) != 0 ? 1u << 31 : 0u);
}

u32 FindQueued(u64 texture) {
    const u32 serial = Read<u32>(texture + TextureSerial);
    std::scoped_lock lock{g_mutex};
    const auto it = g_runtime.find(serial);
    const u32 descriptor = Queued(it != g_runtime.end() ? it->second.copy : serial);
    g_awaited.insert(descriptor);
    return descriptor;
}

u32 FindRuntime(u64 texture, u64 frame) {
    const u32 serial = Read<u32>(texture + TextureSerial);
    Runtime runtime;
    {
        std::scoped_lock lock{g_mutex};
        const auto it = g_runtime.find(serial);
        if (serial == 0 || it == g_runtime.end()) {
            return 0;
        }
        runtime = it->second;
    }
    const Runtime before = runtime;
    const auto sharp = Read<AmdGpu::Image>(texture + TextureSharp);
    const auto words = Read<std::array<u32, 8>>(texture + TextureSharp);
    Layout layout{};
    const u64 record = Read<u64>(texture + TextureMemory);
    if (runtime.checked != frame && record != 0 && Describe(sharp, layout) == Kind::Converted) {
        const u64 data = sharp.Address();
        // Large textures are checked in turn, a few each frame.
        const bool moved = words != runtime.sharp;
        const bool due = runtime.copy == 0 || moved || layout.size <= RecheckBytes ||
                         (frame + serial) % RecheckFrames == 0;
        if (due) {
            const u64 hash = XXH3_64bits(reinterpret_cast<const void*>(data), layout.size);
            runtime.checked = frame;
            {
                std::scoped_lock lock{g_mutex};
                g_counts.runtime_checks++;
            }
            if (runtime.copy == 0 || moved || hash != runtime.hash) {
                const u32 copy = Copy(layout, data);
                if (copy != 0) {
                    // The last copy drawn stays until the new one is resident; one never drawn is
                    // no longer needed.
                    if (runtime.copy != 0 && Resident(runtime.copy) != 0) {
                        if (runtime.previous != 0) {
                            Unload(runtime.previous);
                        }
                        runtime.previous = runtime.copy;
                    } else if (runtime.copy != 0) {
                        Unload(runtime.copy);
                    }
                    runtime.copy = copy;
                    runtime.hash = hash;
                    runtime.sharp = words;
                }
            }
        }
    }
    u32 descriptor = Resident(runtime.copy);
    if (descriptor != 0 && runtime.previous != 0) {
        Unload(runtime.previous);
        runtime.previous = 0;
    } else if (descriptor == 0 && runtime.previous != 0) {
        descriptor = Resident(runtime.previous);
    }
    if (runtime.copy != before.copy || runtime.previous != before.previous ||
        runtime.checked != before.checked) {
        std::scoped_lock lock{g_mutex};
        const auto it = g_runtime.find(serial);
        if (it != g_runtime.end()) {
            it->second = runtime;
        }
    }
    return descriptor;
}

void TakeMovieFrame(u64 chroma, u64 luma, u64 picture, u32 crop) {
    const auto copy = [](u64 plane) {
        const auto sharp = Read<AmdGpu::Image>(plane + TextureSharp);
        Layout layout{};
        return Describe(sharp, layout) == Kind::Converted ? Copy(layout, sharp.Address(), true)
                                                          : 0u;
    };
    const u32 owner = Read<u32>(chroma + TextureSerial);
    const u32 serial = Read<u32>(picture + TextureSerial);
    std::scoped_lock lock{g_picture_mutex};
    // The player gives its picture a new serial when the frames' size changes.
    std::erase_if(g_pictures, [owner, serial](const auto& other) {
        return other.second.owner == owner && other.first != serial;
    });
    Picture& shown = g_pictures[serial];
    shown.owner = owner;
    shown.Show();
    if (shown.frames.size() >= MostMovieFrames) {
        shown.frames.erase(shown.frames.begin() + MostMovieFrames / 2);
    }
    // The last queued uploads first (Copy): chroma's before luma's.
    const u32 luma_copy = copy(luma);
    auto frame = std::make_shared<MovieFrame>(copy(chroma), luma_copy, crop);
    if (frame->chroma != 0 && frame->luma != 0) {
        shown.frames.push_back(std::move(frame));
    }
}

MoviePlanes FindMovie(u64 texture) {
    std::scoped_lock lock{g_picture_mutex};
    const auto it = g_pictures.find(Read<u32>(texture + TextureSerial));
    if (it == g_pictures.end() || it->second.frames.empty()) {
        return {};
    }
    it->second.Show();
    const auto& frames = it->second.frames;
    for (size_t i = frames.size(); i-- > 0;) {
        const u32 chroma = Queued(frames[i]->chroma);
        const u32 luma = Queued(frames[i]->luma);
        if (chroma != 0 && luma != 0) {
            return {chroma, luma, frames[i]->crop, !frames[i]->Shown()};
        }
    }
    return {};
}

void SetAnisotropy(u32 samples) {
    if (!MakeSamplers(*g_device, samples)) {
        LOG_WARNING(Render_Vulkan, "GRRport: no samplers of {} anisotropic samples", samples);
    }
}

bool Create(const Device& device, Memory& memory, u32 slots) {
    g_device = &device;
    g_memory = &memory;
    const auto& dl = device.dispatch;
    if (!CreateSet(device) || !CreateDetile(device)) {
        LOG_ERROR(Render_Vulkan, "GRRport: no texture array or detile pipelines");
        return false;
    }
    g_white = memory.CreateTexture(vk::Format::eR8G8B8A8Unorm, {1, 1}, 1, {});
    if (!g_white.image) {
        return false;
    }
    FillWhite(0, g_descriptors);
    const vk::DescriptorPoolSize size{vk::DescriptorType::eStorageBuffer, 3 * DetilesPerFrame};
    for (u32 i = 0; i < slots; i++) {
        Slot slot{
            .staging = memory.CreateBuffer(StagingBytes,
                                           vk::BufferUsageFlagBits::eStorageBuffer |
                                               vk::BufferUsageFlagBits::eTransferSrc,
                                           Placement::Staging),
            .scratch = memory.CreateBuffer(StagingBytes,
                                           vk::BufferUsageFlagBits::eStorageBuffer |
                                               vk::BufferUsageFlagBits::eTransferSrc,
                                           Placement::Device),
            .pool = device.device
                        .createDescriptorPool(
                            {.maxSets = DetilesPerFrame, .poolSizeCount = 1, .pPoolSizes = &size},
                            nullptr, dl)
                        .value,
        };
        if (slot.staging.mapped == nullptr || !slot.scratch.buffer || !slot.pool) {
            LOG_ERROR(Render_Vulkan, "GRRport: no texture staging");
            return false;
        }
        g_slots.push_back(slot);
    }
    LOG_INFO(Render_Vulkan,
             "GRRport: textures: {} descriptors (up to {}), {} MB of staging and detile memory "
             "per frame",
             g_descriptors, g_max_descriptors, StagingBytes >> 20);
    return true;
}

// Makes the texture array hold descriptor: a set twice the size (or more) takes the old one's
// descriptors, the rest white, and the old one's pool is freed once no frame in flight binds it.
// False past the device's limit.
bool GrowSet(u32 descriptor, u64 frame) {
    if (descriptor < g_descriptors) {
        return true;
    }
    u32 count = g_descriptors;
    while (count <= descriptor && count < g_max_descriptors) {
        count = std::min(count * 2, g_max_descriptors);
    }
    vk::DescriptorPool pool;
    vk::DescriptorSet set;
    if (count <= descriptor || !MakeSet(*g_device, count, pool, set)) {
        LOG_WARNING(Render_Vulkan, "GRRport: the texture array cannot grow past {} descriptors",
                    g_descriptors);
        return false;
    }
    const std::array copies{
        vk::CopyDescriptorSet{.srcSet = g_set,
                              .srcBinding = 1,
                              .dstSet = set,
                              .dstBinding = 1,
                              .descriptorCount = static_cast<u32>(g_samplers.size())},
        vk::CopyDescriptorSet{.srcSet = g_set,
                              .srcBinding = 2,
                              .dstSet = set,
                              .dstBinding = 2,
                              .descriptorCount = g_descriptors},
    };
    g_device->device.updateDescriptorSets({}, copies, g_device->dispatch);
    g_old_sets.push_back({g_set_pool, frame});
    g_set_pool = pool;
    g_set = set;
    FillWhite(g_descriptors, count);
    LOG_INFO(Render_Vulkan, "GRRport: the texture array grew to {} descriptors", count);
    g_descriptors = count;
    return true;
}

void Upload(vk::CommandBuffer cmd, u32 slot_index, u64 frame, u64 completed,
            std::span<const u32> needed) {
    Retire(frame, completed);
    if (!g_white_cleared) {
        g_white_cleared = true;
        ClearWhite(cmd);
    }

    // The frames in flight may sample a texture left behind, still white, by the descriptor its
    // upload writes.
    if (std::exchange(g_left_behind, false)) {
        (void)g_device->queue.waitIdle(g_device->dispatch);
    }

    std::erase_if(g_old_sets, [completed](const OldSet& old) {
        if (completed < old.frame) {
            return false;
        }
        g_device->device.destroyDescriptorPool(old.pool, nullptr, g_device->dispatch);
        return true;
    });

    // The frame's jobs within the staging buffer's size, or one larger job alone, for which the
    // slot's staging and scratch buffers grow (no frame in flight uses them).
    Slot& slot = g_slots[slot_index];
    std::vector<Job> jobs;
    u64 staged = 0;
    {
        std::scoped_lock lock{g_mutex};
        g_awaited.insert(needed.begin(), needed.end());
        const auto awaited = [](const Job& job) { return g_awaited.contains(job.handle + 1); };
        std::ranges::stable_partition(g_jobs, awaited);
        // After a stall the frame's movie picture waits behind those of newer frames.
        if (!needed.empty()) {
            std::ranges::stable_partition(g_jobs, [needed](const Job& job) {
                return std::ranges::find(needed, job.handle + 1) != needed.end();
            });
        }
        while (!g_jobs.empty() && jobs.size() < DetilesPerFrame) {
            const u64 bytes = ParamsBytes + AlignUp(g_jobs.front().data.size(), Alignment);
            if (staged != 0 && staged + bytes > slot.staging.size) {
                break;
            }
            staged += bytes;
            g_job_bytes -= g_jobs.front().data.size();
            jobs.push_back(std::move(g_jobs.front()));
            g_jobs.pop_front();
            if (staged > slot.staging.size) {
                break;
            }
        }
        g_left_behind = std::ranges::any_of(g_jobs, awaited);
    }
    if (jobs.empty()) {
        return;
    }
    if (staged > slot.staging.size) {
        const vk::BufferUsageFlags usage =
            vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eTransferSrc;
        Buffer staging = g_memory->CreateBuffer(staged, usage, Placement::Staging);
        Buffer scratch = g_memory->CreateBuffer(staged, usage, Placement::Device);
        if (staging.mapped == nullptr || !scratch.buffer) {
            LOG_WARNING(Render_Vulkan, "GRRport: no staging memory for a texture of {} MB",
                        staged >> 20);
            for (Buffer* b : {&staging, &scratch}) {
                if (b->buffer) {
                    g_memory->Destroy(*b);
                }
            }
            std::scoped_lock lock{g_mutex};
            for (auto job = jobs.rbegin(); job != jobs.rend(); ++job) {
                g_job_bytes += job->data.size();
                g_jobs.push_front(std::move(*job));
            }
            g_left_behind = true;
            return;
        }
        g_memory->Destroy(slot.staging);
        g_memory->Destroy(slot.scratch);
        slot.staging = staging;
        slot.scratch = scratch;
    }

    const auto& dl = g_device->dispatch;
    (void)g_device->device.resetDescriptorPool(slot.pool, {}, dl);
    std::vector<Pending> pending;
    u64 offset = 0;
    u64 scratch = 0;
    for (const Job& job : jobs) {
        const Layout& layout = job.layout;
        // A texture freed since its build is retired with the unloaded ones.
        if (g_table.Load(job.serial) != Entry(job.serial, job.handle)) {
            continue;
        }
        if (!FormatSupported(layout.format)) {
            {
                std::scoped_lock lock{g_mutex};
                g_counts.unsupported++;
            }
            Drop(job, frame);
            continue;
        }
        Image image = GrowSet(job.handle + 1, frame)
                          ? g_memory->CreateTexture(layout.format, layout.extent, layout.levels,
                                                    layout.mapping)
                          : Image{};
        if (!image.image) {
            {
                std::scoped_lock lock{g_mutex};
                g_counts.no_room++;
            }
            Drop(job, frame);
            continue;
        }
        const u64 params = offset;
        const u64 data = offset + ParamsBytes;
        const bool bytes = layout.bits == ByteBits && Tiled(layout.tile_mode);
        if (bytes) {
            UntileBytes(layout, job.data, slot.staging.mapped + data);
        } else {
            std::memcpy(slot.staging.mapped + data, job.data.data(), job.data.size());
        }
        offset = AlignUp(data + job.data.size(), Alignment);
        Pending upload{.job = &job, .image = image, .source = slot.staging.buffer, .offset = data};
        if (Tiled(layout.tile_mode) && !bytes) {
            DetileParams detile{
                .micro_tiled_mips = layout.micro_tiled_mips,
                .num_mips = layout.data_levels,
                .mips = layout.mips,
            };
            if (layout.block) {
                for (VideoCore::MipInfo& mip : detile.mips) {
                    mip.pitch = std::max<u16>((mip.pitch + 3) / 4, 1);
                    mip.height = std::max<u16>((mip.height + 3) / 4, 1);
                }
            }
            std::memcpy(slot.staging.mapped + params, &detile, sizeof(detile));
            RecordDetile(cmd, slot, layout, params, data, scratch);
            upload.source = slot.scratch.buffer;
            upload.offset = scratch;
            scratch = AlignUp(scratch + job.data.size(), Alignment);
        }
        pending.push_back(upload);
    }
    if (pending.empty()) {
        return;
    }

    std::vector<vk::ImageMemoryBarrier> barriers;
    for (const Pending& upload : pending) {
        barriers.push_back({
            .dstAccessMask = vk::AccessFlagBits::eTransferWrite,
            .oldLayout = vk::ImageLayout::eUndefined,
            .newLayout = vk::ImageLayout::eTransferDstOptimal,
            .image = upload.image.image,
            .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, upload.job->layout.levels, 0,
                                 1},
        });
    }
    const vk::MemoryBarrier detiled{
        .srcAccessMask = vk::AccessFlagBits::eShaderWrite,
        .dstAccessMask = vk::AccessFlagBits::eTransferRead,
    };
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eComputeShader,
                        vk::PipelineStageFlagBits::eTransfer, {}, detiled, {}, barriers, dl);
    std::vector<vk::BufferImageCopy> copies;
    for (const Pending& upload : pending) {
        const Layout& layout = upload.job->layout;
        copies.clear();
        for (u32 level = 0; level < layout.levels; level++) {
            const VideoCore::MipInfo& mip = layout.mips[level];
            const u32 width = std::max(layout.extent.width >> level, 1u);
            const u32 height = std::max(layout.extent.height >> level, 1u);
            copies.push_back({
                .bufferOffset = upload.offset + mip.offset,
                .bufferRowLength = mip.pitch,
                .bufferImageHeight = mip.height,
                .imageSubresource = {vk::ImageAspectFlagBits::eColor, level, 0, 1},
                .imageExtent = {std::min<u32>(mip.pitch, width), std::min<u32>(mip.height, height),
                                1},
            });
        }
        cmd.copyBufferToImage(upload.source, upload.image.image,
                              vk::ImageLayout::eTransferDstOptimal, copies, dl);
    }
    for (vk::ImageMemoryBarrier& barrier : barriers) {
        barrier.srcAccessMask = vk::AccessFlagBits::eTransferWrite;
        barrier.dstAccessMask = vk::AccessFlagBits::eShaderRead;
        barrier.oldLayout = vk::ImageLayout::eTransferDstOptimal;
        barrier.newLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
    }
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer,
                        vk::PipelineStageFlagBits::eVertexShader |
                            vk::PipelineStageFlagBits::eFragmentShader,
                        {}, {}, {}, barriers, dl);

    // A texture freed during the upload keeps its image until it is retired.
    u64 bytes = 0;
    for (const Pending& upload : pending) {
        const Job& job = *upload.job;
        ImageAt(job.handle) = upload.image;
        WriteDescriptor(job.handle + 1, upload.image.view);
        g_resident_count++;
        g_image_bytes += upload.image.size;
        bytes += job.data.size();
    }
    std::scoped_lock lock{g_mutex};
    for (const Pending& upload : pending) {
        const u64 value = Entry(upload.job->serial, upload.job->handle);
        g_table.Exchange(value, value | ReadyBit);
    }
    g_counts.uploaded += static_cast<u32>(pending.size());
    g_counts.uploaded_bytes += bytes;
}

bool Uploaded(u32 descriptor) {
    return static_cast<bool>(ImageAt(descriptor - 1).image);
}

vk::DescriptorSetLayout SetLayout() {
    return g_set_layout;
}

vk::DescriptorSet Set() {
    return g_set;
}

Stats TakeStats() {
    std::scoped_lock lock{g_mutex};
    Stats stats = g_counts;
    stats.resident = g_resident_count;
    stats.waiting = static_cast<u32>(g_jobs.size());
    stats.waiting_bytes = g_job_bytes;
    stats.image_bytes = g_image_bytes;
    stats.descriptors = g_descriptors;
    g_counts.uploaded = 0;
    g_counts.uploaded_bytes = 0;
    g_counts.runtime_copies = 0;
    g_counts.runtime_checks = 0;
    return stats;
}

} // namespace GrrPort::Grr::Textures
