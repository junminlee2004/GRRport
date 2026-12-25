// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <numeric>
#include <span>
#include <thread>
#include <utility>
#include <immintrin.h>
#include <xbyak/xbyak.h>

#include "common/logging/log.h"
#include "video_core/grrport/grr/game_work.h"
#include "video_core/grrport/hooks.h"

namespace GrrPort::Grr::GameWork {

namespace {

constexpr u64 ImageBase = 0x400000;

// The 3D frame, FUN_00428de0(result, renderer, frame packet). Of its passes these change what the
// CPU reads: the auto exposure, FUN_006732b0(result, renderer + 0xab70, packet), whose results the
// game's logic and the capture read, and the particles' draws, FUN_006a6570(system, packet) and
// FUN_006a6830(system, packet, list), which sort them and which the capture observes.
constexpr Hooks::Entry DrawFrame{0x428de0, 6, Hooks::FramePrologue};
constexpr u64 Exposure = 0x6732b0;
constexpr u64 RendererExposure = 0xab70;
constexpr u64 Particles = 0x6a6570;
constexpr u64 Distortion = 0x6a6830;
constexpr u64 ParticleSystem = 0x4930;
constexpr u64 DistortionBefore = 0x80;
constexpr u64 DistortionAfter = 0xa0;
constexpr u32 Drawn = 0x10000000;
// The renderer's byte for a copy of the scene made in the frame before, which the first
// distortion list draws with, and what makes the frame copy it: the motion blur's switch, the
// distortion and refraction items' and the stones' counts, and the two distortion lists' spans.
constexpr u64 SceneCopied = 0xfd70;
constexpr u64 MotionBlur = 0x22a33f2;
constexpr std::array<u64, 5> CopyCounts{0x4bd8, 0x4bdc, 0x4be0, 0x4be4, 0x4c18};
constexpr std::array<u64, 2> CopySpans{0x49b8, 0x49d8};

// The queue's sort, FUN_0066cfc0(packet): its keys by their low halves, each an item's category,
// variant and id, then the place of each category's first from their counts.
constexpr Hooks::Entry SortKeys{0x66cfc0, 5, {0x55, 0x48, 0x89, 0xe5, 0x53}};
constexpr u64 CategoryFirsts = 0x4a40;
constexpr u32 QueueCategories = 70;

// The device wrapper's draws, FUN_00413d30 and FUN_004142c0, which the capture observes as they
// are called. The wrapper's end of a frame, FUN_004120e0(device): the commands' submission, which
// ends with the GPU writing the device's frame number (+0x58) to its label (*+0x78), for which
// FUN_00411860 and FUN_00411da0 spin; the open device (0x22a72d8) and its thread (+0x1c0) cleared.
constexpr Hooks::Entry Draw{0x413d30, 6, Hooks::FramePrologue};
constexpr Hooks::Entry DrawIndexed{0x4142c0, 6, Hooks::FramePrologue};
constexpr Hooks::Entry EndDevice{0x4120e0, 6, Hooks::FramePrologue};
constexpr u64 DeviceFrame = 0x58;
constexpr u64 DeviceLabel = 0x78;
constexpr u64 DeviceThread = 0x1c0;
constexpr u64 OpenDevice = 0x22a72d8;

// The frame packet's list of the models to cull, which threads share.
struct ModelList {
    u64* models;
    u32 pushed;
    u32 claimed;
    u32 written; // those before it are in models
    u32 end;     // ~0 until all are pushed
};
constexpr u64 CullList = 0x2a68;

// The job that makes a frame's items, which Main starts (FUN_00426ab0(renderer)) and FUN_00426690
// saw through on a thread of its own. Three threads cull, FUN_0066d870(packet), with
// FUN_0066d010(result, packet, model) for a model and those under it, which pushes the visible ones
// on the second list (the packet at rbp - 0x78, the model at rbp - 0x80). Three others,
// FUN_0066dbe0(packet), make their items with FUN_0066dd30(result, packet, model, copy, number).
// Then the particles' thread runs FUN_0066d990(packet) over the third list, the visible emitters,
// and Main and the draw thread go on. Here all six cull, each makes the items of what it culled,
// which it has in its cache, and the last to end sees to the particles and wakes the two. A few
// models hold most of a city under them, so a thread hands those on once others run out of work.
constexpr Hooks::Entry StartJob{0x426ab0, 7, {0x48, 0x81, 0xc7, 0xa8, 0xee, 0x01, 0x00}};
constexpr Hooks::Entry CullModels{0x66d870, 6, Hooks::FramePrologue};
constexpr Hooks::Entry DrawModels{0x66dbe0, 6, Hooks::FramePrologue};
constexpr u64 CullModel = 0x66d010;
constexpr u64 DrawModel = 0x66dd30;
constexpr Hooks::Entry PushVisible{0x66d43e, 7, {0x48, 0x8d, 0xba, 0x98, 0x2a, 0x00, 0x00}};
constexpr u64 VisiblePushed = 0x66d4c0;
// The loop of FUN_0066d010 over the models under the one at r13, from the padding before it.
constexpr Hooks::Entry ModelsUnder{0x66d4f1, 6, {0x66, 0x66, 0x66, 0x66, 0x66, 0x66}};
constexpr u64 ModelsUnderEnd = 0x66d6dc;
constexpr u64 UnderCount = 0x38;
constexpr u64 UnderOffset = 0x40;
constexpr u64 ModelTables = 0x90;
constexpr u64 ModelInUse = 0x190;
constexpr u64 ModelHidden = 0x198;
constexpr u64 ModelDetail = 0x254;
constexpr u64 ModelFade = 0x26c;
constexpr u64 FrameSeconds = 0x19e8434;
constexpr u64 Signal = 0x4018c0;
constexpr u64 Renderer = 0x22a9e88;
constexpr u64 CullStart = 0x1eeb8;
constexpr u64 DrawStart = 0x1eec8;
constexpr u64 EmitterReady = 0x1eee8;
// Of the threads' ends, which only FUN_00426690 waits for; a semaphore whose first word is 0 is not
// signalled.
constexpr std::array<u64, 2> ThreadEnds{0x1eef8, 0x1ef08};
constexpr std::array<u64, 2> JobEnds{0x1f0a8, 0x1f0b8};
constexpr s32 ThreadsEach = 3;
constexpr u64 ParticleJob = 0x66d990;
constexpr u64 EmitterCount = 0x2ac0;
constexpr u64 EmitterEnd = 0x2acc;
constexpr u64 EmitterRoom = 0x2ad8;
// What a model puts in place of its materials' parameters and textures while its items are made,
// two lists, goes into one of the four copies that each material keeps. The game's draw threads use
// the first three, Main the first; the last holds what the materials were made with.
constexpr u64 ModelParameters = 0x178;
constexpr u64 ModelTextures = 0x188;
constexpr u32 UntouchedCopy = 3;
// The most signals the particles' job can have waiting, one for each visible emitter. It starts
// after the last of them.
constexpr u64 EmitterSignals = 0x4263e2;

// The boxes of a model's bones in the world, in FUN_00436a60: the loop over a box's eight corners.
constexpr Hooks::Entry BoxCorners{0x4377e0, 6, {0xc5, 0x7a, 0x7e, 0x44, 0x18, 0x08}};
constexpr u64 BoxCornersEnd = 0x43797a;

// Whether a box is in each of the shadow's cascades, FUN_00440600(shadow, centre, half size,
// cascades to look at): the shadow's mode (2 with cascades), its light's view-projection, and each
// cascade's least and greatest corners and its scale.
constexpr Hooks::Entry CascadesOfBox{0x440600, 7, {0x48, 0x83, 0xec, 0x18, 0x41, 0x89, 0xc8}};
constexpr u64 ShadowViewProj = 0xd0;
constexpr u64 ShadowCascades = 0x500;
constexpr u64 CascadeStride = 0x3a0;
constexpr u64 CascadeGreatest = 0x10;
constexpr u64 CascadeScale = 0x20;

// An item of the game's Z prepass, FUN_006544d0(result, item), which only that pass reads. Its
// result is the success code.
constexpr Hooks::Entry PrepassItem{0x6544d0, 6, Hooks::FramePrologue};
constexpr u64 Success = 0x22ee47c;

// A new item in the queue, FUN_0066a5c0(packet, key's place, item's place, category, size,
// constants' place, their size, variant, id). Every item took five counters that all draw threads
// write; here a thread takes room for many at a time, and gives its keys in many at a time.
constexpr Hooks::Entry MakeItem{0x66a5c0, 6, Hooks::FramePrologue};
constexpr u64 KeyCount = 0x2c0c;
constexpr u64 ItemsRoom = 0x2c14;
constexpr u64 ItemsUsed = 0x2c18;
constexpr u64 Items = 0x2c20;
constexpr u64 Keys = 0x2c28;
constexpr u64 ConstantBlock = 0x2c48;
constexpr u64 ConstantBase = 0x2c50;
constexpr u64 ConstantsRoom = 0x2c54;
constexpr u64 ConstantsUsed = 0x2c58;
constexpr u64 CategoryCounts = 0x4b58;
constexpr u32 MaxKeys = 0x8000;
constexpr u32 ItemsChunk = 0x4000;
constexpr u32 ConstantsChunk = 0x10000;

// Where an item's constants are (+0x10 in 16-byte vectors of their block).
struct ConstantPlace {
    u64 block;
    s32 offset;
    u32 size;
    u32 first;
};

// A model under another, shown at some levels of detail or, from no negative distance, between two.
struct Under {
    u64 model;
    u32 unused;
    u8 first_detail;
    u8 last_detail;
    u16 unused2;
    float nearest;
    float farthest;
};
static_assert(sizeof(Under) == 0x18);

// How a model is shown: at once or fading in (Entering), or fading out. One comes with the one it
// is under; frame tells whether it was seen the frame before.
struct Fade {
    enum : u32 { None = 0, Shown = 1, Leaving = 2, Entering = 3 };
    u32 state;
    float amount;
    s32 frame;
};

struct Detail {
    u32 level;
    float distance;
};

struct Chunk {
    u32 next;
    u32 end;
};

// What a cull thread holds while it makes a frame's items, packet 0 on other threads.
struct ItemMaker {
    u64 packet;
    Chunk items;
    Chunk constants;
    u32 key_count;
    u32 number;
    std::array<u64, 512> keys;
};
thread_local ItemMaker t_maker;

// Read all the time by every thread, so apart from what they write.
alignas(64) u64 g_module_base = 0;
const void* g_make_item = nullptr;

template <typename T>
T& At(u64 address) {
    return *reinterpret_cast<T*>(address);
}

u64 Image(u64 address) {
    return g_module_base + address - ImageBase;
}

template <typename... Args>
void Call(u64 address, Args... args) {
    reinterpret_cast<void PS4_SYSV_ABI (*)(Args...)>(Image(address))(args...);
}

void PS4_SYSV_ABI OnDrawFrame(u32* result, u64 renderer, u64 packet) {
    u32 ignored;
    Call(Exposure, &ignored, renderer + RendererExposure, packet);
    const u64 system = packet + ParticleSystem;
    Call(Particles, system, packet);
    const bool copies =
        At<u8>(Image(MotionBlur)) != 0 ||
        std::ranges::any_of(CopyCounts, [&](u64 at) { return At<u32>(packet + at) != 0; }) ||
        std::ranges::any_of(
            CopySpans, [&](u64 at) { return At<u64>(packet + at) != At<u64>(packet + at + 8); });
    u8& copied = At<u8>(renderer + SceneCopied);
    if (copies) {
        if (copied != 0) {
            Call(Distortion, system, packet, system + DistortionBefore);
        }
        Call(Distortion, system, packet, system + DistortionAfter);
    }
    copied = copies ? 1 : 0;
    *result = Drawn;
}

void PS4_SYSV_ABI OnDraw() {}

void PS4_SYSV_ABI OnEndDevice(u64 device) {
    At<u32>(At<u64>(device + DeviceLabel)) = At<u32>(device + DeviceFrame);
    At<u64>(Image(OpenDevice)) = 0;
    At<u64>(device + DeviceThread) = 0;
}

// The keys a thread holds go into the packet's queue, which is sorted later.
void GiveKeys(ItemMaker& maker) {
    std::atomic_ref count{At<u32>(maker.packet + KeyCount)};
    u32 first = count.load(std::memory_order_relaxed);
    u32 given = 0;
    do {
        given = std::min(maker.key_count, MaxKeys - std::min(first, MaxKeys));
    } while (!count.compare_exchange_weak(first, first + given, std::memory_order_relaxed));
    std::array<u32, 256> counts{};
    u64* const keys = At<u64*>(maker.packet + Keys) + first;
    for (u32 i = 0; i < given; i++) {
        keys[i] = maker.keys[i];
        counts[(maker.keys[i] >> 24) & 0xff]++;
    }
    for (u32 category = 0; category < counts.size(); category++) {
        if (counts[category] != 0) {
            std::atomic_ref{At<u32>(maker.packet + CategoryCounts + category * 4)}.fetch_add(
                counts[category], std::memory_order_relaxed);
        }
    }
    maker.key_count = 0;
}

// Takes size bytes for a thread from its chunk, or from a new one of the shared room.
bool Take(Chunk& chunk, u32 size, u32 chunk_size, u32& shared, u32 room, u32& offset) {
    // The copies in a shared item are of different threads: whole cache lines for each.
    if (size >= 0x100) {
        chunk.next = std::min((chunk.next + 63) & ~63u, chunk.end);
    }
    if (chunk.end - chunk.next < size) {
        std::atomic_ref used{shared};
        u32 first = used.load(std::memory_order_relaxed);
        u32 taken = 0;
        do {
            if (first > room || room - first < size) {
                return false;
            }
            taken = std::min(std::max(size, chunk_size), room - first);
        } while (!used.compare_exchange_weak(first, first + taken, std::memory_order_relaxed));
        chunk = {first, first + taken};
    }
    offset = chunk.next;
    chunk.next += size;
    return true;
}

u64 PS4_SYSV_ABI OnMakeItem(u64 packet, u64* key, u64* item, u32 category, u32 size,
                            ConstantPlace* constants, u32 constants_size, u32 variant, u32 id) {
    ItemMaker& maker = t_maker;
    u32 constants_at = 0;
    u32 item_at = 0;
    if (maker.packet != packet ||
        !Take(maker.constants, (constants_size + 15) & ~15u, ConstantsChunk,
              At<u32>(packet + ConstantsUsed), At<u32>(packet + ConstantsRoom), constants_at) ||
        !Take(maker.items, (size + 15) & ~15u, ItemsChunk, At<u32>(packet + ItemsUsed),
              At<u32>(packet + ItemsRoom), item_at)) {
        // Another thread's item, or no room, for which the game has its own ways.
        return reinterpret_cast<decltype(&OnMakeItem)>(const_cast<void*>(g_make_item))(
            packet, key, item, category, size, constants, constants_size, variant, id);
    }
    *constants = {At<u64>(packet + ConstantBlock),
                  static_cast<s32>(At<u32>(packet + ConstantBase) + constants_at), constants_size,
                  0};
    *item = At<u64>(packet + Items) + item_at;
    *key = u64{item_at >> 4} << 32 | category << 24 | (variant & 0xff) << 16 | (id & 0xffff);
    if (maker.key_count == maker.keys.size()) {
        GiveKeys(maker);
    }
    maker.keys[maker.key_count++] = *key;
    return 1;
}

// The copies of the materials' values that models may change, each a thread's at a time.
alignas(64) std::array<std::atomic<bool>, UntouchedCopy> g_copies{};
// The models' numbers, which order the effects of one from those of the others.
alignas(64) std::atomic<u32> g_numbers{};
constexpr u32 NumbersEach = 32;
// A model of the first list, or some of those under one.
struct Models {
    u64 above;
    u32 next;
    u32 end;
};

// Those handed on to threads without work: each one's place is taken once, those before given and
// from taken on wait. The threads that have yet to end the frame's job, and those of them that may
// hand some on.
alignas(64) std::array<Models, 4096> g_shared{};
std::array<std::atomic<bool>, 4096> g_shared_ready{};
alignas(64) std::atomic<u32> g_given{};
std::atomic<u32> g_taken{};
std::atomic<s32> g_running{};
std::atomic<s32> g_busy{};

u32 GivenModels() {
    return std::min<u32>(g_given.load(), g_shared.size());
}

bool TakeModels(Models& models) {
    u32 place = g_taken.load();
    while (place < GivenModels()) {
        if (g_taken.compare_exchange_weak(place, place + 1)) {
            while (!g_shared_ready[place].exchange(false, std::memory_order_acquire)) {
                _mm_pause();
            }
            models = g_shared[place];
            return true;
        }
    }
    return false;
}

// The loops this thread is in, the outermost first.
thread_local std::array<Models*, 32> t_loops;
thread_local u32 t_depth = 0;

// Hands half of what the outermost loop with models left has yet to begin on, while more threads
// wait for some than there are.
void HandOn() {
    const s32 idle =
        g_running.load(std::memory_order_relaxed) - g_busy.load(std::memory_order_relaxed);
    if (idle <= 0 || idle <= static_cast<s32>(g_given.load(std::memory_order_relaxed) -
                                              g_taken.load(std::memory_order_relaxed))) {
        return;
    }
    const auto loops = std::span{t_loops}.first(t_depth);
    const auto loop = std::ranges::find_if(loops, [](const Models* l) { return l->next < l->end; });
    if (loop == loops.end()) {
        return;
    }
    if (const u32 place = g_given.fetch_add(1); place < g_shared.size()) {
        Models& left = **loop;
        const u32 middle = left.next + (left.end - left.next) / 2;
        g_shared[place] = {left.above, middle, left.end};
        left.end = middle;
        g_shared_ready[place].store(true, std::memory_order_release);
    }
}

// Makes a visible model's items.
void PS4_SYSV_ABI OnPushVisible(u64 packet, u64 model) {
    ItemMaker& maker = t_maker;
    const bool changes = (At<u64>(model + ModelParameters) | At<u64>(model + ModelTextures)) != 0;
    u32 copy = UntouchedCopy;
    while (changes && copy == UntouchedCopy) {
        const auto free = std::ranges::find_if(
            g_copies, [](auto& taken) { return !taken.exchange(true, std::memory_order_acquire); });
        copy = static_cast<u32>(free - g_copies.begin());
    }
    if (maker.number % NumbersEach == 0) {
        maker.number = g_numbers.fetch_add(NumbersEach, std::memory_order_relaxed);
    }
    u32 ignored;
    Call(DrawModel, &ignored, packet, model, copy, ++maker.number);
    if (changes) {
        g_copies[copy].store(false, std::memory_order_release);
    }
}

// Whether a model under one is shown this frame, and how. As the game's loop has it, but for a
// count of those not shown, which nothing reads.
bool IsShown(u64 above, const Under& under) {
    const Fade& from = At<Fade>(above + ModelFade);
    const Detail& detail = At<Detail>(above + ModelDetail);
    Fade& fade = At<Fade>(under.model + ModelFade);
    const bool shown =
        At<u32>(under.model + ModelHidden) == 0 &&
        (under.nearest >= 0.0f
             ? under.nearest <= detail.distance && detail.distance < under.farthest
             : under.first_detail <= detail.level && detail.level <= under.last_detail);
    if (fade.frame + 1 != from.frame) {
        fade = shown ? Fade{Fade::Shown, 1.0f} : Fade{};
    }
    fade.frame = from.frame;
    const float step = At<float>(Image(FrameSeconds));
    if (shown && (from.state & Fade::Shown) != 0) {
        const float amount =
            (from.state & Fade::Leaving) == 0 ? fade.amount + (step + step) : from.amount;
        fade.state = amount >= 1.0f ? Fade::Shown : Fade::Entering;
        fade.amount = amount >= 1.0f ? 1.0f : amount;
        return true;
    }
    if (fade.state == Fade::None) {
        return false;
    }
    const float amount = fade.amount + step * -2.0f;
    fade.state = amount > 0.0f ? Fade::Leaving : Fade::None;
    fade.amount = amount > 0.0f ? amount : 0.0f;
    return amount > 0.0f;
}

void CullUnder(u64 packet, Models models) {
    const Under* const under =
        &At<Under>(At<u64>(models.above + ModelTables) + At<s32>(models.above + UnderOffset));
    const bool listed = t_depth < t_loops.size();
    if (listed) {
        t_loops[t_depth++] = &models;
    }
    while (models.next < models.end) {
        const Under& one = under[models.next++];
        if (At<u8>(one.model + ModelInUse) != 0 && IsShown(models.above, one)) {
            HandOn();
            u32 ignored;
            Call(CullModel, &ignored, packet, one.model);
        }
    }
    t_depth -= listed ? 1 : 0;
}

void PS4_SYSV_ABI OnModelsUnder(u64 packet, u64 model) {
    CullUnder(packet, {model, 0, At<u32>(model + UnderCount)});
}

// The next model of the first list, 0 without one now. A thread is busy before it takes one.
u64 NextModel(ModelList& list) {
    const std::atomic_ref claimed{list.claimed};
    u32 index = claimed.load();
    while (index < std::atomic_ref{list.written}.load(std::memory_order_acquire)) {
        if (!claimed.compare_exchange_weak(index, index + 1)) {
            continue;
        }
        if (const u64 model = list.models[index]; model != 0) {
            return model;
        }
        index++;
    }
    return 0;
}

bool HasModel(ModelList& list) {
    return std::atomic_ref{list.claimed}.load() < std::atomic_ref{list.written}.load() ||
           g_taken.load() < GivenModels();
}

void PS4_SYSV_ABI OnModels(u64 packet) {
    ModelList& list = At<ModelList>(packet + CullList);
    ItemMaker& maker = t_maker;
    maker.packet = packet;
    while (true) {
        while (const u64 model = NextModel(list)) {
            u32 ignored;
            Call(CullModel, &ignored, packet, model);
        }
        for (Models models; TakeModels(models);) {
            CullUnder(packet, models);
        }
        g_busy--;
        // Main adds to the list until it has its end, and a busy thread may hand models on: those
        // that none takes it takes itself before it stops being busy.
        bool ended = false;
        for (u32 waits = 1; !HasModel(list) && !ended; waits++) {
            ended = std::atomic_ref{list.claimed}.load() >= std::atomic_ref{list.end}.load() &&
                    g_busy.load() == 0;
            for (u32 i = 0; i < std::min(waits, 8u); i++) {
                _mm_pause();
            }
            if (waits > 4000) {
                std::this_thread::yield();
            }
        }
        if (ended) {
            break;
        }
        g_busy++;
    }
    GiveKeys(maker);
    maker.packet = 0;
    maker.number = 0;
    maker.items = {};
    maker.constants = {};
    // The next job can begin as soon as the last has woken Main.
    if (g_running.fetch_sub(1) != 1) {
        return;
    }
    const u64 renderer = At<u64>(Image(Renderer));
    At<u32>(packet + EmitterEnd) =
        std::min(At<u32>(packet + EmitterCount), At<u32>(packet + EmitterRoom));
    Call(Signal, renderer + EmitterReady, 1);
    Call(ParticleJob, packet);
    for (const u64 semaphore : JobEnds) {
        Call(Signal, renderer + semaphore, 1);
    }
}

void PS4_SYSV_ABI OnStartJob(u64 renderer) {
    for (const u64 semaphore : ThreadEnds) {
        At<u32>(renderer + semaphore) = 0;
    }
    g_running = 2 * ThreadsEach;
    g_busy = 2 * ThreadsEach;
    g_given = 0;
    g_taken = 0;
    g_numbers = 0;
    Call(Signal, renderer + CullStart, ThreadsEach);
    Call(Signal, renderer + DrawStart, ThreadsEach);
}

// Four passes over the keys, by a byte each, which end where they began.
void PS4_SYSV_ABI OnSortKeys(u64 packet) {
    static std::array<u64, MaxKeys> other;
    const u32 count = std::min(At<u32>(packet + KeyCount), MaxKeys);
    u64* from = At<u64*>(packet + Keys);
    u64* to = other.data();
    std::array<std::array<u32, 256>, 4> places{};
    for (u32 i = 0; i < count; i++) {
        for (u32 byte = 0; byte < places.size(); byte++) {
            places[byte][(from[i] >> (byte * 8)) & 0xff]++;
        }
    }
    for (u32 byte = 0; byte < places.size(); byte++) {
        std::exclusive_scan(places[byte].begin(), places[byte].end(), places[byte].begin(), 0u);
        for (u32 i = 0; i < count; i++) {
            to[places[byte][(from[i] >> (byte * 8)) & 0xff]++] = from[i];
        }
        std::swap(from, to);
    }
    u32* const counts = &At<u32>(packet + CategoryCounts);
    std::exclusive_scan(counts, counts + QueueCategories, &At<u32>(packet + CategoryFirsts), 0u);
}

u32* PS4_SYSV_ABI OnPrepassItem(u32* result) {
    *result = At<u32>(Image(Success));
    return result;
}

u32 PS4_SYSV_ABI OnCascadesOfBox(u64 shadow, const float* centre, const float* half, u32 asked) {
    if (At<u32>(shadow) != 2) {
        return ~0u;
    }
    if (asked == 0) {
        return 0;
    }
    // The least and the most of the eight corners' places, each the row sum of a product by axis.
    __m128 least = _mm_setzero_ps();
    __m128 most = _mm_setzero_ps();
    for (u32 axis = 0; axis < 3; axis++) {
        const __m128 row = _mm_loadu_ps(&At<float>(shadow + ShadowViewProj + axis * 16));
        const __m128 a = _mm_mul_ps(_mm_set1_ps(centre[axis] + half[axis]), row);
        const __m128 b = _mm_mul_ps(_mm_set1_ps(centre[axis] - half[axis]), row);
        least = _mm_add_ps(least, _mm_min_ps(a, b));
        most = _mm_add_ps(most, _mm_max_ps(a, b));
    }
    const __m128 translation = _mm_loadu_ps(&At<float>(shadow + ShadowViewProj + 3 * 16));
    least = _mm_add_ps(least, translation);
    most = _mm_add_ps(most, translation);
    const auto sum = [](__m128 v, bool with_z) {
        const __m128 squares = _mm_mul_ps(v, v);
        const __m128 xy = _mm_add_ss(squares, _mm_shuffle_ps(squares, squares, 1));
        return _mm_cvtss_f32(with_z ? _mm_add_ss(_mm_shuffle_ps(squares, squares, 2), xy) : xy);
    };
    const __m128 zero = _mm_setzero_ps();
    u32 found = 0;
    for (u32 i = 0; i < 4; i++) {
        if (((asked >> i) & 1) == 0) {
            continue;
        }
        const u64 cascade = shadow + ShadowCascades + i * CascadeStride;
        const __m128 from = _mm_loadu_ps(&At<float>(cascade));
        const __m128 to = _mm_loadu_ps(&At<float>(cascade + CascadeGreatest));
        const __m128 outside = _mm_max_ps(_mm_max_ps(_mm_sub_ps(least, to), zero),
                                          _mm_max_ps(_mm_sub_ps(from, most), zero));
        const __m128 scale = _mm_loadl_pi(zero, &At<__m64>(cascade + CascadeScale));
        // A box too small to matter in a cascade is out of it.
        if (sum(outside, true) == 0.0f &&
            sum(_mm_mul_ps(_mm_sub_ps(most, least), scale), false) >= 0x1.a36e2ep-16f) {
            found |= 1u << i;
        }
    }
    return found;
}

// The least and the most of the corners' places (xmm7 and xmm15: x and y, xmm4 and xmm14: z and w)
// and of what these hold: centre (xmm12, xmm13) +- half size (xmm10, xmm11) by the bone's matrix,
// whose rows are halved alike from rbp - 0x90 down. Each is the row sum of a product by axis, as
// the corners' places are.
void WriteBoxCorners(Xbyak::CodeGenerator& c) {
    using namespace Xbyak::util;
    const std::array sides{xmm0, xmm1};
    const std::array depths{xmm2, xmm3};
    c.vaddps(xmm0, xmm12, xmm10);
    c.vsubps(xmm1, xmm12, xmm10);
    c.vaddps(xmm2, xmm13, xmm11);
    c.vsubps(xmm3, xmm13, xmm11);
    for (int half = 0; half < 2; half++) {
        const auto row = [half](int axis) { return ptr[rbp - 0x90 - 0x20 * axis - 0x10 * half]; };
        for (int axis = 0; axis < 3; axis++) {
            const auto& ends = axis == 2 ? depths : sides;
            const u8 lane = axis == 1 ? 0x55 : 0;
            c.vshufps(xmm5, ends[0], ends[0], lane);
            c.vshufps(xmm6, ends[1], ends[1], lane);
            c.vmulps(xmm5, xmm5, row(axis));
            c.vmulps(xmm6, xmm6, row(axis));
            c.vminps(xmm10, xmm5, xmm6);
            c.vmaxps(xmm11, xmm5, xmm6);
            if (axis == 0) {
                c.vmovaps(xmm8, xmm10);
                c.vmovaps(xmm9, xmm11);
            } else {
                c.vaddps(xmm8, xmm8, xmm10);
                c.vaddps(xmm9, xmm9, xmm11);
            }
        }
        c.vshufps(xmm5, xmm13, xmm13, 0x55);
        c.vmulps(xmm5, xmm5, row(3));
        c.vaddps(xmm8, xmm8, xmm5);
        c.vaddps(xmm9, xmm9, xmm5);
        const Xbyak::Xmm least = half == 0 ? xmm7 : xmm4;
        const Xbyak::Xmm most = half == 0 ? xmm15 : xmm14;
        c.vminps(least, xmm8, least);
        c.vmaxps(most, xmm9, most);
    }
}

} // namespace

void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    using namespace Xbyak::util;
    g_module_base = module_base;
    const auto replace = [&](const Hooks::Entry& entry, auto* target,
                             const void** original = nullptr) {
        if (Hooks::Replace(module_base, entry, c, capacity, reinterpret_cast<const void*>(target),
                           original) != Hooks::Result::Hooked) {
            LOG_ERROR(Render_Vulkan,
                      "GRRport: the game's drawing at {:#x} is not the expected code",
                      entry.address);
        }
    };
    replace(DrawFrame, &OnDrawFrame);
    replace(Draw, &OnDraw);
    replace(DrawIndexed, &OnDraw);
    replace(EndDevice, &OnEndDevice);
    replace(StartJob, &OnStartJob);
    replace(CullModels, &OnModels);
    replace(DrawModels, &OnModels);
    replace(MakeItem, &OnMakeItem, &g_make_item);
    replace(PrepassItem, &OnPrepassItem);
    replace(SortKeys, &OnSortKeys);
    replace(CascadesOfBox, &OnCascadesOfBox);
    if (capacity - c.getSize() < 1024) {
        return;
    }
    const u8* const push = c.getCurr();
    c.mov(rdi, ptr[rbp - 0x78]);
    c.mov(rsi, ptr[rbp - 0x80]);
    c.mov(rax, reinterpret_cast<u64>(&OnPushVisible));
    c.call(rax);
    c.jmp(reinterpret_cast<const void*>(Image(VisiblePushed)), Xbyak::CodeGenerator::T_NEAR);
    replace(PushVisible, push);
    const u8* const under = c.getCurr();
    c.mov(rdi, ptr[rbp - 0x78]);
    c.mov(rsi, r13);
    c.mov(rax, reinterpret_cast<u64>(&OnModelsUnder));
    c.call(rax);
    c.jmp(reinterpret_cast<const void*>(Image(ModelsUnderEnd)), Xbyak::CodeGenerator::T_NEAR);
    replace(ModelsUnder, under);
    At<u32>(Image(EmitterSignals)) = 0x10000;
    const u8* const corners = c.getCurr();
    WriteBoxCorners(c);
    c.jmp(reinterpret_cast<const void*>(Image(BoxCornersEnd)), Xbyak::CodeGenerator::T_NEAR);
    replace(BoxCorners, corners);
}

} // namespace GrrPort::Grr::GameWork
