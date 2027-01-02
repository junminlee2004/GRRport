// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <atomic>
#include <vector>

#include "common/types.h"
#include "graphics/grrport/grr/scene.h"

// The slots the game's draw thread writes each frame's scene into and the render thread draws
// from. The GPU reads a slot in place. The draw thread never waits: when no slot is free, its
// frame is skipped. The render thread offers a larger ring when a frame needs more room; the draw
// thread takes it up at its next frame, and of the frames written in an earlier ring only those
// the game captures are taken. A frame the game captures (Scene::Header::capture), which the comics
// show behind their panels, or one at a cut (Scene::Header::cut) is kept: it is taken before newer
// frames, and not overwritten, but for a cut one by a captured one. When no slot is free, a
// captured frame overwrites even the only one waiting.
namespace GrrPort::Grr::SceneRing {

// The renderer's frames in flight (at most 3) each hold one; one more is written, one waits.
inline constexpr u32 Slots = 5;

/// Whether the renderer keeps a far cascade for a second frame (Scene::Header::far_caster_moved).
inline std::atomic<bool> far_cascades_kept{false};

/// Render thread: a ring of Slots slots of layout.bytes, mapped at cpu, for the draw thread to
/// take up at its next Begin. Not again before TakenUp.
void Offer(u8* cpu, const Scene::Layout& layout);

/// Render thread: the draw thread writes into the ring last offered, and no frame waits in an
/// earlier one.
bool TakenUp();

/// Draw thread: a free slot to write this frame's scene into, and its layout, or null. keep: the
/// frame is one the game captures.
u8* Begin(Scene::Layout& layout, bool keep);

/// Bits of a command's state (Lists::states): the pipeline may leave out its back faces; its depth
/// may be drawn before the scene (Scene::Header::cut_cover), whose pass then draws the pixels at
/// that depth alone.
inline constexpr u8 CullsBack = 1;
inline constexpr u8 DepthFirst = 2;
/// A contour shell's: its texture cuts pixels.
inline constexpr u8 Cuts = 4;

/// What the render thread reads of a slot beside its header: the CPU reads the ring's memory
/// slowly.
struct Lists {
    /// The draws of one instance, for the motion vectors.
    std::vector<Scene::Mover> movers;
    /// The first draw of each command, or of an earlier one whose material it shares: commands in a
    /// row that name one draw go out as one.
    std::vector<u32> first_draws;
    /// By their commands.
    std::vector<Scene::Split> splits;
    /// The commands for a pipeline with a geometry stage, by their own indices
    /// (Device::vertex_splits).
    std::vector<Scene::Split> staged;
    std::vector<Scene::Shell> shells;
    /// The queue's commands of more than Scene::FewDraws draws.
    std::vector<u32> large;
    /// Each command's state, as first_draws by command.
    std::vector<u8> states;
    std::vector<Scene::ParticleDraw> particle_draws;
    std::vector<Scene::ScreenCall> screen_calls;
    /// The descriptors of the textures that the 2D draws need and that were queued as those were
    /// captured.
    std::vector<u32> queued_textures;
};

/// The slot's: the render thread's while it draws the slot.
Lists& ListsOf(u32 slot);

/// Draw thread: those of the slot Begin returned, empty at first.
Lists& NewLists();

/// Draw thread: the slot Begin returned holds frame's scene, described by header.
void Publish(u64 frame, const Scene::Header& header);

struct Packet {
    u32 slot;
    u64 frame;
    /// The slot's offset in the ring's buffer.
    u64 offset;
    const Scene::Header* header;
};

/// Render thread: waits for a frame newer than seen, then takes the oldest kept one or else the
/// newest, and frees the older ones. False when none was left to take, as after Nudge.
bool Take(u64& seen, Packet& packet);

/// Any thread: ends the wait of a Take without a new frame.
void Nudge();

/// Render thread: the GPU no longer reads slot.
void Release(u32 slot);

/// Frames the draw thread skipped because no slot was free.
u64 Skipped();

} // namespace GrrPort::Grr::SceneRing
