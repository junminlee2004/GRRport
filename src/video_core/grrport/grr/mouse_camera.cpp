// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>

#include <xbyak/xbyak.h>

#include "common/logging/log.h"
#include "input/mouse_look.h"
#include "video_core/grrport/grr/mouse_camera.h"
#include "video_core/grrport/hooks.h"

namespace GrrPort::Grr::MouseCamera {

namespace {

// FUN_00498b90(camera r13, ...) turns the camera on foot. It smooths the stick into two speeds, up
// and to the side (camera + 0x220, + 0x224), and here keeps copies of them (xmm5 to rbp - 0x40,
// xmm3 to rbp - 0x64), by which it turns the camera in this frame: speed * TurnRate degrees a
// second. The game's own limits for looking up and down come after it. No other code jumps past
// the first of the two instructions, and the next call drops every register the stub changes.
constexpr Hooks::Entry TurnSpeeds{
    0x498fef, 10, {0xc5, 0xfa, 0x11, 0x6d, 0xc0, 0xc5, 0xfa, 0x11, 0x5d, 0x9c}};
constexpr u64 SideSpeed = 0x224;

constexpr u64 TurnRate = 0x22d58e4;
constexpr u64 FrameSeconds = 0x19e8434;

// FUN_0048c1a0 gives the cameras the stick, right and down positive: only while the low 5 bits of
// both locks are 0, and turned around by the player's two camera options.
constexpr u64 StickLocks = 0x22d53b0 + 0x3f0;
constexpr u64 InvertUp = 0x22d51b0;
constexpr u64 InvertSide = 0x22d51b1;
// The player's camera speed, 1 by default.
constexpr u64 Sensitivity = 0x22d51b8;

// The cameras that read the stick themselves: of a gravity shift, of the first-person view, of the
// special attack and of a slide.
constexpr std::array StickCameras{Hooks::Entry{0x492900, 6, Hooks::FramePrologue},
                                  Hooks::Entry{0x48dff0, 6, Hooks::FramePrologue},
                                  Hooks::Entry{0x4a14c0, 6, Hooks::FramePrologue},
                                  Hooks::Entry{0x49f4e0, 6, Hooks::FramePrologue}};

constexpr float DegreesPerCount = 0.023f;
// The game checks its limits before it turns: a flick must not go far past them in one frame.
constexpr float MaxDegreesUp = 5.0f;

VAddr g_base = 0;

template <typename T>
T Read(u64 address) {
    return *reinterpret_cast<const T*>(g_base + address - Hooks::CodeBase);
}

void PS4_SYSV_ABI OnTurn(float* up, float* side, u64 camera) {
    const auto [dx, dy] = Input::MouseLook::Take();
    const float frame_degrees = Read<float>(TurnRate) * Read<float>(FrameSeconds);
    // While the game holds this camera still, the mouse moves the stick for whatever else reads it.
    if (!(frame_degrees > 0.0f) ||
        ((Read<u8>(StickLocks) | Read<u8>(StickLocks + 4)) & 0x1f) != 0) {
        Input::MouseLook::LeaveToStick();
        return;
    }
    if (dx == 0.0f && dy == 0.0f) {
        return;
    }
    const float scale = DegreesPerCount * Read<float>(Sensitivity);
    const float degrees_side = dx * scale * (Read<u8>(InvertSide) != 0 ? -1.0f : 1.0f);
    const float degrees_up = std::clamp(dy * scale * (Read<u8>(InvertUp) != 0 ? -1.0f : 1.0f),
                                        -MaxDegreesUp, MaxDegreesUp);
    *side += degrees_side / frame_degrees;
    *up += degrees_up / frame_degrees;
    // The game's own turns of the camera wait while the stick's speed is not 0.
    float& stick = *reinterpret_cast<float*>(camera + SideSpeed);
    if (stick == 0.0f) {
        stick = 1e-6f;
    }
}

void PS4_SYSV_ABI OnStickCamera(u32, const Hooks::Registers*, u64) {
    Input::MouseLook::LeaveToStick();
}

} // namespace

void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    using namespace Xbyak::util;
    g_base = module_base;
    constexpr size_t StubBytes = 256;
    if (capacity - c.getSize() < (StickCameras.size() + 1) * StubBytes) {
        LOG_ERROR(Render_Vulkan, "GRRport: no room for the mouse's camera");
        return;
    }
    // Without these the mouse would not reach their cameras, so it stays on the stick for all.
    for (const Hooks::Entry& entry : StickCameras) {
        const Hooks::Result result =
            Hooks::ObserveEntry(module_base, entry, c, capacity, &OnStickCamera, 0);
        if (result != Hooks::Result::Hooked && result != Hooks::Result::Chained) {
            LOG_ERROR(Render_Vulkan, "GRRport: a camera is not the expected code: {:#x}",
                      entry.address);
            return;
        }
    }
    const u8* const stub = c.getCurr();
    c.vmovss(ptr[rbp - 0x40], xmm5);
    c.vmovss(ptr[rbp - 0x64], xmm3);
    c.lea(rdi, ptr[rbp - 0x40]);
    c.lea(rsi, ptr[rbp - 0x64]);
    c.mov(rdx, r13);
    c.mov(rax, reinterpret_cast<u64>(&OnTurn));
    c.call(rax);
    c.jmp(reinterpret_cast<const void*>(module_base + TurnSpeeds.address + TurnSpeeds.size -
                                        Hooks::CodeBase),
          Xbyak::CodeGenerator::T_NEAR);
    if (Hooks::Replace(module_base, TurnSpeeds, c, capacity, stub) != Hooks::Result::Hooked) {
        LOG_ERROR(Render_Vulkan, "GRRport: the camera's turn is not the expected code");
    }
}

} // namespace GrrPort::Grr::MouseCamera
