// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <utility>

#include "graphics/grrport/grr/scene_ring.h"

namespace GrrPort::Grr::SceneRing {

namespace {

enum State : u64 {
    Free,
    Writing,
    Ready,
    InUse,
};

// A ready slot's state is Ready with the frame's number above the two bits, so that a slot written
// again is not taken for the one that was looked at.
bool IsReady(u64 state) {
    return (state & 3) == Ready;
}

struct Slot {
    std::atomic<u64> state{Free};
    // The ring it was written in, set by the draw thread before it is ready.
    u32 ring = 0;
    // Written by the draw thread before the slot is ready, read by the render thread while it is
    // in use.
    Scene::Header header;
    Lists lists;
};

std::array<Slot, Slots> g_slots;
// The ring the render thread offered last, written before g_offered counts it, and the one before
// it; the one the draw thread took up, and writes (the draw thread's alone).
u8* g_offered_cpu = nullptr;
u8* g_old_cpu = nullptr;
Scene::Layout g_offered_layout{};
std::atomic<u32> g_offered{0};
std::atomic<u32> g_taken{0};
u8* g_cpu = nullptr;
Scene::Layout g_layout{};
std::atomic<u64> g_published{0};
// Set in g_published by Nudge, until Take sees it.
constexpr u64 Nudged = 1ull << 63;
std::atomic<u64> g_skipped{0};
// The slot the draw thread is writing; only the draw thread touches it.
u32 g_writing = Slots;

// Whether a frame waits until it is drawn, however many newer ones do.
bool Kept(const Scene::Header& header) {
    return header.capture != 0 || header.cut != 0;
}

} // namespace

void Offer(u8* cpu, const Scene::Layout& layout) {
    g_old_cpu = std::exchange(g_offered_cpu, cpu);
    g_offered_layout = layout;
    g_offered.fetch_add(1, std::memory_order_release);
}

bool TakenUp() {
    const u32 ring = g_offered.load(std::memory_order_relaxed);
    return g_taken.load(std::memory_order_acquire) == ring &&
           std::ranges::none_of(g_slots, [ring](const Slot& slot) {
               return IsReady(slot.state.load(std::memory_order_acquire)) && slot.ring != ring;
           });
}

u8* Begin(Scene::Layout& layout, bool keep) {
    const u32 offered = g_offered.load(std::memory_order_acquire);
    if (offered != g_taken.load(std::memory_order_relaxed)) {
        g_cpu = g_offered_cpu;
        g_layout = g_offered_layout;
        g_taken.store(offered, std::memory_order_release);
    }
    if (g_cpu == nullptr) {
        return nullptr;
    }
    const auto start_writing = [&](u32 i) {
        g_writing = i;
        g_slots[i].ring = offered;
        Lists& lists = g_slots[i].lists;
        lists.movers.clear();
        lists.first_draws.clear();
        lists.splits.clear();
        lists.staged.clear();
        lists.shells.clear();
        lists.large.clear();
        lists.states.clear();
        lists.particle_draws.clear();
        lists.screen_calls.clear();
        lists.queued_textures.clear();
        layout = g_layout;
        return g_cpu + i * g_layout.bytes;
    };
    for (u32 i = 0; i < Slots; i++) {
        u64 expected = Free;
        if (g_slots[i].state.compare_exchange_strong(expected, Writing,
                                                     std::memory_order_acquire)) {
            return start_writing(i);
        }
    }
    // Above the GPU's frame rate the ready frames pile up. The render thread only draws the newest
    // and the kept ones, so the oldest other of two or more is overwritten; by a captured frame,
    // even the only one or, last, a cut one.
    u32 oldest = Slots;
    std::pair<u32, u64> first;
    u32 ready = 0;
    for (u32 i = 0; i < Slots; i++) {
        const u64 state = g_slots[i].state.load(std::memory_order_acquire);
        if (!IsReady(state)) {
            continue;
        }
        ready++;
        const Scene::Header& header = g_slots[i].header;
        const std::pair order{header.cut, state};
        if (header.capture == 0 && (keep || header.cut == 0) &&
            (oldest == Slots || order < first)) {
            oldest = i;
            first = order;
        }
    }
    if ((ready >= 2 || keep) && oldest != Slots) {
        if (g_slots[oldest].state.compare_exchange_strong(first.second, Writing,
                                                          std::memory_order_acquire)) {
            return start_writing(oldest);
        }
        // The render thread has just taken or freed it.
        return Begin(layout, keep);
    }
    g_skipped.fetch_add(1, std::memory_order_relaxed);
    return nullptr;
}

Lists& ListsOf(u32 slot) {
    return g_slots[slot].lists;
}

Lists& NewLists() {
    return g_slots[g_writing].lists;
}

void Publish(u64 frame, const Scene::Header& header) {
    // Empties the CPU's write-combining buffers: a plain store could pass the packet's last writes.
    std::atomic_thread_fence(std::memory_order_seq_cst);
    Slot& slot = g_slots[g_writing];
    slot.header = header;
    slot.state.store(frame << 2 | Ready, std::memory_order_release);
    g_published.store(frame, std::memory_order_release);
    g_published.notify_one();
}

void Nudge() {
    g_published.fetch_or(Nudged, std::memory_order_relaxed);
    g_published.notify_one();
}

bool Take(u64& seen, Packet& packet) {
    g_published.wait(seen, std::memory_order_acquire);
    const u64 published = g_published.fetch_and(~Nudged, std::memory_order_acquire) & ~Nudged;
    const u32 ring = g_offered.load(std::memory_order_relaxed);
    // The draw thread may overwrite the slot picked here before it is taken: pick again then.
    for (;;) {
        u32 newest = Slots;
        u64 newest_state = 0;
        u32 kept = Slots;
        u64 kept_state = 0;
        for (u32 i = 0; i < Slots; i++) {
            u64 state = g_slots[i].state.load(std::memory_order_acquire);
            if (!IsReady(state)) {
                continue;
            }
            const Scene::Header& header = g_slots[i].header;
            // Written in the earlier ring. The game captures a frame once: that one moves.
            if (g_slots[i].ring != ring) {
                const u64 bytes = header.layout.bytes;
                if (header.capture == 0) {
                    g_slots[i].state.compare_exchange_strong(state, Free,
                                                             std::memory_order_acq_rel);
                    continue;
                }
                // A captured frame is not overwritten: if it is still there it stays.
                if (g_slots[i].state.load(std::memory_order_acquire) != state) {
                    continue;
                }
                std::memcpy(g_offered_cpu + i * g_offered_layout.bytes, g_old_cpu + i * bytes,
                            bytes);
                g_slots[i].ring = ring;
            }
            if (newest == Slots || state > newest_state) {
                newest = i;
                newest_state = state;
            }
            if (Kept(header) && (kept == Slots || state < kept_state)) {
                kept = i;
                kept_state = state;
            }
        }
        if (newest == Slots) {
            seen = published;
            return false;
        }
        if (kept != Slots) {
            newest = kept;
            newest_state = kept_state;
        }
        if (!g_slots[newest].state.compare_exchange_strong(newest_state, InUse,
                                                           std::memory_order_acq_rel)) {
            continue;
        }
        for (Slot& slot : g_slots) {
            u64 state = slot.state.load(std::memory_order_acquire);
            // A captured frame waits on even when it was published after the look above.
            if (IsReady(state) && state < newest_state && slot.header.capture == 0) {
                slot.state.compare_exchange_strong(state, Free, std::memory_order_acq_rel);
            }
        }
        packet = {
            .slot = newest,
            .frame = newest_state >> 2,
            .offset = newest * g_offered_layout.bytes,
            .header = &g_slots[newest].header,
        };
        return true;
    }
}

void Release(u32 slot) {
    g_slots[slot].state.store(Free, std::memory_order_release);
}

u64 Skipped() {
    return g_skipped.load(std::memory_order_relaxed);
}

} // namespace GrrPort::Grr::SceneRing
