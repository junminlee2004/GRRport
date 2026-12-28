// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <cstddef>
#include "common/types.h"
#include "graphics/grrport/memory.h"

namespace Xbyak {
class CodeGenerator;
}

// The meshes of Gravity Rush Remastered's .gfx files in the renderer's memory. When the game builds
// a mesh, its positions and indices are copied out; the render thread uploads them once into one
// vertex buffer and one index buffer, which grow by a quarter when full. When the game frees a
// mesh, it stops being drawn at once, and its memory is freed once no frame in flight draws it. A
// mesh is found by the serial the game gave its index buffer, through a table of those serials: no
// game memory is written.
namespace GrrPort::Grr::Meshes {

/// The first sizes of the pools of the resident meshes' vertices and indices, which grow by a
/// quarter when full (Episode 25's underground holds 161 MB and 55 MB, another mission 260 MB of
/// vertices), up to the device's largest buffer.
inline constexpr u64 VertexBytes = 128_MB;
inline constexpr u64 IndexBytes = 64_MB;

/// A vertex in the renderer's buffer, in three parts that lie apart. The position, all a solid
/// draw's depth needs. The first texture coordinates and the second (the first again for a mesh
/// without them), the normal in half floats (zeros for a mesh without normals) and the position's
/// fourth value (1 where its format has three; the characters' contour shells split a triangle's
/// edge only where it is above 0): all the walls' colours need besides, most of the picture. Then
/// the four bones a skinned mesh's vertex follows and their weights (zeros for other meshes), the
/// colour in 255ths (white for a mesh without colours, or with colours in a format other than
/// 8_8_8_8 UNORM), and the tangent and binormal in half floats (zeros for a mesh without them).
/// Indices are 16 bits each; a mesh's follow twice, the second time with one vertex for all in the
/// same place, for the draws that write depth alone. Those vertices come first in the mesh.
/// A skinned mesh's list for split.vert may follow (Resident::split).
using Position = std::array<float, 3>;
struct Surface {
    std::array<float, 2> texcoord;
    std::array<float, 2> texcoord1;
    std::array<u16, 4> normal;
};
static_assert(sizeof(Surface) == 24);
struct Vertex {
    std::array<u8, 4> bones;
    std::array<float, 4> weights;
    std::array<u8, 4> colour;
    std::array<u16, 4> tangent;
    std::array<u16, 4> binormal;
};
static_assert(sizeof(Vertex) == 40);

/// A float as a half float, rounded half up; too small for one, zero; too large, infinity.
u16 ToHalf(float value);

/// Where a resident mesh lies in the renderer's buffers, in vertices and in indices.
struct Resident {
    u32 first_vertex;
    u32 first_index;
    /// The indices of the game's mesh; as many for depth alone lie behind them, and with split four
    /// for each into the vertices that split.vert makes of its triangles.
    u32 index_count;
    /// Its vertices hold the bones and weights of its skin.
    bool skinned;
    bool split;
    /// The least and the greatest of the positions its indices draw, the first above the second
    /// when they draw none.
    std::array<Position, 2> box;
};

/// Where a mesh of the game holds its serial, by which Find finds it.
inline constexpr u64 SerialOffset = 0x170;

/// When the executable loads: observes the mesh builds and frees.
bool Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

/// Threads that capture a frame: where the mesh at mesh lies. False while it is not resident.
bool Find(u64 mesh, Resident& resident);

/// Draw thread: how many times over a range of the triangles of a mesh it draws covers the screen,
/// about, hidden parts and turned away ones too.
float ScreensOf(u64 mesh, u32 first_index, u32 index_count,
                const std::array<float, 16>& world_view_proj);

/// Any thread: asks the memory for what Find reads, first its entry, then what that leads to.
void FetchEntry(u64 mesh);
void FetchResident(u64 mesh);

/// Render thread: creates the vertex and index buffers and a staging buffer for each of slots
/// frame slots.
bool Create(const Device& device, Memory& memory, u32 slots);

/// Render thread, before the frame's draws, outside a render pass: frees the meshes the game freed
/// once frames up to completed no longer draw them, and records into cmd the uploads of the meshes
/// built since, staged in slot's staging buffer. frame counts the render thread's frames; each
/// frame draws the scene it took before this call.
void Upload(vk::CommandBuffer cmd, u32 slot, u64 frame, u64 completed);

/// The buffer of the vertices, every position first, and where the surfaces and the rest of each
/// begin in it. The two positions before a mesh's first vertex are its box.
vk::Buffer VertexBuffer();
vk::DeviceSize SurfacesOffset();
vk::DeviceSize AttributesOffset();
vk::Buffer IndexBuffer();
vk::DeviceSize IndexSize();
/// The larger one's size.
vk::DeviceSize LargestBuffer();

struct Stats {
    u32 resident;
    u32 waiting;
    u64 waiting_bytes;
    u64 vertex_bytes;
    u64 index_bytes;
    /// The pools' sizes now.
    u64 vertex_pool_bytes;
    u64 index_pool_bytes;
    /// Since the last call.
    u32 uploaded;
    u64 uploaded_bytes;
    /// Since the start: meshes without index data or position slot, with positions in another
    /// format, with indices past their vertices, with no room past the device's largest buffer or
    /// its memory, and with the serial of a resident mesh.
    u32 no_data;
    u32 other_format;
    u32 bad_indices;
    u32 no_room;
    u32 collisions;
    /// Indices outside every draw of their mesh and past its vertices, written as 0.
    u64 padding;
    /// Meshes without texture coordinates in a format the renderer reads, without normals in one,
    /// and with colours in another; skinned meshes, and those whose skin is in another format or
    /// names a bone past 255.
    u32 no_texcoord;
    u32 no_normal;
    u32 other_colour;
    u32 skinned;
    u32 bad_skin;
};
Stats TakeStats();

} // namespace GrrPort::Grr::Meshes
