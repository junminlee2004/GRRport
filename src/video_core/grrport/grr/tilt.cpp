// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cmath>
#include <cstring>

#include "common/logging/log.h"
#include "common/singleton.h"
#include "input/controller.h"
#include "video_core/grrport/grr/tilt.h"
#include "video_core/grrport/hooks.h"

namespace GrrPort::Grr::Tilt {

namespace {

// s32 FUN_005a8e00(comic, input) updates a comic. The quaternion at input + 0x10 turns the page:
// the pad's turn since the page came up, or all zeros for none. FUN_005a7fc0 makes it of the pad's
// angles, each within MaxComicAngle: X of the pad's X, and Y of its Z with the sign changed.
constexpr Hooks::Entry ComicUpdate{0x5a8e00, 7, {0x55, 0x48, 0x89, 0xe5, 0x48, 0x8b, 0x3f}};
constexpr u64 ComicTurn = 0x10;
constexpr float MaxComicAngle = 0.125f;

// Vector3 FUN_00636340() is the map's turn in a frame: the pad's X and Z angles, each within
// MaxMapAngle, and its Y with the sign changed.
constexpr Hooks::Entry MapTurn{0x636340, 8, {0x55, 0x48, 0x89, 0xe5, 0x48, 0x83, 0xec, 0x30}};
constexpr float MaxMapAngle = 0.1f;

// FUN_0040f490 gets the buttons and sticks of the pad from its vtable + 0x28; the right stick is
// there at + 0x74, x right and y up, each -1 to 1.
constexpr u64 Pad = 0x22a72c8;
constexpr u64 PadState = 0x28;
constexpr u64 StateRightStick = 0x74;
// The seconds of a frame.
constexpr u64 FrameTime = 0x19e8434;

struct Quaternion {
    float x;
    float y;
    float z;
    float w;
};

struct Vector3 {
    float x;
    float y;
    float z;
};

struct Stick {
    float x;
    float y;
};

using ComicUpdateFunction = s32 PS4_SYSV_ABI (*)(u64 comic, u64 input);
using MapTurnFunction = Vector3 PS4_SYSV_ABI (*)();
using PadStateFunction = u64 PS4_SYSV_ABI (*)(u64 pad, u32 user);

VAddr g_base = 0;
ComicUpdateFunction g_comic_update = nullptr;
MapTurnFunction g_map_turn = nullptr;

template <typename T>
T Load(u64 address) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
    return value;
}

Stick RightStick() {
    const u64 pad = Load<u64>(g_base + Pad - Hooks::CodeBase);
    if (pad == 0 || (*Common::Singleton<Input::GameControllers>::Instance())[0]->HasGyro()) {
        return {};
    }
    const auto state = reinterpret_cast<PadStateFunction>(Load<u64>(Load<u64>(pad) + PadState));
    return Load<Stick>(state(pad, 0) + StateRightStick);
}

// The right stick, eased as the game eases a page back from the pad's turn, for the mouse and
// keys move it at once. Only the game's thread calls this.
Stick EasedStick() {
    static Stick eased{};
    const Stick stick = RightStick();
    const float left = std::pow(0.8f, Load<float>(g_base + FrameTime - Hooks::CodeBase) * 30.0f);
    eased.x = stick.x + (eased.x - stick.x) * left;
    eased.y = stick.y + (eased.y - stick.y) * left;
    return eased;
}

// Up raises the pad's top (X) and right lowers its right side (-Z).
s32 PS4_SYSV_ABI OnComicUpdate(u64 comic, u64 input) {
    const Stick stick = EasedStick();
    const auto pad = Load<Quaternion>(input + ComicTurn);
    if (pad.x != 0.0f || pad.y != 0.0f || pad.z != 0.0f || pad.w != 0.0f) {
        const float most = std::sin(MaxComicAngle / 2.0f);
        const float x = stick.y * most;
        const float y = stick.x * most;
        const float w = std::sqrt(1.0f - x * x - y * y);
        const Quaternion turn{
            w * pad.x + x * pad.w + y * pad.z,
            w * pad.y - x * pad.z + y * pad.w,
            w * pad.z + x * pad.y - y * pad.x,
            w * pad.w - x * pad.x - y * pad.y,
        };
        std::memcpy(reinterpret_cast<void*>(input + ComicTurn), &turn, sizeof(turn));
    }
    return g_comic_update(comic, input);
}

Vector3 PS4_SYSV_ABI OnMapTurn() {
    const Stick stick = EasedStick();
    Vector3 turn = g_map_turn();
    turn.x = std::clamp(turn.x + stick.y * MaxMapAngle, -MaxMapAngle, MaxMapAngle);
    turn.y = std::clamp(turn.y - stick.x * MaxMapAngle, -MaxMapAngle, MaxMapAngle);
    return turn;
}

} // namespace

void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    g_base = module_base;
    const void* original = nullptr;
    if (Hooks::Replace(module_base, ComicUpdate, c, capacity,
                       reinterpret_cast<const void*>(&OnComicUpdate),
                       &original) != Hooks::Result::Hooked) {
        LOG_ERROR(Render_Vulkan, "GRRport: the comics' tilt is not the expected code");
        return;
    }
    g_comic_update = reinterpret_cast<ComicUpdateFunction>(const_cast<void*>(original));
    if (Hooks::Replace(module_base, MapTurn, c, capacity, reinterpret_cast<const void*>(&OnMapTurn),
                       &original) != Hooks::Result::Hooked) {
        LOG_ERROR(Render_Vulkan, "GRRport: the map's tilt is not the expected code");
        return;
    }
    g_map_turn = reinterpret_cast<MapTurnFunction>(const_cast<void*>(original));
}

} // namespace GrrPort::Grr::Tilt
