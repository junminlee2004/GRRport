// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <chrono>
#include <cstring>
#include <limits>
#include <thread>
#include <vector>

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

// GRR's file library libSceFios2.prx takes one op for each file call, and a call gets null while
// all of them are in use. The game and the library's own waiting calls go on without one: with an
// unread buffer, a garbage file handle, or a file left open. Only the game's thread
// FIOS2Driver::UserCallback frees ops, so a stall of that thread used up the game's 512 in a scene
// load. The library now has the most ops that it can number, and a call that still finds none
// waits.
constexpr u64 FiosOps = 0x4000;
constexpr u64 FiosOpBytes = 504;

// What the game hands to the library's start.
struct FiosParameters {
    std::array<u8, 0x30> unknown;
    void* ops;
    u64 ops_bytes;
};

// The library's start and the function that takes an op (attributes, kind).
using FiosStart = s32 PS4_SYSV_ABI (*)(FiosParameters*);
using FiosTakeOp = void* PS4_SYSV_ABI (*)(const void*, u32);
constexpr u64 FiosStartAddress = 0x1090;
constexpr u64 FiosTakeOpAddress = 0x1de80;
constexpr std::array<u8, 17> FiosStartCode{0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41,
                                           0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x28};
constexpr std::array<u8, 14> FiosTakeOpCode{0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41,
                                            0x56, 0x41, 0x54, 0x53, 0x41, 0x89, 0xf6};
// The byte that says whether the library runs: without it no op ever comes free.
constexpr u64 FiosRunsAddress = 0x597c1;

constexpr u64 FiosStubBytes = 64;
u8* g_fios_stubs = nullptr;
FiosStart g_fios_start = nullptr;
FiosTakeOp g_fios_take_op = nullptr;
const volatile u8* g_fios_runs = nullptr;

s32 PS4_SYSV_ABI OnFiosStart(FiosParameters* parameters) {
    // An op takes its bytes and one bit; for this number of ops the library wants the exact size.
    static std::vector<u64> ops(FiosOps * FiosOpBytes / 8 + FiosOps / 64);
    parameters->ops = ops.data();
    parameters->ops_bytes = ops.size() * sizeof(u64);
    return g_fios_start(parameters);
}

void* PS4_SYSV_ABI OnFiosTakeOp(const void* attributes, u32 kind) {
    for (;;) {
        void* const op = g_fios_take_op(attributes, kind);
        if (op != nullptr || *g_fios_runs == 0) {
            return op;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
}

// Sends the calls of a function to ours, from any distance; the stub calls the function itself.
template <typename Function, size_t Size>
Function ReplaceFar(VAddr address, const std::array<u8, Size>& code, Function ours,
                    Xbyak::CodeGenerator& stubs) {
    using namespace Xbyak::util;
    const auto theirs = stubs.getCurr<Function>();
    stubs.db(code.data(), Size);
    stubs.mov(rax, address + Size);
    stubs.jmp(rax);
    Xbyak::CodeGenerator entry(Size, reinterpret_cast<void*>(address));
    entry.mov(rax, reinterpret_cast<u64>(ours));
    entry.jmp(rax);
    return theirs;
}

void InstallFios(VAddr library) {
    const auto is = [&](u64 address, const auto& code) {
        return std::memcmp(reinterpret_cast<const void*>(library + address), code.data(),
                           code.size()) == 0;
    };
    if (!is(FiosStartAddress, FiosStartCode) || !is(FiosTakeOpAddress, FiosTakeOpCode)) {
        LOG_ERROR(Render_Vulkan, "GRRport: the file library is not the expected code");
        return;
    }
    Xbyak::CodeGenerator stubs(FiosStubBytes, g_fios_stubs);
    g_fios_runs = reinterpret_cast<const volatile u8*>(library + FiosRunsAddress);
    g_fios_start = ReplaceFar(library + FiosStartAddress, FiosStartCode, &OnFiosStart, stubs);
    g_fios_take_op = ReplaceFar(library + FiosTakeOpAddress, FiosTakeOpCode, &OnFiosTakeOp, stubs);
}

} // namespace

void Install(VAddr module_base, std::string_view name) {
    const bool grr = Common::IsGravityRushRemastered();
    if (grr && name == "libSceFios2.prx" && g_fios_stubs != nullptr) {
        InstallFios(module_base);
        return;
    }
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
        // InstallFios writes them once the library is loaded.
        g_fios_stubs = c.getCurr<u8*>();
        c.nop(FiosStubBytes);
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
