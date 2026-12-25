// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <cstring>

#include "common/logging/log.h"
#include "core/game_check/game_patches.h"
#include "video_core/grrport/grr/hud.h"
#include "video_core/grrport/hooks.h"

namespace GrrPort::Grr::Hud {

namespace {

// The drawing functions of the HUD objects, slot 7 of their virtual tables.
constexpr Hooks::Entry GravityMeter{0x1296aa0, 6, Hooks::FramePrologue};
constexpr Hooks::Entry HealthBar{0x1299de0, 6, Hooks::FramePrologue};
constexpr Hooks::Entry Crosshair{0x1291ba0, 6, Hooks::FramePrologue};

// The crosshair's object also draws the challenges' scores. It keeps its models in a list at
// + 0x38: a ring of nodes from the list's + 8, each with its model at + 0x10. A model has its kind
// at 0, and at + 0x18 whether it shows, which the update sets anew.
constexpr u64 CrosshairModels = 0x38;
constexpr u64 ListRing = 0x8;
constexpr u64 NodeModel = 0x10;
constexpr u64 ModelShown = 0x18;
constexpr s32 ScoreKind = 3;

using DrawFunction = void PS4_SYSV_ABI (*)(u64 object);

DrawFunction g_draw_crosshair = nullptr;

template <typename T>
T Load(u64 address) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
    return value;
}

void PS4_SYSV_ABI OnDrawCrosshair(u64 object) {
    const u64 models = Load<u64>(object + CrosshairModels);
    // The object has no list until its models are asked for; the game looks at this flag first.
    if (Load<u8>(object + 0x11) != 0 && models != 0) {
        const u64 ring = Load<u64>(models + ListRing);
        for (u64 node = Load<u64>(ring); node != ring; node = Load<u64>(node)) {
            const u64 model = Load<u64>(node + NodeModel);
            if (Load<s32>(model) != ScoreKind) {
                *reinterpret_cast<u8*>(model + ModelShown) = 0;
            }
        }
    }
    g_draw_crosshair(object);
}

// The switches are entries without bytes in the patch file, on there: on shows the part.
bool Hidden(const char* name) {
    return !GamePatches::IsEnabled(name, "", true);
}

void Check(Hooks::Result result, const char* name) {
    if (result != Hooks::Result::Hooked) {
        LOG_ERROR(Render_Vulkan, "GRRport: the {} drawing is not the expected code", name);
    }
}

} // namespace

void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    if (Hidden("HUD Gravity Meter")) {
        Check(Hooks::Return(module_base, GravityMeter), "gravity meter's");
    }
    if (Hidden("HUD Health Bar")) {
        Check(Hooks::Return(module_base, HealthBar), "health bar's");
    }
    if (Hidden("HUD Crosshair")) {
        const void* original = nullptr;
        const Hooks::Result result =
            Hooks::Replace(module_base, Crosshair, c, capacity,
                           reinterpret_cast<const void*>(&OnDrawCrosshair), &original);
        g_draw_crosshair = reinterpret_cast<DrawFunction>(const_cast<void*>(original));
        Check(result, "crosshair's");
    }
}

} // namespace GrrPort::Grr::Hud
