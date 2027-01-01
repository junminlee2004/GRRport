// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>
#include <utility>

#include "common/logging/log.h"
#include "common/singleton.h"
#include "core/recompiled/recompiled.h"
#include "graphics/grrport/grr/tilt.h"
#include "graphics/grrport/hooks.h"
#include "graphics/grrport/settings.h"
#include "input/controller.h"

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

// void FUN_004a9e70(f32 share, character) steers a slide by the left stick, the point that the
// character has at SlideStick: x right, -1 to 1. A slide that aims takes no stick.
constexpr Hooks::Entry SteerSlide{0x4a9e70, 6, Hooks::FramePrologue};
constexpr u64 SlideStick = 0x18;
constexpr u64 SlideAims = 0x33a9;
// void FUN_0049f4e0(camera, view) is the slide's camera, which the same stick turns to the side.
// The character is in the player.
constexpr Hooks::Entry SlideCamera{0x49f4e0, 6, Hooks::FramePrologue};
constexpr u64 Player = 0x22d5288;
constexpr u64 PlayerCharacter = 0x1690;
// The game's Motion Sensitivity, 1 by default.
constexpr u64 MotionSensitivity = 0x22d51bc;
// The lean that steers as far as the stick goes, and the one up to which a pad counts as level.
constexpr float Degree = std::numbers::pi_v<float> / 180.0f;
constexpr float FullLean = 30.0f * Degree;
constexpr float LevelLean = 3.0f * Degree;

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
using SteerSlideFunction = void PS4_SYSV_ABI (*)(float share, u64 character);
using SlideCameraFunction = void PS4_SYSV_ABI (*)(u64 camera, u64 view);
using PadStateFunction = u64 PS4_SYSV_ABI (*)(u64 pad, u32 user);

VAddr g_base = 0;
ComicUpdateFunction g_comic_update = nullptr;
MapTurnFunction g_map_turn = nullptr;
SteerSlideFunction g_steer_slide = nullptr;
SlideCameraFunction g_slide_camera = nullptr;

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
    return Load<Stick>(Core::Recompiled::Call(state, pad, 0) + StateRightStick);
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
    return Core::Recompiled::Call(g_comic_update, comic, input);
}

Vector3 PS4_SYSV_ABI OnMapTurn() {
    const Stick stick = EasedStick();
    Vector3 turn = Core::Recompiled::Call(g_map_turn);
    turn.x = std::clamp(turn.x + stick.y * MaxMapAngle, -MaxMapAngle, MaxMapAngle);
    turn.y = std::clamp(turn.y - stick.x * MaxMapAngle, -MaxMapAngle, MaxMapAngle);
    return turn;
}

// Runs a part of the slide with the pad's lean in the stick, which is then back as it was for the
// others that read it.
template <typename Function>
void WithLean(u64 character, const Function& run) {
    if (!Settings::Get().game.slide_motion || Load<u8>(character + SlideAims) != 0) {
        return run();
    }
    const float lean = (*Common::Singleton<Input::GameControllers>::Instance())[0]->Lean();
    const float past_level = std::max(std::abs(lean) - LevelLean, 0.0f) / (FullLean - LevelLean);
    const float sensitivity = Load<float>(g_base + MotionSensitivity - Hooks::CodeBase);
    float& stick = *reinterpret_cast<float*>(Load<u64>(character + SlideStick));
    const float before = std::exchange(
        stick, std::clamp(stick - std::copysign(past_level * sensitivity, lean), -1.0f, 1.0f));
    run();
    stick = before;
}

void PS4_SYSV_ABI OnSteerSlide(float share, u64 character) {
    WithLean(character, [&] { Core::Recompiled::Call(g_steer_slide, share, character); });
}

void PS4_SYSV_ABI OnSlideCamera(u64 camera, u64 view) {
    WithLean(Load<u64>(g_base + Player - Hooks::CodeBase) + PlayerCharacter,
             [&] { Core::Recompiled::Call(g_slide_camera, camera, view); });
}

} // namespace

void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    g_base = module_base;
    const void* original = nullptr;
    if (Hooks::Replace(module_base, SteerSlide, c, capacity,
                       reinterpret_cast<const void*>(&OnSteerSlide),
                       &original) == Hooks::Result::Hooked) {
        g_steer_slide = reinterpret_cast<SteerSlideFunction>(const_cast<void*>(original));
    } else {
        LOG_ERROR(Render_Vulkan, "GRRport: the gravity slide's steering is not the expected code");
    }
    if (Hooks::Replace(module_base, SlideCamera, c, capacity,
                       reinterpret_cast<const void*>(&OnSlideCamera),
                       &original) == Hooks::Result::Hooked) {
        g_slide_camera = reinterpret_cast<SlideCameraFunction>(const_cast<void*>(original));
    } else {
        LOG_ERROR(Render_Vulkan, "GRRport: the gravity slide's camera is not the expected code");
    }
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
