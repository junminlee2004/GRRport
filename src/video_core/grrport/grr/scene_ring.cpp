// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <atomic>

#include "video_core/grrport/grr/scene_ring.h"

namespace GrrPort::Grr::SceneRing {

namespace {

enum State : u32 {
    Free,
    Writing,
    Ready,
    InUse,
};

struct Slot {
    std::atomic<u32> state{Free};
    std::atomic<u64> frame{0};
    // The ring it was written in, set by the draw thread before it is ready.
    u32 ring = 0;
    // Written by the draw thread before the slot is ready, read by the render thread while it is
    // in use.
    Scene::Header header;
};

std::array<Slot, Slots> g_slots;
// The ring the render thread offered last, written before g_offered counts it; the one the draw
// thread took up, and writes (the draw thread's alone).
u8* g_offered_cpu = nullptr;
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
    g_offered_cpu = cpu;
    g_offered_layout = layout;
    g_offered.fetch_add(1, std::memory_order_release);
}

bool TakenUp() {
    return g_taken.load(std::memory_order_acquire) == g_offered.load(std::memory_order_relaxed);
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
        layout = g_layout;
        return g_cpu + i * g_layout.bytes;
    };
    for (u32 i = 0; i < Slots; i++) {
        u32 expected = Free;
        if (g_slots[i].state.compare_exchange_strong(expected, Writing,
                                                     std::memory_order_acquire)) {
            return start_writing(i);
        }
    }
    // Above the GPU's frame rate the ready frames pile up. The render thread only draws the newest
    // and the kept ones, so the oldest other of two or more is overwritten; by a kept frame, even
    // the only one.
    u32 oldest = Slots;
    u32 ready = 0;
    for (u32 i = 0; i < Slots; i++) {
        if (g_slots[i].state.load(std::memory_order_acquire) != Ready) {
            continue;
        }
        ready++;
        if (!Kept(g_slots[i].header) &&
            (oldest == Slots || g_slots[i].frame.load(std::memory_order_relaxed) <
                                    g_slots[oldest].frame.load(std::memory_order_relaxed))) {
            oldest = i;
        }
    }
    u32 expected = Ready;
    if ((ready >= 2 || keep) && oldest != Slots &&
        g_slots[oldest].state.compare_exchange_strong(expected, Writing,
                                                      std::memory_order_acquire)) {
        return start_writing(oldest);
    }
    g_skipped.fetch_add(1, std::memory_order_relaxed);
    return nullptr;
}

void Publish(u64 frame, const Scene::Header& header) {
    // Empties the CPU's write-combining buffers: a plain store could pass the packet's last writes.
    std::atomic_thread_fence(std::memory_order_seq_cst);
    Slot& slot = g_slots[g_writing];
    slot.header = header;
    slot.frame.store(frame, std::memory_order_relaxed);
    slot.state.store(Ready, std::memory_order_release);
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
        u64 newest_frame = 0;
        u32 kept = Slots;
        u64 kept_frame = 0;
        for (u32 i = 0; i < Slots; i++) {
            if (g_slots[i].state.load(std::memory_order_acquire) != Ready) {
                continue;
            }
            // Written in an earlier ring.
            if (g_slots[i].ring != ring) {
                u32 expected = Ready;
                g_slots[i].state.compare_exchange_strong(expected, Free, std::memory_order_acq_rel);
                continue;
            }
            const u64 frame = g_slots[i].frame.load(std::memory_order_relaxed);
            if (newest == Slots || frame > newest_frame) {
                newest = i;
                newest_frame = frame;
            }
            if (Kept(g_slots[i].header) && (kept == Slots || frame < kept_frame)) {
                kept = i;
                kept_frame = frame;
            }
        }
        if (newest == Slots) {
            seen = published;
            return false;
        }
        if (kept != Slots) {
            newest = kept;
            newest_frame = kept_frame;
        }
        u32 expected = Ready;
        if (!g_slots[newest].state.compare_exchange_strong(expected, InUse,
                                                           std::memory_order_acq_rel)) {
            continue;
        }
        for (u32 i = 0; i < Slots; i++) {
            if (i == newest || g_slots[i].frame.load(std::memory_order_relaxed) > newest_frame) {
                continue;
            }
            expected = Ready;
            g_slots[i].state.compare_exchange_strong(expected, Free, std::memory_order_acq_rel);
        }
        packet = {
            .slot = newest,
            .frame = newest_frame,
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
