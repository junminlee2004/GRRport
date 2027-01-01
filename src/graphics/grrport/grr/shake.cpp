// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>

#include "common/logging/log.h"
#include "core/recompiled/recompiled.h"
#include "graphics/grrport/grr/shake.h"
#include "graphics/grrport/hooks.h"
#include "graphics/grrport/settings.h"

namespace GrrPort::Grr::Shake {

namespace {

// FUN_00542e10(duration, amplitude, frequency, rumble, shaker, slot) starts every shake of the
// camera shaker, also the scripts'. The shaker's step (FUN_00543350) turns and moves the camera in
// proportion to the amplitude; the pad's rumble goes by its own argument.
constexpr Hooks::Entry Start{0x542e10, 5, {0x55, 0x48, 0x89, 0xe5, 0x53}};
using StartFunction = void PS4_SYSV_ABI (*)(float duration, float amplitude, float frequency,
                                            float rumble, void* shaker, s32 slot);
StartFunction g_start{};

// The cameras that shake by Kat's speed, without the shaker: hers, which shakes as she falls, the
// slide's and that of the way to a target. Each scales its shake by a strength in the cameras'
// manager.
constexpr std::array SpeedCameras{
    Hooks::Entry{0x4938a0, 6, Hooks::FramePrologue},
    Hooks::Entry{0x49f4e0, 6, Hooks::FramePrologue},
    Hooks::Entry{0x4a2670, 6, Hooks::FramePrologue},
};
constexpr u64 SpeedStrength = 0x22d53b0 + 0x40;
float* g_strength{};
// The game's own, while one of the cameras runs.
float g_own_strength{};

float Share() {
    return static_cast<float>(Settings::LiveGraphics().screen_shake) / 100.0f;
}

void PS4_SYSV_ABI OnSpeedCamera(u32, const Hooks::Registers*, u64) {
    g_own_strength = *g_strength;
    *g_strength *= Share();
}

void PS4_SYSV_ABI OnSpeedCameraEnd(u32, const Hooks::Arguments*, u64) {
    *g_strength = g_own_strength;
}

void PS4_SYSV_ABI OnStart(float duration, float amplitude, float frequency, float rumble,
                          void* shaker, s32 slot) {
    Core::Recompiled::Call(g_start, duration, amplitude * Share(), frequency, rumble, shaker, slot);
}

} // namespace

void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    const void* original = nullptr;
    if (Hooks::Replace(module_base, Start, c, capacity, reinterpret_cast<const void*>(&OnStart),
                       &original) != Hooks::Result::Hooked) {
        LOG_ERROR(Render_Vulkan, "GRRport: the camera's shake is not the expected code");
        return;
    }
    g_start = reinterpret_cast<StartFunction>(const_cast<void*>(original));
    g_strength = reinterpret_cast<float*>(module_base + SpeedStrength - Hooks::CodeBase);
    const auto hooked = [](Hooks::Result result) {
        return result == Hooks::Result::Hooked || result == Hooks::Result::Chained;
    };
    for (const Hooks::Entry& camera : SpeedCameras) {
        // The end first, as it does no harm without the start.
        if (!hooked(Hooks::ObserveReturn(module_base, camera, c, capacity, &OnSpeedCameraEnd, 0)) ||
            !hooked(Hooks::ObserveEntry(module_base, camera, c, capacity, &OnSpeedCamera, 0))) {
            LOG_ERROR(Render_Vulkan, "GRRport: the camera's shake by speed is not as expected");
        }
    }
}

} // namespace GrrPort::Grr::Shake
