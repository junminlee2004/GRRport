// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include "common/types.h"

// One frame's scene, as the capture writes it for the renderer.
namespace GrrPort::Grr::Scene {

/// What the render thread reads on the CPU, kept in ordinary memory beside the ring slot.
struct Header {
    /// The game's view-projection (frame packet +0x140), 16 floats in its order: a row vector
    /// times it gives clip space with depth from -w to w, as in OpenGL.
    std::array<float, 16> view_proj{};
    std::array<float, 4> eye{};
    /// Markers in the slot.
    u32 markers = 0;
    /// Queue keys walked; of their items, those whose constants begin with World and
    /// World * ViewProj (row-major or column-major), those whose constants have another layout,
    /// and those without constants in the frame's constant memory.
    u32 keys = 0;
    u32 row_major = 0;
    u32 column_major = 0;
    u32 other_layout = 0;
    u32 no_constants = 0;
};

/// The world position of one drawn item, read in the slot by the GPU as a vertex attribute.
struct Marker {
    float x;
    float y;
    float z;
    u32 category;
};
static_assert(sizeof(Marker) == 16);

/// The queue holds at most this many keys (FUN_006705a0).
inline constexpr u32 MaxMarkers = 0x8000;
inline constexpr u64 PacketBytes = MaxMarkers * sizeof(Marker);

} // namespace GrrPort::Grr::Scene
