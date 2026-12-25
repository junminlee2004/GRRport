// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include "common/logging/log.h"
#include "video_core/grrport/grr/shake.h"
#include "video_core/grrport/hooks.h"
#include "video_core/grrport/settings.h"

namespace GrrPort::Grr::Shake {

namespace {

// FUN_00542e10(duration, amplitude, frequency, rumble, shaker, slot) starts every shake of the
// camera shaker, also the scripts'. The shaker's step (FUN_00543350) turns and moves the camera in
// proportion to the amplitude; the pad's rumble goes by its own argument.
constexpr Hooks::Entry Start{0x542e10, 5, {0x55, 0x48, 0x89, 0xe5, 0x53}};
using StartFunction = void PS4_SYSV_ABI (*)(float duration, float amplitude, float frequency,
                                            float rumble, void* shaker, s32 slot);
StartFunction g_start{};

void PS4_SYSV_ABI OnStart(float duration, float amplitude, float frequency, float rumble,
                          void* shaker, s32 slot) {
    const float share = static_cast<float>(Settings::LiveGraphics().screen_shake) / 100.0f;
    g_start(duration, amplitude * share, frequency, rumble, shaker, slot);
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
}

} // namespace GrrPort::Grr::Shake
