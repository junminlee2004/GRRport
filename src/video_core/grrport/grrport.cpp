// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <chrono>
#include <cstring>
#include <limits>
#include <mutex>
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

// GRR's menu pictures stand in a growing array without a lock. The game's thread walks it each
// frame of a menu while the loader of the next menu adds to it, so the walk could go on through an
// array that the loader had just moved and freed: a crash while the title loads.
constexpr Hooks::Entry AddPicture{0x40d1c0, 6, Hooks::FramePrologue};
constexpr Hooks::Entry WalkPictures{0x40d360, 6, Hooks::FramePrologue};
constexpr Hooks::Entry DropPictures{0x40d320, 7, {0x48, 0x8d, 0x0d, 0x49, 0x61, 0xe9, 0x01}};
constexpr u64 PicturesAddress = 0x22a3470;

// The array starts with an allocator, then the first picture and the end.
struct Pictures {
    u64 allocator;
    u32** begin;
    u32** end;
};

std::mutex g_pictures_mutex;
const Pictures* g_pictures = nullptr;
using AddPictureFunction = void* PS4_SYSV_ABI (*)(const void*, u32);
using WalkPicturesFunction = void PS4_SYSV_ABI (*)();
AddPictureFunction g_add_picture = nullptr;
WalkPicturesFunction g_walk_pictures = nullptr;

void* PS4_SYSV_ABI OnAddPicture(const void* name, u32 kind) {
    std::scoped_lock lock{g_pictures_mutex};
    return g_add_picture(name, kind);
}

void PS4_SYSV_ABI OnWalkPictures() {
    std::scoped_lock lock{g_pictures_mutex};
    g_walk_pictures();
}

// The function itself, as its entry reads relative to rip and can't be copied: every picture that
// isn't idle gets the mark to go.
void PS4_SYSV_ABI OnDropPictures() {
    std::scoped_lock lock{g_pictures_mutex};
    for (u32** picture = g_pictures->begin; picture != g_pictures->end; ++picture) {
        if ((*picture)[0] != 0) {
            (*picture)[1] |= 2;
        }
    }
}

void InstallPictures(VAddr module_base, Xbyak::CodeGenerator& c) {
    g_pictures = reinterpret_cast<const Pictures*>(module_base + PicturesAddress - Hooks::CodeBase);
    const void* add = nullptr;
    const void* walk = nullptr;
    if (Hooks::Replace(module_base, AddPicture, c, StubAreaSize,
                       reinterpret_cast<const void*>(&OnAddPicture),
                       &add) != Hooks::Result::Hooked ||
        Hooks::Replace(module_base, WalkPictures, c, StubAreaSize,
                       reinterpret_cast<const void*>(&OnWalkPictures),
                       &walk) != Hooks::Result::Hooked ||
        Hooks::Replace(module_base, DropPictures, c, StubAreaSize,
                       reinterpret_cast<const void*>(&OnDropPictures)) != Hooks::Result::Hooked) {
        LOG_ERROR(Render_Vulkan, "GRRport: the menu pictures are not the expected code");
    }
    g_add_picture = reinterpret_cast<AddPictureFunction>(const_cast<void*>(add));
    g_walk_pictures = reinterpret_cast<WalkPicturesFunction>(const_cast<void*>(walk));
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
        InstallPictures(module_base, c);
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
