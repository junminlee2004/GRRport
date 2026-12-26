// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <numbers>
#include <optional>

#include <xbyak/xbyak.h>

#include "common/logging/log.h"
#include "core/port_settings.h"
#include "graphics/grrport/grr/mouse_camera.h"
#include "graphics/grrport/hooks.h"
#include "input/mouse_look.h"

namespace GrrPort::Grr::MouseCamera {

namespace {

// FUN_00498b90(camera r13, ...) turns the camera on foot. It smooths the stick into two speeds, up
// and to the side (camera + 0x220, + 0x224), and here keeps copies of them (xmm5 to rbp - 0x40,
// xmm3 to rbp - 0x64), by which it turns the camera in this frame: speed * TurnRate degrees a
// second, less up and down in a narrow view. The game's own limits for looking up and down come
// after it. No other code jumps past the first of the two instructions, and the next call drops
// every register the stub changes.
constexpr Hooks::Entry TurnSpeeds{
    0x498fef, 10, {0xc5, 0xfa, 0x11, 0x6d, 0xc0, 0xc5, 0xfa, 0x11, 0x5d, 0x9c}};
constexpr u64 SideSpeed = 0x224;

// FUN_00499c00(camera) then puts the eye behind Kat by the turned orientation. So that stairs do
// not shake the view, it takes the eye's step from its last place along the view's up axis over a
// fifth of a second (FUN_0049d610), by which a turn up or down would trail the mouse.
constexpr Hooks::Entry FootEye{0x499c00, 5, {0x55, 0x48, 0x89, 0xe5, 0x53}};
constexpr u64 FootOrientation = 0x1e0;
constexpr u64 FootLastEye = 0x40;
constexpr u64 FootDistance = 0x368;
// How far down (below 0) and up it may look, which scripts change.
constexpr u64 FootLowest = 0x218;
constexpr u64 FootHighest = 0x21c;

// The game's own field of view, in radians. Below FullTurnView it turns the camera on foot less up
// and down but not to the side, which the mouse's part makes up for.
constexpr u64 FieldOfView = 0x22d53b0 + 0x158;
constexpr float FullTurnView = std::numbers::pi_v<float> / 4.0f;

constexpr u64 TurnRate = 0x22d58e4;
constexpr u64 FrameSeconds = 0x19e8434;

// FUN_0048c1a0 gives the cameras the stick, right and down positive: only while the low 5 bits of
// both locks are 0, and turned around by the player's two camera options.
constexpr u64 StickLocks = 0x22d53b0 + 0x3f0;
constexpr u64 InvertUp = 0x22d51b0;
constexpr u64 InvertSide = 0x22d51b1;
// The player's camera speed, 1 by default.
constexpr u64 Sensitivity = 0x22d51b8;

// Whether the game turns its cameras the other way than the stick: 0 when it does.
constexpr u64 KeepSide = 0x22d58e0;
constexpr u64 KeepUp = 0x22d58e1;

// FUN_00492900(camera) turns the camera of a gravity shift, FUN_004a14c0(camera) that of the
// special attack: each multiplies its orientation, a quaternion, by a small turn about the camera's
// own axes, x for up and y for the side, and sets no limits. The mouse's turn goes there first.
constexpr Hooks::Entry ShiftCamera{0x492900, 6, Hooks::FramePrologue};
constexpr u64 ShiftOrientation = 0xb0;
// The times left of the game's own turns of that camera, which end when the stick moves.
constexpr u64 ShiftOwnTurns = 0x17c;
constexpr Hooks::Entry AttackCamera{0x4a14c0, 6, Hooks::FramePrologue};
constexpr u64 AttackOrientation = 0x50;
// vmulss xmm2, xmm2, [AttackTurnScale]: the stick's turn of this frame from the square of its tilt.
// Steps keeps that constant right for the frame rate, so it is read where it is.
constexpr Hooks::Entry AttackTurn{0x4a1676, 8, {0xc5, 0xea, 0x59, 0x15, 0x4e, 0xad, 0xf8, 0x00}};
constexpr u64 AttackTurnScale = 0x142c3cc;

// FUN_0048dff0(camera r14, ...) turns the first-person view by two speeds as the camera on foot,
// slower while the view is narrow. Here it stores half the frame's turn to the side, in radians;
// it reads the speed up (camera + 0x140) only later, for the turn and for its limits. Half of that
// speed goes on into the next frame, so the mouse's part must be gone when the function returns.
// Only xmm0 is still needed, the angle the next call takes.
constexpr Hooks::Entry ViewCamera{0x48dff0, 6, Hooks::FramePrologue};
constexpr Hooks::Entry ViewTurn{0x48eaa1, 8, {0xc5, 0xfa, 0x11, 0x85, 0xb0, 0xfe, 0xff, 0xff}};
constexpr u64 ViewSpeedUp = 0x140;
constexpr u64 ViewOrientation = 0xa0;
// The orientation shown. While the motion sensor may turn the view, it trails the other one.
constexpr u64 ViewShown = 0xc0;

// FUN_0049f4e0, the camera of a slide, tilts by how far the stick is held and comes back with it.
// It has no turn for the mouse to add to, so the mouse moves the stick.
constexpr Hooks::Entry SlideCamera{0x49f4e0, 6, Hooks::FramePrologue};
// vmovss xmm1, [rax + 0x3c8]: the stick up or down, of which it makes the tilt, 24 degrees at most.
constexpr Hooks::Entry SlideTilt{0x4a0095, 8, {0xc5, 0xfa, 0x10, 0x88, 0xc8, 0x03}};

// The stick in the cameras' manager, to the side and up.
constexpr u64 StickSide = 0x22d53b0 + 0x3c0;
constexpr u64 StickUp = 0x22d53b0 + 0x3c8;
// Too little to turn a camera. The game's own turns wait while the stick is not at 0.
constexpr float Touched = 1e-6f;

// FUN_00544840 blends the view from the pose at BlendStart to the active camera's while BlendLeft
// counts down, as after each change of camera (FUN_00544380): the direction goes from the one to
// the other, so a turn of the active camera alone shows only as the blend ends. The start pose
// takes the turn too. It holds the eye, the point looked at and the up vector.
constexpr u64 CameraManager = 0x22d60d0;
constexpr u64 ActiveCamera = 0x10;
constexpr u64 BlendEye = 0x120;
constexpr u64 BlendFocus = 0x130;
constexpr u64 BlendUp = 0x140;
constexpr u64 BlendLeft = 0x2c8;
// The names' hashes of the player's cameras, and which of them is on: another camera's blend is
// not the mouse's.
constexpr u64 PlayerCameras = 0x22d5380;
constexpr u32 PlayerCameraCount = 5;
constexpr u64 PlayerCamera = 0x22d53b0 + 0x3e0;
// A quaternion whose y axis is up for Kat, about which the camera on foot turns to the side.
constexpr u64 GroundFrame = 0x22d53b0 + 0x2b0;
// The camera on foot ignores the stick while this is not 0.
constexpr u64 FootHeld = 0x23c;
// The start pose stops this far from straight up or down, in radians from the horizon.
constexpr float MaxBlendPitch = 1.48f;

constexpr float DegreesPerCount = 0.023f;
constexpr float Radians = std::numbers::pi_v<float> / 180.0f;
// The widest limit up or down that the game's cameras take.
constexpr float MaxLimit = std::numbers::pi_v<float> / 2.0f;

VAddr g_base = 0;
// The first-person view's own speed up, while the mouse's is added to it.
std::optional<float> g_view_speed;
// The orientation on foot from which the mouse turns the camera in this frame.
std::optional<std::array<float, 4>> g_turned_from;

struct Degrees {
    float up;
    float side;
};

struct Vector {
    float x;
    float y;
    float z;
};

// The launcher's speeds. The first-person view turns as the camera on foot, and so does the special
// attack's by its own sensitivity.
Degrees g_foot{1.0f, 1.0f};
Degrees g_attack{1.0f, 1.0f};
Degrees g_shift{1.0f, 1.0f};

template <typename T>
T& At(u64 address) {
    return *reinterpret_cast<T*>(g_base + address - Hooks::CodeBase);
}

// The degrees a camera turns in this frame at speed 1.
float FrameDegrees() {
    return At<float>(TurnRate) * At<float>(FrameSeconds);
}

// The turn the mouse asks for since the last camera update, in the stick's directions. Nothing
// while the game holds its cameras still: the mouse then moves the stick for whatever else reads
// it.
std::optional<Degrees> TakeTurn(const Degrees& speeds) {
    const auto [dx, dy] = Input::MouseLook::Take();
    if (!(FrameDegrees() > 0.0f) || ((At<u8>(StickLocks) | At<u8>(StickLocks + 4)) & 0x1f) != 0) {
        Input::MouseLook::LeaveToStick();
        return std::nullopt;
    }
    const float scale = DegreesPerCount * At<float>(Sensitivity);
    return Degrees{dy * scale * speeds.up * (At<u8>(InvertUp) != 0 ? -1.0f : 1.0f),
                   dx * scale * speeds.side * (At<u8>(InvertSide) != 0 ? -1.0f : 1.0f)};
}

float Dot(const Vector& a, const Vector& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

Vector Cross(const Vector& a, const Vector& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

Vector Scaled(const Vector& v, float scale) {
    return {v.x * scale, v.y * scale, v.z * scale};
}

Vector Sum(const Vector& a, const Vector& b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}

// v turned about an axis of length 1.
Vector Turned(const Vector& v, const Vector& axis, float angle) {
    const float cosine = std::cos(angle);
    return Sum(Sum(Scaled(v, cosine), Scaled(Cross(axis, v), std::sin(angle))),
               Scaled(axis, Dot(axis, v) * (1.0f - cosine)));
}

// The z axis of an orientation, from the point looked at to the eye.
Vector Back(const std::array<float, 4>& orientation) {
    const auto& [x, y, z, w] = orientation;
    return {2.0f * (x * z + w * y), 2.0f * (y * z - w * x), 1.0f - 2.0f * (x * x + y * y)};
}

// The turn by b, then by a.
std::array<float, 4> Product(const std::array<float, 4>& a, const std::array<float, 4>& b) {
    return {a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1],
            a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
            a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3],
            a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
}

// The turn about an axis of length 1.
std::array<float, 4> About(const Vector& axis, float angle) {
    const Vector v = Scaled(axis, std::sin(angle / 2.0f));
    return {v.x, v.y, v.z, std::cos(angle / 2.0f)};
}

Vector GroundUp() {
    const auto& [x, y, z, w] = At<std::array<float, 4>>(GroundFrame);
    return {2.0f * (x * y - w * z), 1.0f - 2.0f * (x * x + z * z), 2.0f * (y * z + w * x)};
}

// The part of a turn down, in degrees, that ends within the game's limits. The game checks them
// only before it turns: 1 - cos(angle from the horizon) up to sin(limit / 2), with lowest below 0.
float LimitDown(float degrees, const std::array<float, 4>& orientation, float lowest,
                float highest) {
    const float now = std::asin(std::clamp(Dot(Back(orientation), GroundUp()), -1.0f, 1.0f));
    const float down = std::acos(1.0f + std::sin(std::clamp(lowest, -MaxLimit, 0.0f) / 2.0f));
    const float up = std::acos(1.0f - std::sin(std::clamp(highest, 0.0f, MaxLimit) / 2.0f));
    return std::clamp(degrees, std::min(-up - now, 0.0f) / Radians,
                      std::max(down - now, 0.0f) / Radians);
}

// Turns the pose a blend starts from by yaw about ground_up, or without one about its own up
// vector, and by pitch about its own right, both in radians, around the point it looks at.
void TurnBlendStart(const std::optional<Vector>& ground_up, float yaw, float pitch) {
    const u64 manager = At<u64>(CameraManager);
    const u32 camera = At<u32>(PlayerCamera);
    if (manager == 0 || *reinterpret_cast<const u32*>(manager + BlendLeft) == 0 ||
        camera >= PlayerCameraCount ||
        *reinterpret_cast<const u32*>(manager + ActiveCamera) !=
            At<std::array<u32, PlayerCameraCount>>(PlayerCameras)[camera]) {
        return;
    }
    auto& eye = *reinterpret_cast<Vector*>(manager + BlendEye);
    const auto& focus = *reinterpret_cast<const Vector*>(manager + BlendFocus);
    auto& up = *reinterpret_cast<Vector*>(manager + BlendUp);
    const Vector offset = Sum(eye, Scaled(focus, -1.0f));
    const Vector side = Cross(up, offset);
    const float distance = std::sqrt(Dot(offset, offset));
    const float side_length = std::sqrt(Dot(side, side));
    if (!(distance > 0.0f) || !(side_length > 0.0f)) {
        return;
    }
    const Vector back = Scaled(offset, 1.0f / distance);
    const Vector right = Scaled(side, 1.0f / side_length);
    const Vector own_up = Cross(back, right);
    const Vector axis = ground_up.value_or(own_up);
    // Upside down it yaws the other way, so the view still follows the mouse.
    const float up_part = Dot(own_up, axis);
    if (up_part < 0.0f) {
        yaw = -yaw;
    }
    const float now = std::atan2(-Dot(back, axis), up_part);
    pitch = pitch > 0.0f ? std::min(pitch, std::max(0.0f, MaxBlendPitch - now))
                         : std::max(pitch, std::min(0.0f, -MaxBlendPitch - now));
    eye = Sum(focus, Turned(Turned(offset, right, pitch), axis, yaw));
    up = Turned(Turned(up, right, pitch), axis, yaw);
}

void PS4_SYSV_ABI OnTurn(float* up, float* side, u64 camera) {
    const std::optional<Degrees> turn = TakeTurn(g_foot);
    if (!turn) {
        return;
    }
    const auto field = [camera](u64 offset) {
        return *reinterpret_cast<const float*>(camera + offset);
    };
    const auto& orientation =
        *reinterpret_cast<const std::array<float, 4>*>(camera + FootOrientation);
    const float turn_up = LimitDown(turn->up, orientation, field(FootLowest), field(FootHighest));
    if (turn->up == 0.0f && turn->side == 0.0f) {
        return;
    }
    const float narrow = std::clamp(At<float>(FieldOfView) / FullTurnView, 0.1f, 1.0f);
    // The game's own turns wait for a push against a limit too, as they do for the stick's.
    *side += turn->side / FrameDegrees() + Touched;
    *up += turn_up / (FrameDegrees() * narrow);
    if (*reinterpret_cast<const u32*>(camera + FootHeld) == 0) {
        const float radians = At<u8>(KeepSide) != 0 ? Radians : -Radians;
        TurnBlendStart(GroundUp(), turn->side * radians, turn_up * radians);
        g_turned_from = orientation;
    }
    // The game's own turns of the camera wait while the stick's speed is not 0.
    float& stick = *reinterpret_cast<float*>(camera + SideSpeed);
    if (stick == 0.0f) {
        stick = Touched;
    }
}

// The last eye takes the whole turn of a frame in which the mouse moved, which leaves Kat's own
// steps to smooth.
void PS4_SYSV_ABI OnFootEye(u32, const Hooks::Registers* registers, u64) {
    if (!g_turned_from) {
        return;
    }
    const u64 camera = registers->rdi;
    const Vector before = Back(*g_turned_from);
    const Vector now =
        Back(*reinterpret_cast<const std::array<float, 4>*>(camera + FootOrientation));
    auto& eye = *reinterpret_cast<Vector*>(camera + FootLastEye);
    eye = Sum(eye, Scaled(Sum(now, Scaled(before, -1.0f)),
                          *reinterpret_cast<const float*>(camera + FootDistance)));
    g_turned_from.reset();
}

// Multiplies the orientation by the mouse's turn, as the game does by the stick's. Returns whether
// the mouse moved.
bool TurnOrientation(u64 address, const Degrees& speeds) {
    const std::optional<Degrees> turn = TakeTurn(speeds);
    if (!turn || (turn->up == 0.0f && turn->side == 0.0f)) {
        return false;
    }
    const float x = turn->up * Radians / 2.0f * (At<u8>(KeepUp) != 0 ? 1.0f : -1.0f);
    const float y = turn->side * Radians / 2.0f * (At<u8>(KeepSide) != 0 ? 1.0f : -1.0f);
    auto& q = *reinterpret_cast<std::array<float, 4>*>(address);
    const std::array turned = Product(q, {x, y, 0.0f, 1.0f});
    const float length = std::sqrt(turned[0] * turned[0] + turned[1] * turned[1] +
                                   turned[2] * turned[2] + turned[3] * turned[3]);
    if (!(length > 0.0f)) {
        return false;
    }
    for (size_t i = 0; i < q.size(); i++) {
        q[i] = turned[i] / length;
    }
    TurnBlendStart(std::nullopt, y * 2.0f, x * 2.0f);
    return true;
}

void PS4_SYSV_ABI OnShiftCamera(u32, const Hooks::Registers* registers, u64) {
    const u64 camera = registers->rdi;
    if (!TurnOrientation(camera + ShiftOrientation, g_shift)) {
        return;
    }
    *reinterpret_cast<std::array<u32, 4>*>(camera + ShiftOwnTurns) = {};
    // The game makes the stick anew in each frame, before its cameras.
    if (At<float>(StickSide) == 0.0f && At<float>(StickUp) == 0.0f) {
        At<float>(StickSide) = Touched;
    }
}

void PS4_SYSV_ABI OnAttackCamera(u32, const Hooks::Registers* registers, u64) {
    TurnOrientation(registers->rdi + AttackOrientation, g_attack);
}

void PS4_SYSV_ABI OnSlideCamera(u32, const Hooks::Registers*, u64) {
    Input::MouseLook::LeaveToStick();
}

// rate is the game's TurnRate with its direction, narrow the share of it for a narrow view.
// Returns the turn to the side, which the game goes on with.
float PS4_SYSV_ABI OnViewTurn(float* half_side, u64 camera, float rate, float narrow) {
    const std::optional<Degrees> turn = TakeTurn(g_foot);
    if (!turn) {
        return *half_side;
    }
    float& up = *reinterpret_cast<float*>(camera + ViewSpeedUp);
    g_view_speed = up;
    const float radians = Radians * rate / At<float>(TurnRate) * narrow;
    // The share of a turn that a narrow view leaves.
    const float share = std::abs(radians) / Radians;
    const auto& orientation =
        *reinterpret_cast<const std::array<float, 4>*>(camera + ViewOrientation);
    const float turn_up =
        share != 0.0f ? LimitDown(turn->up * share, orientation, -MaxLimit, MaxLimit) / share
                      : 0.0f;
    up += turn_up / FrameDegrees();
    *half_side += turn->side * radians / 2.0f;
    auto& shown = *reinterpret_cast<std::array<float, 4>*>(camera + ViewShown);
    const auto& [x, y, z, w] = orientation;
    const Vector right{1.0f - 2.0f * (y * y + z * z), 2.0f * (x * y + w * z),
                       2.0f * (x * z - w * y)};
    shown = Product(About(GroundUp(), turn->side * radians),
                    Product(About(right, turn_up * radians), shown));
    TurnBlendStart(GroundUp(), turn->side * radians, turn_up * radians);
    return *half_side;
}

void PS4_SYSV_ABI OnViewEnd(u32, const Hooks::Arguments* arguments, u64) {
    // The view did not come to its turn, or without a hook there never does.
    if (!g_view_speed) {
        Input::MouseLook::LeaveToStick();
        return;
    }
    *reinterpret_cast<float*>(arguments->rdi + ViewSpeedUp) = *g_view_speed;
    g_view_speed.reset();
}

} // namespace

void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    using namespace Xbyak::util;
    g_base = module_base;
    const auto speed = [](int percent) {
        return std::clamp(percent, MinMouseSpeed, MaxMouseSpeed) / 100.0f;
    };
    g_foot = {speed(PortSettings.GetMouseFootVertical()),
              speed(PortSettings.GetMouseFootHorizontal())};
    g_shift = {speed(PortSettings.GetMouseShiftVertical()),
               speed(PortSettings.GetMouseShiftHorizontal())};
    constexpr size_t StubBytes = 256;
    constexpr size_t Stubs = 9;
    if (capacity - c.getSize() < Stubs * StubBytes) {
        LOG_ERROR(Render_Vulkan, "GRRport: no room for the mouse's camera");
        return;
    }
    const auto observed = [](const Hooks::Entry& entry, Hooks::Result result) {
        if (result == Hooks::Result::Hooked || result == Hooks::Result::Chained) {
            return true;
        }
        LOG_ERROR(Render_Vulkan, "GRRport: a camera is not the expected code: {:#x}",
                  entry.address);
        return false;
    };
    // Replaces an instruction by the stub at c's end, which leaves its value in a register, times
    // scale.
    const auto scale = [&](const Hooks::Entry& entry, const u8* stub, const Xbyak::Xmm& value,
                           float factor) {
        Xbyak::Label constant;
        c.vmulss(value, value, dword[rip + constant]);
        c.jmp(reinterpret_cast<const void*>(module_base + entry.address + entry.size -
                                            Hooks::CodeBase),
              Xbyak::CodeGenerator::T_NEAR);
        c.L(constant);
        c.dd(std::bit_cast<u32>(factor));
        observed(entry, Hooks::Replace(module_base, entry, c, capacity, stub));
    };
    const auto sensitivity = [](int percent) {
        return std::clamp(percent, 0, MaxCameraSpeed) / 100.0f;
    };
    const float attack = sensitivity(PortSettings.GetSpecialAttackCameraSensitivity());
    g_attack = {g_foot.up * attack, g_foot.side * attack};
    if (attack != 1.0f) {
        const u8* stub = c.getCurr();
        c.vmulss(xmm2, xmm2, dword[rip + &At<float>(AttackTurnScale)]);
        scale(AttackTurn, stub, xmm2, attack);
    }
    if (const float slide = sensitivity(PortSettings.GetSlideCameraSensitivity()); slide != 1.0f) {
        const u8* stub = c.getCurr();
        c.vmovss(xmm1, dword[rax + 0x3c8]);
        scale(SlideTilt, stub, xmm1, slide);
    }
    const auto at_entry = [&](const Hooks::Entry& entry, Hooks::EntryObserver observer) {
        return observed(entry, Hooks::ObserveEntry(module_base, entry, c, capacity, observer, 0));
    };
    // Without these the mouse would not reach their cameras, so it stays on the stick for the rest.
    if (!at_entry(SlideCamera, &OnSlideCamera) || !at_entry(ShiftCamera, &OnShiftCamera) ||
        !at_entry(AttackCamera, &OnAttackCamera) ||
        !observed(ViewCamera,
                  Hooks::ObserveReturn(module_base, ViewCamera, c, capacity, &OnViewEnd, 0))) {
        return;
    }
    at_entry(FootEye, &OnFootEye);
    // Calls the function, then goes on after the instructions that turn replaces.
    const auto replace = [&](const Hooks::Entry& turn, const u8* stub, u64 function) {
        c.mov(rax, function);
        c.call(rax);
        c.jmp(
            reinterpret_cast<const void*>(module_base + turn.address + turn.size - Hooks::CodeBase),
            Xbyak::CodeGenerator::T_NEAR);
        if (Hooks::Replace(module_base, turn, c, capacity, stub) != Hooks::Result::Hooked) {
            LOG_ERROR(Render_Vulkan, "GRRport: a camera's turn is not the expected code: {:#x}",
                      turn.address);
        }
    };
    const u8* stub = c.getCurr();
    c.vmovss(ptr[rbp - 0x40], xmm5);
    c.vmovss(ptr[rbp - 0x64], xmm3);
    c.lea(rdi, ptr[rbp - 0x40]);
    c.lea(rsi, ptr[rbp - 0x64]);
    c.mov(rdx, r13);
    replace(TurnSpeeds, stub, reinterpret_cast<u64>(&OnTurn));

    stub = c.getCurr();
    c.vmovss(ptr[rbp - 0x150], xmm0);
    c.lea(rdi, ptr[rbp - 0x150]);
    c.mov(rsi, r14);
    c.vmovss(xmm0, ptr[rbp - 0x110]);
    c.vmovss(xmm1, ptr[rbp - 0x120]);
    replace(ViewTurn, stub, reinterpret_cast<u64>(&OnViewTurn));
}

} // namespace GrrPort::Grr::MouseCamera
