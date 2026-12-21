// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <vector>

#include <xbyak/xbyak.h>

#include "common/logging/log.h"
#include "core/game_check/game_patches.h"
#include "video_core/grrport/grr/steps.h"
#include "video_core/grrport/hooks.h"

namespace GrrPort::Grr::Steps {

namespace {

// Addresses are GoldHEN patch addresses: the executable's first segment at 0x400000.
constexpr u64 CodeBase = 0x400000;

// The frame rate patch's clock: the 60 Hz ticks that ended in the frame, and the frame's time in
// 60 Hz ticks, 1 at 60 fps.
constexpr u64 Ticks = 0x27b7f04;
constexpr u64 FrameTicks = 0x27b7f24;

// FUN_005eb2e0(fps) sets the game's frame time, once a frame. The patch puts its clock there, by
// a jump.
constexpr Hooks::Entry SetFrameRate{0x5eb2e0, 5, {0xe9}};

// What a constant is for, and so how it follows the frame's time t.
enum class Scale : u8 {
    // Added in each frame: value * t.
    Step,
    // The share of a value each frame keeps: value ^ t.
    Keep,
    // The share of the way to a target each frame goes: 1 - (1 - value) ^ t.
    Blend,
    // Divides the way to a target: 1 / value is a Blend.
    Divide,
    // Added in each frame to a speed that keeps a share of itself: the steady speed stays.
    Push,
    // As Push, for a sum the kept share then scales too.
    Pull,
    // As Pull, for a term the frame's time scales too.
    PullTime,
};

struct Constant {
    Scale scale;
    // At 60 fps.
    float value;
    // Push, Pull, PullTime: the share of the speed a 60 fps frame keeps.
    float keep = 0.0f;

    bool operator==(const Constant&) const = default;
};

struct Read {
    // Of the constant itself, or of an instruction that reads it relative to rip.
    u32 address;
    Constant constant;
};

// The instructions that read a constant other code shares, the ones of equal constants adjacent:
// each is c5, two bytes, a rip relative operand, then the displacement.
constexpr auto Reads = std::to_array<Read>({
    {0x7143ad, {Scale::Step, 0.0015707964f}}, {0x4a77ab, {Scale::Step, 0.002f}},
    {0x6c15f2, {Scale::Step, 0.003f}},        {0x4a7821, {Scale::Step, 0.005f}},
    {0x61173c, {Scale::Step, 0.01f}},         {0x5a81c1, {Scale::Step, -0.02f}},
    {0x5a81f6, {Scale::Step, -0.02f}},        {0x5a8226, {Scale::Step, -0.02f}},
    {0x5d35c6, {Scale::Step, -0.02f}},        {0x636532, {Scale::Step, -0.02f}},
    {0x636567, {Scale::Step, -0.02f}},        {0x636597, {Scale::Step, -0.02f}},
    {0x73f961, {Scale::Step, -0.02f}},        {0x5a81b7, {Scale::Step, 0.02f}},
    {0x5a81ec, {Scale::Step, 0.02f}},         {0x5a821c, {Scale::Step, 0.02f}},
    {0x5d3685, {Scale::Step, 0.02f}},         {0x5d3bfb, {Scale::Step, 0.02f}},
    {0x636528, {Scale::Step, 0.02f}},         {0x63655d, {Scale::Step, 0.02f}},
    {0x63658d, {Scale::Step, 0.02f}},         {0x6c8fe3, {Scale::Step, 0.02f}},
    {0x6c8ffe, {Scale::Step, 0.02f}},         {0x6c92d3, {Scale::Step, 0.02f}},
    {0x6ef17c, {Scale::Step, 0.025f}},        {0x6ef184, {Scale::Step, 0.03f}},
    {0x61169c, {Scale::Step, -0.0375f}},      {0x6116d4, {Scale::Step, -0.0375f}},
    {0x6f087f, {Scale::Step, -0.05f}},        {0x61d958, {Scale::Step, 0.05f}},
    {0x63747e, {Scale::Step, 0.05f}},         {0x6374d4, {Scale::Step, 0.05f}},
    {0x76e823, {Scale::Step, 0.05f}},         {0x5cf84c, {Scale::Step, -0.1f}},
    {0x5cf910, {Scale::Step, -0.1f}},         {0x5e3b15, {Scale::Step, -0.1f}},
    {0x6dcfe5, {Scale::Step, -0.1f}},         {0x76e349, {Scale::Step, -0.1f}},
    {0x790245, {Scale::Step, -0.1f}},         {0x4aaedf, {Scale::Step, 0.1f}},
    {0x4b9dc1, {Scale::Step, 0.1f}},          {0x5cf77c, {Scale::Step, 0.1f}},
    {0x5e3e23, {Scale::Step, 0.1f}},          {0x690ccd, {Scale::Step, 0.1f}},
    {0x789304, {Scale::Step, 0.1f}},          {0x7defd5, {Scale::Step, 0.15f}},
    {0x77c721, {Scale::Step, -0.16f}},        {0x776835, {Scale::Step, -0.12f}},
    {0x77683d, {Scale::Step, 0.12f}},         {0x6c18af, {Scale::Step, -0.2f}},
    {0x6c18b7, {Scale::Step, -0.2f}},         {0x77c68c, {Scale::Step, 0.2f}},
    {0x12884b6, {Scale::Step, 3.0f}},         {0x128a359, {Scale::Step, 3.0f}},
    {0x12a5dd5, {Scale::Step, 3.0f}},         {0x5d3800, {Scale::Keep, 0.5f}},
    {0x5d38a8, {Scale::Keep, 0.5f}},          {0x5d3950, {Scale::Keep, 0.5f}},
    {0x79cae5, {Scale::Keep, 0.5f}},          {0x79caed, {Scale::Keep, 0.5f}},
    {0x5d379b, {Scale::Keep, 0.6f}},          {0x5d37d8, {Scale::Keep, 0.6f}},
    {0x5d3843, {Scale::Keep, 0.6f}},          {0x5d3880, {Scale::Keep, 0.6f}},
    {0x5d38eb, {Scale::Keep, 0.6f}},          {0x5d3928, {Scale::Keep, 0.6f}},
    {0x6d7df1, {Scale::Keep, 0.6f}},          {0x79f255, {Scale::Keep, 0.6f}},
    {0x79f25d, {Scale::Keep, 0.6f}},          {0x128e412, {Scale::Keep, 0.6f}},
    {0x5e1493, {Scale::Keep, 0.65f}},         {0x5d39e7, {Scale::Keep, 0.8f}},
    {0x690a45, {Scale::Keep, 0.8f}},          {0x6c2572, {Scale::Keep, 0.8f}},
    {0x6c257f, {Scale::Keep, 0.8f}},          {0x78c7ba, {Scale::Keep, 0.8f}},
    {0x5e1568, {Scale::Keep, 0.85f}},         {0x76805f, {Scale::Keep, 0.85f}},
    {0x76806e, {Scale::Keep, 0.85f}},         {0x7692b7, {Scale::Keep, 0.85f}},
    {0x7692c6, {Scale::Keep, 0.85f}},         {0x76d47f, {Scale::Keep, 0.85f}},
    {0x76d48c, {Scale::Keep, 0.85f}},         {0x128e53c, {Scale::Keep, 0.85f}},
    {0x5bdb69, {Scale::Keep, 0.9f}},          {0x5cb50b, {Scale::Keep, 0.9f}},
    {0x5d3544, {Scale::Keep, 0.9f}},          {0x5d36ea, {Scale::Keep, 0.9f}},
    {0x6e1b48, {Scale::Keep, 0.9f}},          {0x77734a, {Scale::Keep, 0.9f}},
    {0x77735b, {Scale::Keep, 0.9f}},          {0x782ec7, {Scale::Keep, 0.9f}},
    {0x782ed4, {Scale::Keep, 0.9f}},          {0x7976b8, {Scale::Keep, 0.9f}},
    {0x7976c8, {Scale::Keep, 0.9f}},          {0x7c6c2a, {Scale::Keep, 0.9f}},
    {0x7c6c32, {Scale::Keep, 0.9f}},          {0x6e1d43, {Scale::Keep, 0.92f}},
    {0x6e1d55, {Scale::Keep, 0.92f}},         {0x782bb7, {Scale::Keep, 0.92f}},
    {0x782e97, {Scale::Keep, 0.92f}},         {0x782e9f, {Scale::Keep, 0.92f}},
    {0x6e9b46, {Scale::Keep, 0.95f}},         {0x6e9b4e, {Scale::Keep, 0.95f}},
    {0x6e9b93, {Scale::Keep, 0.95f}},         {0x6f09a0, {Scale::Keep, 0.95f}},
    {0x6f09ad, {Scale::Keep, 0.95f}},         {0x6f0a9e, {Scale::Keep, 0.95f}},
    {0x6f0aa6, {Scale::Keep, 0.95f}},         {0x76e538, {Scale::Keep, 0.95f}},
    {0x76e545, {Scale::Keep, 0.95f}},         {0x770961, {Scale::Keep, 0.95f}},
    {0x77096e, {Scale::Keep, 0.95f}},         {0x77731b, {Scale::Keep, 0.95f}},
    {0x777328, {Scale::Keep, 0.95f}},         {0x783ebe, {Scale::Keep, 0.95f}},
    {0x783ecf, {Scale::Keep, 0.95f}},         {0x785036, {Scale::Keep, 0.95f}},
    {0x785043, {Scale::Keep, 0.95f}},         {0x7868d0, {Scale::Keep, 0.95f}},
    {0x7868e0, {Scale::Keep, 0.95f}},         {0x6e9ad5, {Scale::Keep, 0.975f}},
    {0x6e9add, {Scale::Keep, 0.975f}},        {0x7742c1, {Scale::Keep, 0.98f}},
    {0x7742c9, {Scale::Keep, 0.98f}},         {0x7c598e, {Scale::Keep, 0.99f}},
    {0x7c5996, {Scale::Keep, 0.99f}},         {0x7c7f38, {Scale::Keep, 0.99f}},
    {0x7c7f46, {Scale::Keep, 0.99f}},         {0x7c597e, {Scale::Blend, 0.01f}},
    {0x7c5986, {Scale::Blend, 0.01f}},        {0x7c7f22, {Scale::Blend, 0.01f}},
    {0x7c7f2a, {Scale::Blend, 0.01f}},        {0x6c92c6, {Scale::Blend, 0.02f}},
    {0x4894ef, {Scale::Blend, 0.04f}},        {0x489509, {Scale::Blend, 0.04f}},
    {0x6d4b78, {Scale::Blend, 0.06f}},        {0x4d3ceb, {Scale::Blend, 0.1f}},
    {0x6e1b50, {Scale::Blend, 0.1f}},         {0x7c0e6d, {Scale::Blend, 0.1f}},
    {0x7c6c42, {Scale::Blend, 0.1f}},         {0x7c6c52, {Scale::Blend, 0.1f}},
    {0x7976d0, {Scale::Blend, 0.100000024f}}, {0x7976d8, {Scale::Blend, 0.100000024f}},
    {0x5db673, {Scale::Blend, 0.2f}},         {0x4aa3f1, {Scale::Blend, 0.25f}},
    {0x1286945, {Scale::Blend, 0.25f}},       {0x1286a0d, {Scale::Blend, 0.25f}},
    {0x5db99f, {Scale::Blend, 0.3f}},         {0x5dbae7, {Scale::Blend, 0.3f}},
    {0x5dbbee, {Scale::Blend, 0.3f}},         {0x6eca08, {Scale::Blend, 0.3f}},
    {0x6eca10, {Scale::Blend, 0.3f}},         {0x6ecb52, {Scale::Blend, 0.3f}},
    {0x6ece5b, {Scale::Blend, 0.3f}},         {0x12969cf, {Scale::Blend, 0.3f}},
    {0x79f26d, {Scale::Blend, 0.4f}},         {0x79f27d, {Scale::Blend, 0.4f}},
    {0x4b8335, {Scale::Blend, 0.5f}},         {0x4c3cde, {Scale::Blend, 0.5f}},
    {0x5e0807, {Scale::Blend, 0.5f}},         {0x5e1372, {Scale::Blend, 0.5f}},
    {0x5e1452, {Scale::Blend, 0.5f}},         {0x128e48b, {Scale::Blend, 0.5f}},
    {0x79cafd, {Scale::Blend, 0.5f}},         {0x79cb0d, {Scale::Blend, 0.5f}},
    {0x4a2080, {Scale::Blend, 0.8f}},         {0x4a2088, {Scale::Blend, 0.8f}},
    {0x4a97a1, {Scale::Blend, 0.8f}},         {0x4a97ad, {Scale::Blend, 0.8f}},
    {0x6c17a2, {Scale::Blend, 0.8f}},         {0x6c17aa, {Scale::Blend, 0.8f}},
    {0x4b831a, {Scale::Divide, 2.0f}},        {0x4c3cc3, {Scale::Divide, 2.0f}},
    {0x6f09d2, {Scale::Push, 0.4f, 0.95f}},   {0x6f09da, {Scale::Push, 0.4f, 0.95f}},
    {0x6c25b7, {Scale::Push, 10.0f, 0.8f}},   {0x6c25bf, {Scale::Push, 10.0f, 0.8f}},
    {0x49695c, {Scale::Push, 1.0f, 0.65f}},   {0x5e1516, {Scale::Push, 1.0f, 0.85f}},
    {0x496974, {Scale::Push, 1.0f, 0.9f}},    {0x128e51a, {Scale::Push, -272.0f, 0.85f}},
    {0x6d7de5, {Scale::Pull, -1.8f, 0.6f}},   {0x6d7dd9, {Scale::PullTime, -0.6f, 0.6f}},
});
constexpr u32 ReadBytes = 8;
constexpr u32 DisplacementOffset = 4;

// Constants only these steps read: operands in the code, and tables.
constexpr auto Places = std::to_array<Read>({
    {0x1452588, {Scale::Blend, 0.1f}},
    {0x145258c, {Scale::Blend, 0.05f}},
    {0x19e8370, {Scale::Blend, 0.03f}},
    {0x19e8378, {Scale::Blend, 0.04f}},
});

// A byte of the code that steps a frame counter, and the byte that makes it keep its value: an
// increment, decrement or subtraction becomes a test, an offset of 1 becomes 0, a store becomes a
// load, and a branch around a decrement is always taken. The sample rings of a touch take two bytes
// each, a jump over the new sample.
struct Counter {
    u32 address;
    u8 running;
    u8 held;
};
constexpr auto Counters = std::to_array<Counter>({
    {0x597a3e, 0x29, 0x85},  {0x5d1169, 0x29, 0x85},  {0x5da936, 0x7e, 0xeb},
    {0x5e07ac, 0xff, 0x85},  {0x5e3ae1, 0x29, 0x85},  {0x603f1b, 0xff, 0x00},
    {0x60ba6b, 0xff, 0x85},  {0x610091, 0xff, 0x85},  {0x6100bf, 0xff, 0x85},
    {0x61d925, 0xff, 0x85},  {0x623b0c, 0xff, 0x85},  {0x64d372, 0xff, 0x85},
    {0x65722f, 0xff, 0x85},  {0x6a73e8, 0xff, 0x85},  {0x6c92be, 0xff, 0x85},
    {0x752187, 0xff, 0x85},  {0x759cb3, 0xff, 0x85},  {0x129384e, 0xff, 0x85},
    {0x129386a, 0xff, 0x85}, {0x129ba57, 0x01, 0x00}, {0x129d5b4, 0x01, 0x00},
    {0x129e497, 0x01, 0x00}, {0x129e4c9, 0x01, 0x00}, {0x129e501, 0x01, 0x00},
    {0x129e513, 0x01, 0x00}, {0x129e533, 0x01, 0x00}, {0x129e5a4, 0x01, 0x00},
    {0x129e5d1, 0x01, 0x00}, {0x12a05b7, 0x84, 0x81}, {0x12a05e9, 0xff, 0x85},
    {0x12a05fc, 0xff, 0x85}, {0x12a0638, 0xff, 0x85}, {0x12a0693, 0xff, 0x85},
    {0x12a06b7, 0xff, 0x85}, {0x12a06c4, 0xff, 0x85}, {0x12a06eb, 0x84, 0x81},
    {0x12a29b6, 0x01, 0x00}, {0x12a8188, 0xff, 0x85}, {0x12a818f, 0xff, 0x85},
    {0x12a81e3, 0x29, 0x85}, {0x12abaaa, 0x11, 0x10}, {0x12b1e65, 0x11, 0x10},
    {0x12c8300, 0x11, 0x10}, {0x12c95f9, 0x11, 0x10}, {0x58981a, 0x8b, 0xeb},
    {0x58981b, 0x83, 0x4c},  {0x5d0c0a, 0x8b, 0xeb},  {0x5d0c0b, 0x83, 0x4c},
    {0x5d92f1, 0x8b, 0xeb},  {0x5d92f2, 0x83, 0x4c},
});

// FUN_004709a0 draws a text viewer (the credits, the licence), in r14, and first moves its text
// (+0x90, a double) a step: 10 for a held button, up to 21 for the stick, then the viewer's own
// speed (+0x54) and the speed a touch left (+0xa8), of which each step keeps a share (+0x50). The
// instructions that add the steps, take the speed from a touch and keep its share.
constexpr Hooks::Entry ViewerUp{0x470b50, 8, {0xc5, 0xfb, 0x58, 0x05, 0xc8, 0x90, 0xfb, 0x00}};
constexpr Hooks::Entry ViewerDown{0x470ba1, 8, {0xc5, 0xfb, 0x58, 0x05, 0x7f, 0x90, 0xfb, 0x00}};
constexpr Hooks::Entry ViewerStick{0x470c48, 9, {0xc4, 0xc1, 0x7b, 0x58, 0x86, 0x90}};
constexpr Hooks::Entry ViewerTouch{0x470d24, 6, {0xc4, 0xc1, 0x6a, 0x59, 0x56, 0x4c}};
constexpr Hooks::Entry ViewerKeep{0x470d47, 6, {0xc4, 0xc1, 0x7a, 0x59, 0x46, 0x50}};
constexpr Hooks::Entry ViewerStep{0x470d79, 9, {0xc4, 0xc1, 0x7b, 0x58, 0x8e, 0x90}};
constexpr std::array ViewerSites{ViewerUp,    ViewerDown, ViewerStick,
                                 ViewerTouch, ViewerKeep, ViewerStep};
// The doubles -10 and 10, and the float 1.
constexpr u64 ViewerUpStep = 0x1429c20;
constexpr u64 ViewerDownStep = 0x1429c28;
constexpr u64 One = 0x1429be8;
constexpr size_t ViewerBytes = 1024;

// FUN_01239d80 reads the pad once a frame (the pad in rdi): its new states from scePadRead, then
// the buttons held (+0x7c), pressed (+0x80) and released (+0x84) since the last state, which the
// comics, menus and moves take. A read without a new state counts itself at +0x1ac and keeps the
// presses; states come every 4 ms, so above 250 fps one press counted in several frames. The
// count's increment and reset, and the stores of the presses and releases.
constexpr Hooks::Entry ReadPad{0x1239d80, 6, Hooks::FramePrologue};
constexpr std::array PadSites{
    Hooks::Entry{0x1239da9, 6, {0xff, 0x83, 0xac, 0x01, 0x00, 0x00}},
    Hooks::Entry{0x1239e71, 10, {0xc7, 0x83, 0xac, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}},
    Hooks::Entry{0x1239f04, 6, {0x89, 0x93, 0x80, 0x00, 0x00, 0x00}},
    Hooks::Entry{0x1239f0f, 7, {0x44, 0x89, 0x8b, 0x84, 0x00, 0x00, 0x00}},
};
constexpr u64 PadEmptyReads = 0x1ac;
constexpr u64 PadPressed = 0x80;

// FUN_006bfd90 steps the stasis field's holds once a frame, the field in rdi: 5 records of 0x1d0
// bytes, each in use while its byte +0x1c8 is set. Each step turns a held object by its record's
// turn, a quaternion at +0x150, so above 60 fps held objects spun faster.
constexpr Hooks::Entry HoldStep{0x6bfd90, 6, Hooks::FramePrologue};
constexpr u64 Holds = 5;
constexpr u64 HoldBytes = 0x1d0;
constexpr u64 HoldInUse = 0x1c8;
constexpr u64 HoldTurn = 0x150;
using HoldStepFunction = void PS4_SYSV_ABI (*)(u64 field);
using Turn = std::array<float, 4>;

// Where a constant is read: one float, or two for the instructions that take pairs.
struct Slot {
    float* values;
    u32 count;
    Constant constant;
};

u64 g_base = 0;
std::vector<Slot> g_slots;
bool g_held = false;
HoldStepFunction g_hold_step = nullptr;

u8* At(u64 address) {
    return reinterpret_cast<u8*>(g_base + address - CodeBase);
}

template <typename T>
T ReadAt(u64 address) {
    T value;
    std::memcpy(&value, At(address), sizeof(value));
    return value;
}

float Scaled(const Constant& constant, float t) {
    const float value = constant.value;
    const float keep = constant.keep;
    const float kept = std::pow(keep, t);
    switch (constant.scale) {
    case Scale::Step:
        return value * t;
    case Scale::Keep:
        return std::pow(value, t);
    case Scale::Blend:
        return 1.0f - std::pow(1.0f - value, t);
    case Scale::Divide:
        return 1.0f / (1.0f - std::pow(1.0f - 1.0f / value, t));
    case Scale::Push:
        return value * (1.0f - kept) / (1.0f - keep);
    case Scale::Pull:
        return value * ((1.0f - kept) / kept) / ((1.0f - keep) / keep);
    case Scale::PullTime:
        return value * ((1.0f - kept) / kept) / ((1.0f - keep) / keep) / t;
    }
    return value;
}

void PS4_SYSV_ABI OnFrameRate(u32, const Hooks::Arguments*, u64) {
    const float t = ReadAt<float>(FrameTicks);
    if (!(t > 0.0f)) {
        return;
    }
    for (const Slot& slot : g_slots) {
        std::fill_n(slot.values, slot.count, Scaled(slot.constant, t));
    }
    const bool held = ReadAt<u32>(Ticks) == 0;
    if (held == g_held) {
        return;
    }
    for (const Counter& counter : Counters) {
        *At(counter.address) = held ? counter.held : counter.running;
    }
    g_held = held;
}

// A read without a new state presses and releases nothing.
void PS4_SYSV_ABI OnReadPad(u32, const Hooks::Arguments* arguments, u64) {
    u8* const pad = reinterpret_cast<u8*>(arguments->rdi);
    s32 empty_reads;
    std::memcpy(&empty_reads, pad + PadEmptyReads, sizeof(empty_reads));
    if (empty_reads != 0) {
        std::memset(pad + PadPressed, 0, 2 * sizeof(u32));
    }
}

// The turn q taken t times: the same axis, t times the angle.
Turn TurnShare(const Turn& q, float t) {
    const float half = std::acos(std::clamp(q[3], -1.0f, 1.0f));
    const float sine = std::sin(half);
    if (sine < 1e-6f) {
        return q;
    }
    const float share = std::sin(half * t) / sine;
    return {q[0] * share, q[1] * share, q[2] * share, std::cos(half * t)};
}

// Each step turns a held object by the share of its turn the frame's time is. A record the step
// gives a new turn keeps it.
void PS4_SYSV_ABI OnHoldStep(u64 field) {
    const float t = ReadAt<float>(FrameTicks);
    std::array<Turn, Holds> turns{};
    std::array<Turn, Holds> shares{};
    std::array<bool, Holds> taken{};
    for (u64 i = 0; i < Holds && t > 0.0f; i++) {
        u8* const hold = reinterpret_cast<u8*>(field + i * HoldBytes);
        if (hold[HoldInUse] == 0) {
            continue;
        }
        std::memcpy(turns[i].data(), hold + HoldTurn, sizeof(Turn));
        shares[i] = TurnShare(turns[i], t);
        std::memcpy(hold + HoldTurn, shares[i].data(), sizeof(Turn));
        taken[i] = true;
    }
    g_hold_step(field);
    for (u64 i = 0; i < Holds; i++) {
        u8* const hold = reinterpret_cast<u8*>(field + i * HoldBytes);
        if (taken[i] && std::memcmp(hold + HoldTurn, shares[i].data(), sizeof(Turn)) == 0) {
            std::memcpy(hold + HoldTurn, turns[i].data(), sizeof(Turn));
        }
    }
}

// The constant an instruction of Reads reads, or nullptr when it is not the expected code.
const u8* Operand(const Read& read) {
    const u8* const site = At(read.address);
    if (site[0] != 0xc5 || (site[3] & 0xc7) != 0x05) {
        return nullptr;
    }
    return site + ReadBytes + ReadAt<s32>(read.address + DisplacementOffset);
}

bool IsExpected() {
    for (const Read& read : Reads) {
        const u8* const operand = Operand(read);
        if (!operand || std::memcmp(operand, &read.constant.value, sizeof(float)) != 0) {
            return false;
        }
    }
    for (const Read& place : Places) {
        if (std::memcmp(At(place.address), &place.constant.value, sizeof(float)) != 0) {
            return false;
        }
    }
    const auto matches = [](const Hooks::Entry& site) {
        return std::memcmp(At(site.address), site.bytes.data(), site.size) == 0;
    };
    if (!std::ranges::all_of(ViewerSites, matches) || !matches(ReadPad) ||
        !std::ranges::all_of(PadSites, matches)) {
        return false;
    }
    return std::ranges::all_of(
        Counters, [](const Counter& counter) { return *At(counter.address) == counter.running; });
}

// Scales a text viewer's steps by the frame's time in 60 Hz ticks.
void ScaleViewer(Xbyak::CodeGenerator& c, size_t capacity) {
    using namespace Xbyak::util;
    const auto at = [](u64 address) { return ptr[rip + static_cast<const void*>(At(address))]; };
    const auto replace = [&c, capacity](const Hooks::Entry& site, const auto& code) {
        const u8* const stub = c.getCurr();
        code();
        c.jmp(At(site.address + site.size), Xbyak::CodeGenerator::T_NEAR);
        (void)Hooks::Replace(g_base, site, c, capacity, stub);
    };
    const auto button = [&c, &at](u64 step) {
        c.vcvtss2sd(xmm1, xmm1, at(FrameTicks));
        c.vmulsd(xmm1, xmm1, at(step));
        c.vaddsd(xmm0, xmm0, xmm1);
    };
    const auto move = [&c, &at](const Xbyak::Xmm& position) {
        c.vcvtss2sd(xmm1, xmm1, at(FrameTicks));
        c.vmulsd(xmm0, xmm0, xmm1);
        c.vaddsd(position, xmm0, ptr[r14 + 0x90]);
    };
    replace(ViewerUp, [&] { button(ViewerUpStep); });
    replace(ViewerDown, [&] { button(ViewerDownStep); });
    replace(ViewerStick, [&] { move(xmm0); });
    replace(ViewerStep, [&] { move(xmm1); });
    // The touch moved the text as far as it went in the frame: its speed is that over the time.
    replace(ViewerTouch, [&] {
        c.vmulss(xmm2, xmm2, ptr[r14 + 0x4c]);
        c.vdivss(xmm2, xmm2, at(FrameTicks));
    });
    // max(1 - (1 - share) * t, 0): a share of 0.9 is 0.80 at 30 fps, where 0.9 ^ 2 is 0.81.
    replace(ViewerKeep, [&] {
        c.vmovss(xmm1, at(One));
        c.vsubss(xmm2, xmm1, ptr[r14 + 0x50]);
        c.vmulss(xmm2, xmm2, at(FrameTicks));
        c.vsubss(xmm1, xmm1, xmm2);
        c.vxorps(xmm2, xmm2, xmm2);
        c.vmaxss(xmm1, xmm1, xmm2);
        c.vmulss(xmm0, xmm0, xmm1);
    });
}

} // namespace

void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    if (!GamePatches::IsEnabled(GamePatches::HighFrameRatePatch, "", false)) {
        return;
    }
    g_base = module_base;
    if (!IsExpected()) {
        LOG_ERROR(Render_Vulkan, "GRRport: the frame steps are not the expected code");
        return;
    }
    // A constant takes 16 bytes, aligned for the instructions that read pairs; one more for the
    // alignment itself.
    constexpr size_t SlotBytes = 16;
    if (capacity - c.getSize() < (Reads.size() + 1) * SlotBytes + ViewerBytes ||
        Hooks::ObserveReturn(module_base, SetFrameRate, c, capacity, &OnFrameRate, 0) !=
            Hooks::Result::Chained) {
        LOG_ERROR(Render_Vulkan, "GRRport: no room for the frame steps");
        return;
    }
    c.align(SlotBytes);
    for (const Read& read : Reads) {
        if (g_slots.empty() || !(g_slots.back().constant == read.constant)) {
            auto* const values = reinterpret_cast<float*>(const_cast<u8*>(c.getCurr()));
            const std::array<float, 4> pair{read.constant.value, read.constant.value};
            c.db(reinterpret_cast<const u8*>(pair.data()), sizeof(pair));
            g_slots.push_back({values, 2, read.constant});
        }
        u8* const site = At(read.address);
        const auto displacement = static_cast<s32>(
            reinterpret_cast<const u8*>(g_slots.back().values) - (site + ReadBytes));
        std::memcpy(site + DisplacementOffset, &displacement, sizeof(displacement));
    }
    for (const Read& place : Places) {
        g_slots.push_back({reinterpret_cast<float*>(At(place.address)), 1, place.constant});
    }
    ScaleViewer(c, capacity);
    if (Hooks::ObserveReturn(module_base, ReadPad, c, capacity, &OnReadPad, 0) !=
        Hooks::Result::Hooked) {
        LOG_ERROR(Render_Vulkan, "GRRport: no room for the pad hook");
    }
    const void* original = nullptr;
    if (Hooks::Replace(module_base, HoldStep, c, capacity,
                       reinterpret_cast<const void*>(&OnHoldStep),
                       &original) == Hooks::Result::Hooked) {
        g_hold_step = reinterpret_cast<HoldStepFunction>(const_cast<void*>(original));
    } else {
        LOG_ERROR(Render_Vulkan, "GRRport: the stasis hold step is not the expected code");
    }
    LOG_INFO(Render_Vulkan, "GRRport: {} frame steps follow the frame time",
             Reads.size() + Places.size() + Counters.size() + ViewerSites.size() + 1);
}

} // namespace GrrPort::Grr::Steps
