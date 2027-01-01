// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cmath>

#include "common/logging/log.h"
#include "core/recompiled/recompiled.h"
#include "graphics/grrport/grr/field_of_view.h"
#include "graphics/grrport/grr/sun_range.h"
#include "graphics/grrport/hooks.h"

namespace GrrPort::Grr::SunRange {

namespace {

// FUN_0043cad0(near, far, range, bias, shadow, mode, camera, light) sets a frame's shadow maps up.
// They begin range metres before the view's corner nearest to the light, which moves as the camera
// turns. For the player's cameras OnSetUp holds that start where the farthest such corner puts it.
constexpr Hooks::Entry SetUp{0x43cad0, 6, Hooks::FramePrologue};
constexpr u32 Cascades = 2;

using Vector = std::array<float, 4>;

struct Camera {
    std::array<u8, 0x140> before;
    Vector up;
    Vector forward;
    // Of the view's height, and its width over its height.
    float field_of_view;
    float aspect;
};
static_assert(offsetof(Camera, field_of_view) == 0x160);

using SetUpFunction = void PS4_SYSV_ABI (*)(float near_by, float far_off, float range, float bias,
                                            void* shadow, u32 mode, const Camera* camera,
                                            const Vector* light);
SetUpFunction g_set_up{};

float Dot(const Vector& a, const Vector& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

Vector Cross(const Vector& a, const Vector& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

// How much farther than its corner that is nearest to the light the view can reach towards it when
// the camera turns. The light's direction is the way it goes.
float TurnsReach(const Camera& camera, const Vector& light, float near_by, float far_off) {
    const float high = std::tan(camera.field_of_view * 0.5f);
    const float wide = high * camera.aspect;
    // Its up may lean along forward: right is of its length across it.
    const Vector right = Cross(camera.forward, camera.up);
    const Vector up = Cross(right, camera.forward);
    const float length = std::max(std::sqrt(Dot(right, right)), 1e-6f);
    const float corner =
        Dot(camera.forward, light) -
        (high * std::abs(Dot(up, light)) + wide * std::abs(Dot(right, light))) / length;
    const float farthest = std::sqrt(1.0f + high * high + wide * wide) * far_off;
    return std::max(0.0f, farthest + std::min(near_by * corner, far_off * corner));
}

void PS4_SYSV_ABI OnSetUp(float near_by, float far_off, float range, float bias, void* shadow,
                          u32 mode, const Camera* camera, const Vector* light) {
    if (mode == Cascades) {
        range += FieldOfView::PlayersShare() * TurnsReach(*camera, *light, near_by, far_off);
    }
    Core::Recompiled::Call(g_set_up, near_by, far_off, range, bias, shadow, mode, camera, light);
}

} // namespace

void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    const void* original = nullptr;
    if (Hooks::Replace(module_base, SetUp, c, capacity, reinterpret_cast<const void*>(&OnSetUp),
                       &original) != Hooks::Result::Hooked) {
        LOG_ERROR(Render_Vulkan, "GRRport: the shadow maps' setup is not the expected code");
        return;
    }
    g_set_up = reinterpret_cast<SetUpFunction>(const_cast<void*>(original));
}

} // namespace GrrPort::Grr::SunRange
