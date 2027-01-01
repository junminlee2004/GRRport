// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <numbers>

#include "common/logging/log.h"
#include "core/recompiled/recompiled.h"
#include "graphics/grrport/grr/field_of_view.h"
#include "graphics/grrport/hooks.h"
#include "graphics/grrport/settings.h"

namespace GrrPort::Grr::FieldOfView {

namespace {

// FUN_00543350(shaker, camera) shakes the scene's camera. FUN_005460f0 alone calls it, right after
// FUN_00544840 wrote the camera from the manager's current one, so each frame's field of view is
// the game's own here. The manager keeps its own copy for the next blend.
constexpr Hooks::Entry Shake{0x543350, 6, Hooks::FramePrologue};
constexpr u64 ShakerManager = 0x10;
constexpr u64 CameraFieldOfView = 8;

// The manager's current camera, the ease from the last one to it, and the ease's length and time
// left. FUN_00544840 eases by the square of the time passed, or by a cosine.
constexpr u64 ManagerCamera = 0x10;
constexpr u64 ManagerEase = 0x2c0;
constexpr u64 ManagerEaseTime = 0x2c4;
constexpr u64 ManagerEaseLeft = 0x2c8;
constexpr u32 EaseSquare = 1;

// The names of the player's cameras (FUN_0048bcf0), 0 until the first of them starts. The others
// are those of events, attacks and maps, which the game frames itself.
constexpr u64 PlayerCameras = 0x22d5380;

using ShakeFunction = void PS4_SYSV_ABI (*)(u8* shaker, u8* camera);
ShakeFunction g_shake{};
const u8* g_player_cameras{};

// What the setting makes of the field of view, and PlayersShare.
struct View {
    float scale{1.0f};
    float players{};
};

// Of the camera at hand, of the one eased from, and of the last frame. The game's update thread's.
u32 g_camera{};
View g_from;
View g_view;
std::atomic<float> g_players_share{};
// By a frame's number, for more frames than the game has under way.
std::array<std::atomic<float>, 4> g_kept_shares{};

template <typename T>
T Read(const u8* at) {
    T value;
    std::memcpy(&value, at, sizeof(value));
    return value;
}

View ViewOf(const u8* manager) {
    const u32 camera = Read<u32>(manager + ManagerCamera);
    if (camera != g_camera) {
        g_camera = camera;
        g_from = g_view;
    }
    const auto players = Read<std::array<u32, 5>>(g_player_cameras);
    const View to =
        camera != 0 && std::ranges::contains(players, camera)
            ? View{static_cast<float>(Settings::LiveGraphics().field_of_view) / 100.0f, 1.0f}
            : View{};
    const u32 time = Read<u32>(manager + ManagerEaseTime);
    const u32 left = std::min(Read<u32>(manager + ManagerEaseLeft), time);
    if (left == 0) {
        g_from = to;
        return to;
    }
    const float passed = 1.0f - static_cast<float>(left) / static_cast<float>(time);
    const float share = Read<u32>(manager + ManagerEase) == EaseSquare
                            ? passed * passed
                            : (1.0f - std::cos(passed * std::numbers::pi_v<float>)) * 0.5f;
    return {std::lerp(g_from.scale, to.scale, share), std::lerp(g_from.players, to.players, share)};
}

void PS4_SYSV_ABI OnShake(u8* shaker, u8* camera) {
    Core::Recompiled::Call(g_shake, shaker, camera);
    g_view = ViewOf(Read<const u8*>(shaker + ShakerManager));
    g_players_share = g_view.players;
    const float field_of_view = Read<float>(camera + CameraFieldOfView) * g_view.scale;
    std::memcpy(camera + CameraFieldOfView, &field_of_view, sizeof(field_of_view));
}

} // namespace

float PlayersShare() {
    return g_players_share;
}

void KeepShare(u32 frame) {
    g_kept_shares[frame % g_kept_shares.size()] = PlayersShare();
}

float KeptShare(u32 frame) {
    return g_kept_shares[frame % g_kept_shares.size()];
}

void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    g_player_cameras = reinterpret_cast<const u8*>(module_base + PlayerCameras - Hooks::CodeBase);
    const void* original = nullptr;
    if (Hooks::Replace(module_base, Shake, c, capacity, reinterpret_cast<const void*>(&OnShake),
                       &original) != Hooks::Result::Hooked) {
        LOG_ERROR(Render_Vulkan, "GRRport: the camera's update is not the expected code");
        return;
    }
    g_shake = reinterpret_cast<ShakeFunction>(const_cast<void*>(original));
}

} // namespace GrrPort::Grr::FieldOfView
