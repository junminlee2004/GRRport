// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>
#include <span>
#include "common/types.h"
#include "graphics/grrport/memory.h"

namespace PromptPacks {
struct Prompts;
}

namespace Xbyak {
class CodeGenerator;
}

// The textures Gravity Rush Remastered builds from GNF data, in the renderer's images. When the
// game builds a texture, its data is copied out; the render thread detiles it on the GPU into an
// image of the same format, block-compressed formats kept, and puts the image in one array of
// sampled images. When the game frees a texture, it stops being drawn at once, and its image is
// freed once no frame in flight samples it. A texture is found by the serial the game gave it,
// through a table of those serials: no game memory is written. The textures the game builds
// at run time and fills afterwards (the fonts' glyphs, solid colours, images it decodes itself)
// are copied when a draw first needs them, and again when their data changes.
namespace GrrPort::Grr::Textures {

/// The texture array's first size, which doubles as textures come, up to the device's limit;
/// descriptor 0 is a white texture.
inline constexpr u32 FirstDescriptors = 1u << 14;

/// Where a texture object of the game holds its serial, by which Find finds it.
inline constexpr u64 SerialOffset = 0x20;

/// When the executable loads: observes the GNF and run-time texture builds and the texture frees.
bool Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

/// What a lookup is for: to ask about the texture, to sample it at the levels its size on screen
/// takes, or to read its first level, which streaming then keeps.
enum class Use {
    Ask,
    Sample,
    Whole,
};

/// Threads that capture a frame: the descriptor of the texture object at texture, or 0 while it is
/// not resident. One whose first levels streaming took is not resident for Use::Whole: its upload
/// is queued (FindQueued).
u32 Find(u64 texture, Use use = Use::Ask);

/// Any thread: asks the memory for what Find reads first, the texture's serial being there.
void FetchEntry(u64 texture);

/// Draw thread: the same for a texture an item draws with, which the game samples as the texture's
/// own S# says; its top two bits are set where that clamps the coordinates, u then v
/// (shaders/textures.glsl), and clear where it repeats them. A run-time texture's (the materials'
/// default maps are solid colours) is FindRuntime's; one still queued is FindQueued's, white if the
/// frame's Upload has no room for it. frame counts the scene's frames.
u32 FindMap(u64 texture, u64 frame, Use use = Use::Sample);

/// Threads that capture a frame: whether every texel of the texture of descriptor has more than
/// half its alpha, so that a shadow caster is cut nowhere by it.
bool IsOpaque(u32 descriptor);

/// Draw thread, for the 2D pass's draws: the descriptor of a texture the game built at run time,
/// whose data is copied at the first call and again when it has changed, checked at each frame's
/// first call for textures of at most RecheckBytes and whenever the T# changes, and every
/// RecheckFrames frames for larger ones; frame counts the 2D passes. The last copy drawn is drawn
/// until the new one is resident. 0 for other textures, and while the first copy is not resident.
u32 FindRuntime(u64 texture, u64 frame);
inline constexpr u64 RecheckBytes = 1_MB;
inline constexpr u64 RecheckFrames = 30;

/// Draw thread, for the 2D pass's draws, when neither finds one: the descriptor of the texture, or
/// of its copy, whose upload is queued, which the frame's Upload makes if it has room. 0 for
/// others.
u32 FindQueued(u64 texture, Use use = Use::Whole);

/// Render thread, after the frame's Upload: whether the texture of descriptor is uploaded.
bool Uploaded(u32 descriptor);

/// The same: the size of the first level its image holds.
vk::Extent2D Extent(u32 descriptor);

/// Draw thread: copies the frame the game's movie player draws into its target from the planes
/// chroma and luma. The target's texture picture, and the stills the game takes of it, show the
/// copy; crop is the part of the planes' width the frame fills, as two 16-bit fractions.
void TakeMovieFrame(u64 chroma, u64 luma, u64 picture, u32 crop);

/// Draw thread, for the 2D pass's draws: the descriptors of the planes of the movie's frame the
/// texture object at texture shows, the last one taken, and its crop; zeros for others. Luma's
/// upload follows chroma's, before the frame's draws when it is queued.
struct MoviePlanes {
    u32 chroma = 0;
    u32 luma = 0;
    u32 crop = 0;
    bool queued = false;
};
MoviePlanes FindMovie(u64 texture);

/// Any thread: the pictures of button prompts, those the game has built and those it builds from
/// now on, become next's. started are those in the files the game reads.
void ShowPrompts(const PromptPacks::Prompts& started, const PromptPacks::Prompts& next);

/// Any thread: the hash of the pixels of the GNF data at that place in a file of the game, by which
/// a picture with buttons is known; 0 without such data there.
u64 HashPixels(std::span<const u8> file, u64 at);

/// Any thread: queues a picture of the port's own, sRGB R8G8B8A8 texels in rows, whose image is
/// never freed. Its serial, 0 without room; FindPicture finds its descriptor, 0 until its upload.
u32 AddPicture(u32 width, u32 height, std::span<const u8> texels);
u32 FindPicture(u32 serial);

/// Render thread: creates the texture array, its sampler, the detile pipelines, and the staging
/// and detile buffers for each of slots frame slots.
bool Create(const Device& device, Memory& memory, u32 slots);

/// Render thread, with the GPU idle: gives the scene's samplers at most samples samples of
/// anisotropic filtering, none for 0, and adds lod_bias to the mip level.
void SetFiltering(u32 samples, float lod_bias);

/// Render thread, before the frame's draws, outside a render pass: frees the images of the
/// textures the game freed once frames up to completed no longer sample them, and records into
/// cmd the conversions of the textures built since, staged in slot's buffers: first the descriptors
/// the frame needs. frame counts the render thread's frames; each frame draws the scene it took
/// before this call. Then keeps the textures within the device memory's budget: the largest levels
/// of those not drawn for longest move to system memory, then those of the others, and come back
/// once there is room and a scene draws them.
void Upload(vk::CommandBuffer cmd, u32 slot, u64 frame, u64 completed, std::span<const u32> needed);

/// Render thread: an allocation in device memory failed; the textures make room.
void MakeRoom();

/// The set with the samplers of shaders/textures.glsl at binding 1 and the texture array at binding
/// 2 (the last, as its count varies), for fragment shaders. A frame binds the set Set returns after
/// Upload.
vk::DescriptorSetLayout SetLayout();
vk::DescriptorSet Set();

struct Stats {
    u32 resident;
    u32 waiting;
    u64 waiting_bytes;
    u64 image_bytes;
    /// Since the last call.
    u32 uploaded;
    u64 uploaded_bytes;
    /// The texture array's size now.
    u32 descriptors;
    /// Since the start: textures without memory, not a single 2D image, with a tiling, texel size
    /// or format not converted, with a layout past their memory, without an image or past the
    /// device's descriptors, and with the serial of a resident texture.
    u32 no_data;
    u32 not_2d;
    u32 unsupported;
    u32 past_memory;
    u32 no_room;
    u32 collisions;
    /// Since the last call: copies of run-time textures, and their checks.
    u32 runtime_copies;
    u32 runtime_checks;
    /// The same: the movies' frames, the time their copies took and the longest of them.
    u32 movie_frames;
    float movie_ms;
    float longest_movie_ms;
    /// Streaming's quality, 0 the best; the textures without their largest levels, those levels'
    /// bytes in system memory, and the bytes the textures may take.
    u32 quality;
    u32 reduced;
    u64 saved_bytes;
    u64 limit_bytes;
};
Stats TakeStats();

} // namespace GrrPort::Grr::Textures
