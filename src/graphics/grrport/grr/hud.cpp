// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <atomic>
#include <cstring>

#include "common/logging/log.h"
#include "core/game_check/game_patches.h"
#include "core/recompiled/recompiled.h"
#include "graphics/grrport/grr/hud.h"
#include "graphics/grrport/hooks.h"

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
    if (!Shown(Part::Crosshair) && Load<u8>(object + 0x11) != 0 && models != 0) {
        const u64 ring = Load<u64>(models + ListRing);
        for (u64 node = Load<u64>(ring); node != ring; node = Load<u64>(node)) {
            const u64 model = Load<u64>(node + NodeModel);
            if (Load<s32>(model) != ScoreKind) {
                *reinterpret_cast<u8*>(model + ModelShown) = 0;
            }
        }
    }
    Core::Recompiled::Call(g_draw_crosshair, object);
}

DrawFunction g_draw_meter = nullptr;
DrawFunction g_draw_bar = nullptr;
std::array<std::atomic<bool>, PartNames.size()> g_shown{true, true, true};

void PS4_SYSV_ABI OnDrawMeter(u64 object) {
    if (Shown(Part::GravityMeter)) {
        Core::Recompiled::Call(g_draw_meter, object);
    }
}

void PS4_SYSV_ABI OnDrawBar(u64 object) {
    if (Shown(Part::HealthBar)) {
        Core::Recompiled::Call(g_draw_bar, object);
    }
}

} // namespace

bool Shown(Part part) {
    return g_shown[static_cast<size_t>(part)].load(std::memory_order_relaxed);
}

void Show(Part part, bool shown) {
    g_shown[static_cast<size_t>(part)].store(shown, std::memory_order_relaxed);
}

void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    struct Hook {
        Part part;
        Hooks::Entry entry;
        DrawFunction target;
        DrawFunction& original;
    };
    for (const Hook& hook :
         {Hook{Part::GravityMeter, GravityMeter, &OnDrawMeter, g_draw_meter},
          Hook{Part::HealthBar, HealthBar, &OnDrawBar, g_draw_bar},
          Hook{Part::Crosshair, Crosshair, &OnDrawCrosshair, g_draw_crosshair}}) {
        // The switches are entries without bytes in the patch file, on there.
        Show(hook.part, GamePatches::IsEnabled(Name(hook.part), "", true));
        const void* original = nullptr;
        if (Hooks::Replace(module_base, hook.entry, c, capacity,
                           reinterpret_cast<const void*>(hook.target),
                           &original) != Hooks::Result::Hooked) {
            LOG_ERROR(Render_Vulkan, "GRRport: {} is not drawn by the expected code",
                      Name(hook.part));
            continue;
        }
        hook.original = reinterpret_cast<DrawFunction>(const_cast<void*>(original));
    }
}

} // namespace GrrPort::Grr::Hud
