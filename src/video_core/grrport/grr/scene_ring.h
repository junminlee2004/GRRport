// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/types.h"
#include "video_core/grrport/grr/scene.h"

// The slots the game's draw thread writes each frame's scene into and the render thread draws
// from. The GPU reads a slot in place. The draw thread never waits: when no slot is free, its
// frame is skipped.
namespace GrrPort::Grr::SceneRing {

// The renderer's frames in flight (at most 3) each hold one; one more is written, one waits.
inline constexpr u32 Slots = 5;
inline constexpr u64 SlotBytes = 5_MB;
static_assert(Scene::PacketBytes <= SlotBytes);

/// Hands the ring's memory to the draw thread: Slots slots of SlotBytes, mapped at cpu.
void Attach(u8* cpu);

/// Draw thread: a free slot to write this frame's scene into, or null.
u8* Begin();

/// Draw thread: the slot Begin returned holds frame's scene, described by header.
void Publish(u64 frame, const Scene::Header& header);

struct Packet {
    u32 slot;
    u64 frame;
    /// The slot's offset in the ring's buffer.
    u64 offset;
    const Scene::Header* header;
};

/// Render thread: waits for a frame newer than seen, then takes the newest and frees the older
/// ones. False when none was left to take.
bool Take(u64 seen, Packet& packet);

/// Render thread: the GPU no longer reads slot.
void Release(u32 slot);

/// Frames the draw thread skipped because no slot was free.
u64 Skipped();

} // namespace GrrPort::Grr::SceneRing
