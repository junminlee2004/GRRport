// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include "common/types.h"

// One frame's scene, as the capture writes it for the renderer: the markers, then the draws, then
// their indirect commands, which the GPU reads in the ring slot.
namespace GrrPort::Grr::Scene {

/// The world position of one item the renderer does not draw, read as a vertex attribute.
struct Marker {
    float x;
    float y;
    float z;
    u32 category;
};
static_assert(sizeof(Marker) == 16);

/// One mesh draw: the item's World * ViewProj in the game's order (a row vector times it gives
/// clip space with depth from -w to w), its queue category and the descriptor of its texture, read
/// as instance attributes.
struct Draw {
    std::array<float, 16> world_view_proj;
    u32 category;
    u32 texture;
    std::array<u32, 2> padding;
};
static_assert(sizeof(Draw) == 80);

/// VkDrawIndexedIndirectCommand.
struct DrawCommand {
    u32 index_count;
    u32 instance_count;
    u32 first_index;
    s32 vertex_offset;
    u32 first_instance;
};
static_assert(sizeof(DrawCommand) == 20);

/// The queue holds at most this many keys (FUN_006705a0).
inline constexpr u32 MaxMarkers = 0x8000;
inline constexpr u32 MaxDraws = 8192;
inline constexpr u64 DrawsOffset = MaxMarkers * sizeof(Marker);
inline constexpr u64 CommandsOffset = DrawsOffset + MaxDraws * sizeof(Draw);
inline constexpr u64 PacketBytes = CommandsOffset + MaxDraws * sizeof(DrawCommand);

/// What the render thread reads on the CPU, kept in ordinary memory beside the ring slot.
struct Header {
    /// The game's view-projection (frame packet +0x140) and its inverse, 16 floats each in the
    /// game's order.
    std::array<float, 16> view_proj{};
    std::array<float, 16> inverse_view_proj{};
    std::array<float, 4> eye{};
    u32 markers = 0;
    /// Draws in the slot, one per drawn instance, and the indirect commands that draw them.
    u32 draws = 0;
    u32 commands = 0;
    /// Queue keys walked; of their items, those of the Z prepass, which repeats opaque items, and
    /// the vegetation shadow casters.
    u32 keys = 0;
    u32 prepass = 0;
    /// Of the other items drawn once: those whose constants begin with World and
    /// World * ViewProj, those whose constants begin with World * ViewProj alone, those whose
    /// constants have another layout, and those without constants in the frame's constant memory.
    u32 world_and_wvp = 0;
    u32 wvp_only = 0;
    u32 other_layout = 0;
    u32 no_constants = 0;
    /// Items drawn once with World * ViewProj that are of a mesh class (drawn by FUN_00670750).
    u32 mesh_items = 0;
    /// Items drawn as several instances: all of them, those of another class or whose instance
    /// records hold no World and World * ViewProj, and the instances whose two do not agree.
    u32 instanced = 0;
    u32 unknown_instances = 0;
    u32 bad_instances = 0;
    /// Mesh items whose mesh is not resident, whose index range lies past their mesh's, or that
    /// found the slot full.
    u32 not_resident = 0;
    u32 bad_range = 0;
    u32 overflow = 0;
};

} // namespace GrrPort::Grr::Scene
