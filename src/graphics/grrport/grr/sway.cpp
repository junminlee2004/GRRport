// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

#include <xbyak/xbyak.h>

#include "common/logging/log.h"
#include "core/game_check/game_patches.h"
#include "core/recompiled/recompiled.h"
#include "graphics/grrport/grr/clock.h"
#include "graphics/grrport/grr/sway.h"
#include "graphics/grrport/hooks.h"

namespace GrrPort::Grr::Sway {

namespace {

using Clock::FrameTicks;
using Clock::Ticks;

// FUN_006a28c0(root) runs a root's objects' steps, then keeps its world matrix as the stepped one.
constexpr Hooks::Entry RootStep{0x6a28c0, 6, Hooks::FramePrologueR14};

// Each class's (object, bones) write of its nodes into the skeleton: hair, scarf, cloth, cords.
// It takes the world space nodes into the skeleton's space with the root's world matrix.
constexpr std::array Applies{
    Hooks::Entry{0x69df60, 6, Hooks::FramePrologue},
    Hooks::Entry{0x6a1590, 11, {0x55, 0x48, 0x89, 0xe5, 0x48, 0x81, 0xec, 0x10, 0x01, 0x00, 0x00}},
    Hooks::Entry{0x764bd0, 6, Hooks::FramePrologue},
    Hooks::Entry{0x766d40, 6, Hooks::FramePrologue},
};

// Where a class keeps its world space nodes: positions and speeds 16 bytes apart, a speed in units
// per 1/30 s. The nodes are rows of the count at columns times per_column, one row without rows;
// the first pinned of each row hang on the skeleton and have no speed. A step sets the flag's bit
// 0 when it placed the nodes.
struct Nodes {
    u32 positions;
    u32 speeds;
    u32 columns;
    u32 per_column;
    u32 rows;
    u32 pinned;
    u32 flags;
};
constexpr std::array<Nodes, Applies.size()> Layouts{
    Nodes{0x50, 0x58, 0x34, 1, 0, 1, 0x30},
    Nodes{0xa0, 0xa8, 0x30, 2, 0, 2, 0x2c},
    Nodes{0x60, 0x68, 0x34, 1, 0x38, 1, 0x30},
    Nodes{0x50, 0x58, 0x34, 1, 0, 1, 0x30},
};
// The share of a speed that a tick moves a node by.
constexpr float TickTime = 0.5f;

// An object's root; the root's flags, the steps left before it may reset, and its world matrix and
// stepped matrix: x, y, z rows, then the origin.
constexpr u32 ObjectRoot = 0x20;
constexpr u32 RootFlags = 0x30;
constexpr u32 RootResetDelay = 0x158;
constexpr u32 RootWorld = 0x110;
constexpr u32 RootSteppedWorld = 0x90;
constexpr u32 RowStride = 16;

// The steps' only reads of the frame's time: lea r64, [rip + disp32] of 0x19e8434, in the hair and
// scarf steps, the cloth's and cords' wave, the scarf's wave, and the cloth and cord steps.
struct TimeRead {
    u64 address;
    std::array<u8, 7> bytes;
};
constexpr std::array TimeReads{
    TimeRead{0x69d234, {0x48, 0x8d, 0x15, 0xf9, 0xb1, 0x34, 0x01}},
    TimeRead{0x6a0170, {0x48, 0x8d, 0x0d, 0xbd, 0x82, 0x34, 0x01}},
    TimeRead{0x6a4ad0, {0x48, 0x8d, 0x05, 0x5d, 0x39, 0x34, 0x01}},
    TimeRead{0x6a4c50, {0x48, 0x8d, 0x05, 0xdd, 0x37, 0x34, 0x01}},
    TimeRead{0x762f8c, {0x48, 0x8d, 0x05, 0xa1, 0x54, 0x28, 0x01}},
    TimeRead{0x765ea4, {0x48, 0x8d, 0x15, 0x89, 0x25, 0x28, 0x01}},
};
constexpr u32 DisplacementOffset = 3;

// FUN_006d3560(posture) bends Kat's body with springs that two points on her body drive: a point's
// speed is its step since the last frame over the frame's time. In flight her place jitters by a
// fixed amount each frame, which a short frame turns into a speed large enough to shake the
// springs. The hook hands the step the speed the points had over the last 60 Hz ticks instead.
constexpr Hooks::Entry Posture{0x6d3560, 6, Hooks::FramePrologue};
constexpr u64 FrameTime = 0x19e8434;
// The posture's model; the model's scale, rotation (x, y, z, w) and place.
constexpr u32 PostureModel = 0x218;
constexpr u32 ModelScale = 0x120;
constexpr u32 ModelRotation = 0x130;
constexpr u32 ModelPlace = 0x140;
// Each side's point in the model's space, then its world place in the last step.
constexpr u32 PosturePoint = 0x3b0;
constexpr u32 PostureLastPlace = 0x3c0;
constexpr u32 PostureSideStride = 0x140;
constexpr u32 PostureSides = 2;
// A place the step stored within this of the hook's own is the step taking this frame's points.
constexpr float PlaceTolerance = 1e-3f;
// While the posture's smoothed speed (+0x868) is over 1, the step shakes the body: it adds a turn
// of a random angle, up to 0.002 x speed radians, to the body's turn. Above 60 fps that shook her
// in each frame, not in each 60 Hz tick. Only the shake reads the speed.
constexpr u32 PostureSpeed = 0x868;
constexpr float ShakeSpeed = 1.0f;

using StepFunction = void PS4_SYSV_ABI (*)(u64 root);
using ApplyFunction = void PS4_SYSV_ABI (*)(u64 object, u64 bones);
using Vec = std::array<float, 3>;
using Matrix = std::array<Vec, 4>;

VAddr g_base = 0;
StepFunction g_root_step = nullptr;
std::array<ApplyFunction, Applies.size()> g_applies{};
// Whether the springs bend the body: its caller drops their weight to 0 when they do not.
using PostureFunction = bool PS4_SYSV_ABI (*)(u64 posture);
PostureFunction g_posture = nullptr;
// A posture's points at the last tick and their speeds over the ticks before, in units a second.
struct PostureClock {
    std::array<Vec, PostureSides> at_tick{};
    std::array<Vec, PostureSides> speed{};
    float since_tick = 0.0f;
    bool tracking = false;
    bool has_speed = false;
};
std::mutex g_posture_mutex;
std::unordered_map<u64, PostureClock> g_posture_clocks;
// Each root's stepped matrix before its last step, the world its nodes' last moves started in, and
// its count of steps; a reset counts two, as its nodes start over. Then the ticks that its next
// step has gathered: now, and in the frame of the last step.
struct RootSteps {
    Matrix before;
    u32 steps = 0;
    float gathered = 0.0f;
    float stepped = 0.0f;
};
std::mutex g_before_mutex;
std::unordered_map<u64, RootSteps> g_before;
// Each object's nodes as its root's last step left them and as the step before left them: a step's
// length limits move nodes that their speeds do not show.
struct StepNodes {
    u64 root = 0;
    u32 steps = 0;
    std::vector<Vec> last;
    std::vector<Vec> previous;
};
std::mutex g_nodes_mutex;
std::unordered_map<u64, StepNodes> g_nodes;
// Roots come and go: past this many, the table starts over, and each root steps at once.
constexpr size_t MaxRoots = 4096;

u8* At(u64 address) {
    return reinterpret_cast<u8*>(g_base + address - Hooks::CodeBase);
}

template <typename T>
T Read(u64 address) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(T));
    return value;
}

Matrix ReadMatrix(u64 address) {
    Matrix matrix;
    for (u32 row = 0; row < matrix.size(); row++) {
        matrix[row] = Read<Vec>(address + row * RowStride);
    }
    return matrix;
}

Vec Cross(const Vec& a, const Vec& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

float Dot(const Vec& a, const Vec& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

// Takes world space points into a matrix's space: its rows' cofactors over its determinant.
struct Inverse {
    explicit Inverse(const Matrix& m)
        : rows{Cross(m[1], m[2]), Cross(m[2], m[0]), Cross(m[0], m[1])}, origin{m[3]},
          determinant{Dot(m[0], rows[0])} {}

    bool Valid() const {
        return std::abs(determinant) > 1e-12f;
    }

    Vec operator()(const Vec& point) const {
        const Vec offset{point[0] - origin[0], point[1] - origin[1], point[2] - origin[2]};
        return {Dot(rows[0], offset) / determinant, Dot(rows[1], offset) / determinant,
                Dot(rows[2], offset) / determinant};
    }

    std::array<Vec, 3> rows;
    Vec origin;
    float determinant;
};

Vec ToWorld(const Matrix& matrix, const Vec& local) {
    Vec point = matrix[3];
    for (u32 axis = 0; axis < local.size(); axis++) {
        for (u32 k = 0; k < point.size(); k++) {
            point[k] += local[axis] * matrix[axis][k];
        }
    }
    return point;
}

void PS4_SYSV_ABI OnRootStep(u64 root) {
    const float time = Read<float>(g_base + FrameTicks - Hooks::CodeBase);
    u32 ticks;
    {
        std::scoped_lock lock{g_before_mutex};
        if (g_before.size() >= MaxRoots && !g_before.contains(root)) {
            g_before.clear();
        }
        const auto [at, is_new] = g_before.try_emplace(root);
        RootSteps& steps = at->second;
        // A reset does not wait for a tick: until it ran, the hair hung as the animation has it.
        // The next step comes a whole tick later, or the hair swings another way after a cut than
        // at 60 fps. Half a frame more keeps the count of frames in a tick apart from the rounding.
        const bool resets = (Read<u32>(root + RootFlags) & 2) != 0;
        steps.gathered =
            is_new || resets ? 1.0f + std::min(time, 1.0f) / 2.0f : steps.gathered + time;
        ticks = static_cast<u32>(steps.gathered);
        steps.gathered -= static_cast<float>(ticks);
        if (ticks != 0) {
            steps.stepped = steps.gathered;
        }
    }
    for (; ticks > 0; ticks--) {
        // A reset steps the nodes from rest in the frame's world.
        const bool reset =
            Read<s32>(root + RootResetDelay) < 2 && (Read<u32>(root + RootFlags) & 2) != 0;
        const Matrix before = ReadMatrix(root + (reset ? RootWorld : RootSteppedWorld));
        {
            std::scoped_lock lock{g_before_mutex};
            RootSteps& steps = g_before[root];
            steps.before = before;
            steps.steps += reset ? 2 : 1;
        }
        Core::Recompiled::Call(g_root_step, root);
    }
}

// The skeleton gets the nodes one tick late, between their last two steps by the share of a tick
// since, in the root's space: they keep to the owner, who is drawn at the frame's time. The
// skeleton hangs the chain from its pinned nodes, so they move with the rest; without the step
// before, a pinned node has no speed and is where the last step put it.
template <size_t Class>
void PS4_SYSV_ABI OnApply(u64 object, u64 bones) {
    const Nodes& nodes = Layouts[Class];
    const u64 root = Read<u64>(object + ObjectRoot);
    std::optional<RootSteps> root_steps;
    {
        std::scoped_lock lock{g_before_mutex};
        if (const auto found = g_before.find(root); found != g_before.end()) {
            root_steps = found->second;
        }
    }
    const Matrix stepped = ReadMatrix(root + RootSteppedWorld);
    const Inverse from_stepped{stepped};
    const Inverse from_before{root_steps ? root_steps->before : stepped};
    if (!root_steps || !from_stepped.Valid() || !from_before.Valid() ||
        (Read<u8>(object + nodes.flags) & 1) == 0) {
        Core::Recompiled::Call(g_applies[Class], object, bones);
        return;
    }
    const Matrix world = ReadMatrix(root + RootWorld);
    const float share = std::clamp(root_steps->gathered - root_steps->stepped, 0.0f, 1.0f);
    const u32 columns = Read<u32>(object + nodes.columns) * nodes.per_column;
    const u32 count = columns * (nodes.rows != 0 ? Read<u32>(object + nodes.rows) : 1);
    const u64 positions = Read<u64>(object + nodes.positions);
    const u64 speeds = Read<u64>(object + nodes.speeds);
    thread_local std::vector<Vec> kept;
    thread_local std::vector<Vec> previous;
    kept.resize(count);
    for (u32 i = 0; i < count; i++) {
        kept[i] = Read<Vec>(positions + i * RowStride);
    }
    {
        std::scoped_lock lock{g_nodes_mutex};
        if (g_nodes.size() >= MaxRoots && !g_nodes.contains(object)) {
            g_nodes.clear();
        }
        StepNodes& step_nodes = g_nodes[object];
        if (step_nodes.root != root || step_nodes.steps != root_steps->steps) {
            const bool next = step_nodes.root == root && step_nodes.steps + 1 == root_steps->steps;
            step_nodes.previous = next ? std::move(step_nodes.last) : std::vector<Vec>{};
            step_nodes.last = kept;
            step_nodes.root = root;
            step_nodes.steps = root_steps->steps;
        }
        previous = step_nodes.previous;
    }
    // Without the step before (a frame of two steps, a reset, a new object), a node's speed tells.
    const bool from_previous = previous.size() == count;
    for (u32 i = 0; i < count; i++) {
        Vec local = from_stepped(kept[i]);
        if (from_previous || i % columns >= nodes.pinned) {
            const Vec speed = from_previous ? Vec{} : Read<Vec>(speeds + i * RowStride);
            const Vec last = from_before(from_previous ? previous[i]
                                                       : Vec{kept[i][0] - speed[0] * TickTime,
                                                             kept[i][1] - speed[1] * TickTime,
                                                             kept[i][2] - speed[2] * TickTime});
            for (u32 k = 0; k < local.size(); k++) {
                local[k] = last[k] + (local[k] - last[k]) * share;
            }
        }
        const Vec place = ToWorld(world, local);
        std::memcpy(reinterpret_cast<void*>(positions + i * RowStride), place.data(),
                    sizeof(place));
    }
    Core::Recompiled::Call(g_applies[Class], object, bones);
    for (u32 i = 0; i < count; i++) {
        std::memcpy(reinterpret_cast<void*>(positions + i * RowStride), kept[i].data(),
                    sizeof(kept[i]));
    }
}

template <size_t... Classes>
constexpr std::array<const void*, Applies.size()> ApplyTargets(std::index_sequence<Classes...>) {
    return {reinterpret_cast<const void*>(&OnApply<Classes>)...};
}

// A point in the model's space, scaled, turned by the model's rotation and moved to its place.
Vec ModelToWorld(u64 model, const Vec& point) {
    const Vec scale = Read<Vec>(model + ModelScale);
    const auto rotation = Read<std::array<float, 4>>(model + ModelRotation);
    const Vec axis{rotation[0], rotation[1], rotation[2]};
    const Vec scaled{point[0] * scale[0], point[1] * scale[1], point[2] * scale[2]};
    Vec twice = Cross(axis, scaled);
    for (float& k : twice) {
        k *= 2.0f;
    }
    const Vec turn = Cross(axis, twice);
    Vec place = Read<Vec>(model + ModelPlace);
    for (u32 k = 0; k < place.size(); k++) {
        place[k] += scaled[k] + rotation[3] * twice[k] + turn[k];
    }
    return place;
}

bool PS4_SYSV_ABI OnPosture(u64 posture) {
    const u64 model = Read<u64>(posture + PostureModel);
    if (model == 0) {
        return Core::Recompiled::Call(g_posture, posture);
    }
    std::array<Vec, PostureSides> now;
    for (u32 side = 0; side < PostureSides; side++) {
        now[side] =
            ModelToWorld(model, Read<Vec>(posture + PosturePoint + side * PostureSideStride));
    }
    const float frame_time = Read<float>(g_base + FrameTime - Hooks::CodeBase);
    const u32 ticks = Read<u32>(g_base + Ticks - Hooks::CodeBase);
    std::scoped_lock lock{g_posture_mutex};
    if (g_posture_clocks.size() >= MaxRoots && !g_posture_clocks.contains(posture)) {
        g_posture_clocks.clear();
    }
    PostureClock& clock = g_posture_clocks[posture];
    if (clock.tracking && frame_time > 0.0f) {
        clock.since_tick += frame_time;
        if (ticks != 0) {
            for (u32 side = 0; side < PostureSides; side++) {
                for (u32 k = 0; k < now[side].size(); k++) {
                    clock.speed[side][k] =
                        (now[side][k] - clock.at_tick[side][k]) / clock.since_tick;
                }
            }
            clock.at_tick = now;
            clock.since_tick = 0.0f;
            clock.has_speed = true;
        }
        // The step takes the point's speed as (now - last place) / frame time.
        if (clock.has_speed) {
            for (u32 side = 0; side < PostureSides; side++) {
                Vec last;
                for (u32 k = 0; k < last.size(); k++) {
                    last[k] = now[side][k] - clock.speed[side][k] * frame_time;
                }
                std::memcpy(
                    reinterpret_cast<void*>(posture + PostureLastPlace + side * PostureSideStride),
                    last.data(), sizeof(last));
            }
        }
    }
    // A frame without a tick does not shake.
    const float speed = Read<float>(posture + PostureSpeed);
    const bool calm = ticks == 0 && speed > ShakeSpeed;
    if (calm) {
        std::memcpy(reinterpret_cast<void*>(posture + PostureSpeed), &ShakeSpeed, sizeof(speed));
    }
    const bool bends = Core::Recompiled::Call(g_posture, posture);
    if (calm) {
        std::memcpy(reinterpret_cast<void*>(posture + PostureSpeed), &speed, sizeof(speed));
    }
    // A step that kept its old places did not take the points: start over from its next ones.
    bool took = true;
    for (u32 side = 0; side < PostureSides; side++) {
        const Vec stored = Read<Vec>(posture + PostureLastPlace + side * PostureSideStride);
        for (u32 k = 0; k < stored.size(); k++) {
            took = took && std::abs(stored[k] - now[side][k]) <= PlaceTolerance;
        }
    }
    if (took && !clock.tracking) {
        clock.at_tick = now;
        clock.since_tick = 0.0f;
    }
    clock.tracking = took;
    clock.has_speed = took && clock.has_speed;
    return bends;
}
} // namespace

void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    if (!GamePatches::IsEnabled(GamePatches::HighFrameRatePatch, "", false)) {
        return;
    }
    g_base = module_base;
    const auto matches = [](u64 address, const u8* bytes, size_t size) {
        return std::memcmp(At(address), bytes, size) == 0;
    };
    bool expected = matches(RootStep.address, RootStep.bytes.data(), RootStep.size);
    for (const Hooks::Entry& apply : Applies) {
        expected = expected && matches(apply.address, apply.bytes.data(), apply.size);
    }
    for (const TimeRead& read : TimeReads) {
        expected = expected && matches(read.address, read.bytes.data(), read.bytes.size());
    }
    expected = expected && matches(Posture.address, Posture.bytes.data(), Posture.size);
    if (!expected) {
        LOG_ERROR(Render_Vulkan, "GRRport: the sway steps are not the expected code");
        return;
    }
    // The steps' frame time, for the time reads; up to 3 bytes of padding come first.
    if (capacity - c.getSize() < 2 * sizeof(float)) {
        LOG_ERROR(Render_Vulkan, "GRRport: no room for the sway hooks");
        return;
    }
    c.align(4);
    const u8* const frame_time = c.getCurr();
    c.dd(std::bit_cast<u32>(1.0f / 60.0f));
    // The apply hooks alone change nothing: until the step hook is in, the steps run in every
    // frame and the share since them is 0.
    const void* original = nullptr;
    const auto targets = ApplyTargets(std::make_index_sequence<Applies.size()>{});
    for (size_t i = 0; i < Applies.size(); i++) {
        if (Hooks::Replace(module_base, Applies[i], c, capacity, targets[i], &original) !=
            Hooks::Result::Hooked) {
            LOG_ERROR(Render_Vulkan, "GRRport: no room for the sway hooks");
            return;
        }
        g_applies[i] = reinterpret_cast<ApplyFunction>(const_cast<void*>(original));
    }
    if (Hooks::Replace(module_base, RootStep, c, capacity,
                       reinterpret_cast<const void*>(&OnRootStep),
                       &original) != Hooks::Result::Hooked) {
        LOG_ERROR(Render_Vulkan, "GRRport: no room for the sway hooks");
        return;
    }
    g_root_step = reinterpret_cast<StepFunction>(const_cast<void*>(original));
    if (Hooks::Replace(module_base, Posture, c, capacity, reinterpret_cast<const void*>(&OnPosture),
                       &original) != Hooks::Result::Hooked) {
        LOG_ERROR(Render_Vulkan, "GRRport: no room for the sway hooks");
        return;
    }
    g_posture = reinterpret_cast<PostureFunction>(const_cast<void*>(original));
    for (const TimeRead& read : TimeReads) {
        u8* const site = At(read.address);
        const auto displacement = static_cast<s32>(frame_time - (site + read.bytes.size()));
        std::memcpy(site + DisplacementOffset, &displacement, sizeof(displacement));
        Core::Recompiled::Rewritten(reinterpret_cast<VAddr>(site), read.bytes.size());
    }
    LOG_INFO(Render_Vulkan, "GRRport: sway steps at 60 Hz");
}

} // namespace GrrPort::Grr::Sway
