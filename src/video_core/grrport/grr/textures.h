// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>
#include "common/types.h"
#include "video_core/grrport/memory.h"

namespace Xbyak {
class CodeGenerator;
}

// The textures Gravity Rush Remastered builds from GNF data, in the renderer's images. When the
// game builds a texture, its data is copied out; the render thread detiles it on the GPU into an
// image of the same format, block-compressed formats kept, and puts the image in one array of
// sampled images. When the game frees a texture, it stops being drawn at once, and its image is
// freed once no frame in flight samples it. A texture is found by the serial the game gave it,
// through a table indexed by that serial: no game memory is written.
namespace GrrPort::Grr::Textures {

/// The descriptors of the texture array; descriptor 0 is a white texture.
inline constexpr u32 Descriptors = 1u << 14;

/// When the executable loads: observes the GNF texture builds and the texture frees.
bool Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

/// Draw thread: the descriptor of the texture object at texture, or 0 while it is not resident.
u32 Find(u64 texture);

/// Render thread: creates the texture array, its sampler, the detile pipelines, and the staging
/// and detile buffers for each of slots frame slots.
bool Create(const Device& device, Memory& memory, u32 slots);

/// Render thread, before the frame's draws, outside a render pass: frees the images of the
/// textures the game freed once frames up to completed no longer sample them, and records into
/// cmd the conversions of the textures built since, staged in slot's buffers. frame counts the
/// render thread's frames; each frame draws the scene it took before this call.
void Upload(vk::CommandBuffer cmd, u32 slot, u64 frame, u64 completed);

/// The set with the texture array at binding 0 and a repeating sampler at binding 1, for
/// fragment shaders.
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
    /// Since the start: textures without memory, not a single 2D image, with a tiling, texel size
    /// or format not converted, with a layout past their memory, too large for a frame's staging,
    /// without an image or a handle, and with the table entry of a resident texture.
    u32 no_data;
    u32 not_2d;
    u32 unsupported;
    u32 past_memory;
    u32 too_large;
    u32 no_room;
    u32 collisions;
};
Stats TakeStats();

} // namespace GrrPort::Grr::Textures
