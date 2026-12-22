// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <chrono>
#include <limits>
#include <thread>

#include <xbyak/xbyak.h>

#include "common/gravity_rush.h"
#include "common/logging/log.h"
#include "common/memory_patcher.h"
#include "core/libraries/error_codes.h"
#include "core/memory.h"
#include "video_core/grrport/capture.h"
#include "video_core/grrport/emulated_gpu.h"
#include "video_core/grrport/grr/clock.h"
#include "video_core/grrport/grr/frame_capture.h"
#include "video_core/grrport/grr/steps.h"
#include "video_core/grrport/grr/sway.h"
#include "video_core/grrport/grrport.h"
#include "video_core/grrport/hooks.h"
#include "video_core/grrport/meshes.h"
#include "video_core/grrport/mouse_camera.h"
#include "video_core/grrport/movies.h"
#include "video_core/grrport/player_control.h"
#include "video_core/grrport/renderer.h"
#include "video_core/grrport/textures.h"
#include "video_core/grrport/timeline.h"
#include "video_core/grrport/ui_capture.h"

namespace GrrPort {

namespace {

constexpr u64 StubAreaSize = 16_KB;
// Past the module's 8 MB trampoline area and within reach of a rel32 jump from the executable.
constexpr u64 StubAreaOffset = 32_MB;

// The frame graph FUN_0142ec00: the game's draw thread calls it once per frame.
constexpr Hooks::Entry FrameGraph{0x142ec00, 6, Hooks::FramePrologue};

// The draw thread's change to its next context, at the end of each frame.
constexpr Hooks::Entry NextContext{0x16147e0, 6, Hooks::FramePrologue};

// The particle manager's first and last steps of a frame, inside the frame graph.
constexpr Hooks::Entry ParticleSetup{0x14a31c0, 6, Hooks::FramePrologue};
constexpr Hooks::Entry ParticleList{0x14a3ba0, 6, Hooks::FramePrologue};

void PS4_SYSV_ABI OnParticleSetup(u32, const Hooks::Registers* registers, u64) {
    Capture::OnParticleSetup(registers->rdi);
}

void PS4_SYSV_ABI OnParticleList(u32, const Hooks::Arguments* arguments, u64) {
    Capture::OnParticleList(arguments->rdi);
}

// FUN_0142ec00(T + 0xa0, view, ...): rdi is the frame graph, rsi the view the frame draws.
void PS4_SYSV_ABI OnFrameGraph(u32, const Hooks::Registers* registers, u64) {
    Capture::OnFrame(registers->rdi, registers->rsi);
}

void PS4_SYSV_ABI OnFrameGraphEnd(u32, const Hooks::Arguments*, u64) {
    UiCapture::OnFrameGraphEnd();
}

void PS4_SYSV_ABI OnNextContext(u32, const Hooks::Registers*, u64) {
    Capture::OnFrameEnd();
}

// GRR's Fios read FUN_00405510(file, buffer, size, flags, offset, callback, context, priority).
constexpr Hooks::Entry GrrFiosRead{0x405510, 6, Hooks::FramePrologue};

using GrrFiosReadFunction = s32 PS4_SYSV_ABI (*)(s32, void*, s32, u8, s32, void*, void*, u8);
GrrFiosReadFunction g_grr_fios_read = nullptr;

// Fios returns op 0 while its 512 ops are in use, and the loaders then parse unfilled buffers.
// Only FIOS2Driver::UserCallback frees ops, so a stall of that thread fills the pool in a scene
// load; the read waits for an op. Each op-0 try leaks the game's 32-byte callback object.
s32 PS4_SYSV_ABI OnGrrFiosRead(s32 file, void* buffer, s32 size, u8 flags, s32 offset,
                               void* callback, void* context, u8 priority) {
    for (;;) {
        const s32 op =
            g_grr_fios_read(file, buffer, size, flags, offset, callback, context, priority);
        if (op != 0) {
            return op;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
}

} // namespace

void Install(VAddr module_base) {
    const bool grr = Common::IsGravityRushRemastered();
    if (module_base != MemoryPatcher::g_eboot_address || (!grr && !Common::IsGravityRush2())) {
        return;
    }
    void* area =
        reinterpret_cast<void*>(module_base + MemoryPatcher::g_eboot_image_size + StubAreaOffset);
    if (Core::Memory::Instance()->MapMemory(
            &area, reinterpret_cast<VAddr>(area), StubAreaSize,
            Core::MemoryProt::CpuReadWrite | Core::MemoryProt::CpuExec,
            Core::MemoryMapFlags::NoFlags, Core::VMAType::Code, "GRRport") != ORBIS_OK ||
        reinterpret_cast<VAddr>(area) + StubAreaSize - module_base >
            std::numeric_limits<s32>::max()) {
        LOG_ERROR(Render_Vulkan, "GRRport: no memory for the hook stubs near the executable");
        return;
    }
    Xbyak::CodeGenerator c(StubAreaSize, area);
    if (grr) {
        const void* original = nullptr;
        if (Hooks::Replace(module_base, GrrFiosRead, c, StubAreaSize,
                           reinterpret_cast<const void*>(&OnGrrFiosRead),
                           &original) == Hooks::Result::Hooked) {
            g_grr_fios_read = reinterpret_cast<GrrFiosReadFunction>(const_cast<void*>(original));
        } else {
            LOG_ERROR(Render_Vulkan, "GRRport: the Fios read is not the expected code");
        }
        Grr::FrameCapture::Install(module_base, c, StubAreaSize);
        Grr::Sway::Install(module_base, c, StubAreaSize);
        Grr::Steps::Install(module_base, c, StubAreaSize);
        Grr::Clock::Install(module_base, c, StubAreaSize);
        return;
    }
    const Hooks::Result frame =
        Hooks::ObserveEntry(module_base, FrameGraph, c, StubAreaSize, &OnFrameGraph, 0);
    if (frame != Hooks::Result::Hooked && frame != Hooks::Result::Chained) {
        LOG_ERROR(Render_Vulkan, "GRRport: the frame graph's entry is not the expected code");
        return;
    }
    UiCapture::Install(module_base);
    MouseCamera::Install(module_base, c, StubAreaSize);
    Timeline::Install(module_base, c, StubAreaSize);
    PlayerControl::Install(module_base, c, StubAreaSize);
    if (Hooks::ObserveReturn(module_base, FrameGraph, c, StubAreaSize, &OnFrameGraphEnd, 0) ==
            Hooks::Result::Mismatch ||
        Hooks::ObserveEntry(module_base, NextContext, c, StubAreaSize, &OnNextContext, 0) ==
            Hooks::Result::Mismatch) {
        LOG_ERROR(Render_Vulkan, "GRRport: the screen drawing's hooks are not the expected code");
    }
    if (Hooks::ObserveEntry(module_base, ParticleSetup, c, StubAreaSize, &OnParticleSetup, 0) ==
            Hooks::Result::Mismatch ||
        Hooks::ObserveReturn(module_base, ParticleList, c, StubAreaSize, &OnParticleList, 0) ==
            Hooks::Result::Mismatch) {
        LOG_ERROR(Render_Vulkan, "GRRport: the particle manager is not the expected code");
    }
    if (!Meshes::Install(module_base, c, StubAreaSize) ||
        !Textures::Install(module_base, c, StubAreaSize)) {
        return;
    }
    if (!Movies::Install(module_base, c, StubAreaSize)) {
        LOG_ERROR(Render_Vulkan, "GRRport: the movie update is not the expected code");
    }
    EmulatedGpu::Install(module_base);
    Renderer::Start();
    LOG_INFO(Render_Vulkan, "GRRport: renderer started");
}

} // namespace GrrPort
