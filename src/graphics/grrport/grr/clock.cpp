// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <chrono>
#include <utility>

#include <xbyak/xbyak.h>

#include "common/logging/log.h"
#include "core/libraries/audio/audioout.h"
#include "core/libraries/kernel/time.h"
#include "graphics/grrport/grr/clock.h"
#include "graphics/grrport/grr/low_latency.h"
#include "graphics/grrport/hooks.h"

namespace GrrPort::Grr::Clock {

namespace {

// FUN_004007e0 counts the frame that ends, once a frame, from the process time (us) at which it
// began.
constexpr Hooks::Entry CountFrame{0x4007e0, 6, Hooks::FramePrologue};
constexpr u64 FrameStart = 0x21787a8;
// The sum of the times (ms) of its last 32 frames, by whose mean it counts each.
constexpr u64 FrameTimes = 0x2178890;
constexpr u32 TimesKept = 32;

VAddr g_base = 0;
std::chrono::nanoseconds g_stalled{};
// While the GPU paces the frames: the last one's time (ms), how far the game's time is behind them
// all, and how much of that the sum holds.
float g_time = 0.0f;
float g_behind = 0.0f;
float g_added = 0.0f;

template <typename T>
T& At(u64 address) {
    return *reinterpret_cast<T*>(g_base + address - Hooks::CodeBase);
}

// Paced by the GPU, the frames go from 3 ms on a loading screen to 15 in a scene at once, and by
// the mean alone a cutscene would stay 0.19 s behind its sound. The game makes up for a 64th of it
// a frame, at most an eighth faster or slower.
void KeepTime(float time) {
    float& sum = At<float>(FrameTimes);
    if (g_time != 0.0f) {
        g_behind += g_time - sum / TimesKept;
    }
    g_time = std::clamp(time, 0.01f, 50.0f);
    const float times = sum - g_added;
    g_added = std::clamp(g_behind / 2.0f, times / -8.0f, times / 8.0f);
    sum = times + g_added;
}

void PS4_SYSV_ABI OnCountFrame(u32, const Hooks::Registers*, u64) {
    const std::chrono::nanoseconds stalled = Libraries::AudioOut::StalledTime();
    const std::chrono::nanoseconds lost = stalled - std::exchange(g_stalled, stalled);
    u64& start = At<u64>(FrameStart);
    if (start == 0) {
        return;
    }
    const u64 time = Libraries::Kernel::sceKernelGetProcessTime() - start;
    const u64 left_out =
        std::min<u64>(std::chrono::duration_cast<std::chrono::microseconds>(lost).count(), time);
    start += left_out;
    if (LowLatency::TakesTurns()) {
        KeepTime(static_cast<float>(time - left_out) / 1000.0f);
    }
}

} // namespace

void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    g_base = module_base;
    if (Hooks::ObserveEntry(module_base, CountFrame, c, capacity, &OnCountFrame, 0) !=
        Hooks::Result::Hooked) {
        LOG_ERROR(Render_Vulkan, "GRRport: the game's clock is not the expected code");
    }
}

} // namespace GrrPort::Grr::Clock
