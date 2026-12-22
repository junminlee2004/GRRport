// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <chrono>
#include <cstring>
#include <utility>

#include <xbyak/xbyak.h>

#include "common/logging/log.h"
#include "core/libraries/audio/audioout.h"
#include "core/libraries/kernel/time.h"
#include "video_core/grrport/grr/clock.h"
#include "video_core/grrport/hooks.h"

namespace GrrPort::Grr::Clock {

namespace {

// Addresses are GoldHEN patch addresses: the executable's first segment at 0x400000.
constexpr u64 CodeBase = 0x400000;

// FUN_004007e0 counts the frame that ends, once a frame, from the process time (us) at which it
// began.
constexpr Hooks::Entry CountFrame{0x4007e0, 6, Hooks::FramePrologue};
constexpr u64 FrameStart = 0x21787a8;

VAddr g_base = 0;
std::chrono::nanoseconds g_stalled{};

void PS4_SYSV_ABI OnCountFrame(u32, const Hooks::Registers*, u64) {
    const std::chrono::nanoseconds stalled = Libraries::AudioOut::StalledTime();
    const std::chrono::nanoseconds lost = stalled - std::exchange(g_stalled, stalled);
    void* const at = reinterpret_cast<void*>(g_base + FrameStart - CodeBase);
    u64 start;
    std::memcpy(&start, at, sizeof(start));
    if (lost.count() == 0 || start == 0) {
        return;
    }
    start += std::min<u64>(std::chrono::duration_cast<std::chrono::microseconds>(lost).count(),
                           Libraries::Kernel::sceKernelGetProcessTime() - start);
    std::memcpy(at, &start, sizeof(start));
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
