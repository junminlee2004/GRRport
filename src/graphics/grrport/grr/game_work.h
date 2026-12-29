// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <cstddef>
#include "common/types.h"

namespace Xbyak {
class CodeGenerator;
}

// The game's own work for its frames that nothing reads while GRRport draws them: the passes and
// draws it writes GPU commands for, and their submission.
namespace GrrPort::Grr::GameWork {

/// When the executable loads, before the hooks that observe the same functions: puts what the
/// port still reads of that work in its place. The stubs go to c, within capacity bytes.
void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

/// The most keys, one an item, that a frame packet's queue holds: Install makes room for them in
/// place of the game's own 0x8000.
inline constexpr u32 MaxKeys = 0x20000;

/// Render thread: how far away the world's models and the characters change their level of detail,
/// in percent of the game's own distances.
void SetDetail(u32 world, u32 characters);

/// The item of a wall (G_BG_Main) or of a stand-in in place of the game's, which takes some three
/// times the memory: the threads that make the thousands of a frame and the one that captures them
/// wait for little else. Its World * ViewProj matrices, one an instance, lie apart from it on cache
/// lines of their own.
struct BackgroundItem {
    enum : u16 { Wall = 1, StandIn = 2 };
    // Of an item of the game's own, the low half of its class's address, a multiple of 8.
    u16 kind;
    u16 instances;
    // Where the matrices are among the packet's items, in 16 bytes.
    u32 matrices;
    // The draw object.
    u64 material;
};
static_assert(sizeof(BackgroundItem) == 16);

/// A wall's, with the textures and constants its variant reads.
struct WallItem {
    BackgroundItem item;
    u64 texture;
    u64 specular_map;
    u64 normal_map;
    std::array<float, 3> colour;
    // The specular's power and strength, and the normal's scale.
    std::array<float, 3> surface;
};
static_assert(sizeof(WallItem) == 64);

} // namespace GrrPort::Grr::GameWork
