// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <numbers>
#include <span>
#include <string_view>
#include <vector>

#include <xbyak/xbyak.h>

#include "common/logging/log.h"
#include "core/game_check/game_patches.h"
#include "core/recompiled/recompiled.h"
#include "graphics/grrport/grr/clock.h"
#include "graphics/grrport/grr/steps.h"
#include "graphics/grrport/hooks.h"

namespace GrrPort::Grr::Steps {

namespace {

using Clock::FrameTicks;
using Clock::Ticks;
using Xbyak::Operand;
// The clock gives a frame 50 ms at most.
constexpr u32 MaxTicks = 3;

// FUN_005eb2e0(fps) sets the game's frame time, once a frame. The patch puts its clock there, by
// a jump.
constexpr Hooks::Entry SetFrameRate{0x5eb2e0, 5, {0xe9}};
constexpr u64 FrameSeconds = 0x19e8434;
constexpr u64 FrameRate = 0x19e8438;

// Loads of the frame rate's address, or of the frame time's, for values that come out right at 60
// fps alone: a time in a node's name, the waits of two bosses' chases, how long a boss's shield
// holds, the steps of three bosses' bullets, of thrown shots and of a missile, a boss's jump, the
// push on broken pieces, the speeds of two volleys of a nevi (0x790705, 0x791640), the steps, 300
// at most, of the search for where a boss's segment lies on its path (0x4b88e9), and those of the
// sums of how far a blow will carry three kinds of nevi, who stay where they are when no floor is
// there (0x798c99, 0x7a2630, 0x7c3afc), how fast a thing must be to break what it hits (0x6ae261),
// and how far Kat leans into a turn, by the way left to it (0x6e3dd7). They read a 60 of the game's
// instead, or its 1/60.
constexpr auto RateReads =
    std::to_array<u32>({0x4b49f8, 0x4b62e1, 0x4bdde0, 0x4d51f6, 0x5152b0, 0x6b09a1, 0x79a3a2,
                        0x7a15b0, 0x7a9a44, 0x7b4359, 0x7bb1ff, 0x7c33a7, 0x790705, 0x791640,
                        0x4b88e9, 0x798c99, 0x7a2630, 0x7c3afc, 0x6ae261, 0x6e3dd7});
constexpr std::array<u8, 2> LoadAddress{0x48, 0x8d};
constexpr u32 LoadOperand = 3;
constexpr u32 LoadBytes = 7;
constexpr u64 Sixty = 0x1449cd0;
constexpr u64 Sixtieth = 0x1441c10;

// What a constant is for, and so how it follows the frame's time t.
enum class Scale : u8 {
    // Added in each frame: value * t.
    Step,
    // The square of a way in one frame: value * t * t.
    Square,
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
    // As Push and Pull, for the speed of a lifted touch, its way per frame or, above 60 fps, tick.
    Glide,
    Roll,
    // As Push, for a speed that is the way left to a target, half of which a 60 fps frame goes.
    Lag,
    // Random numbers added in each frame: value * sqrt(t), as the sum of t of them grows.
    Noise,
    // As Push, for a term the frame's time scales too.
    PushTime,
    // Multiplies the frame's time where a 60 fps frame's belongs: value / t.
    Rate,
    // Multiplies a push over the frame's time in one frame alone: what it adds there stays.
    Once,
    // The rest of the way of 60 fps, for Ways. Of a speed that moves something, then keeps a share
    // of itself (as Push), or first keeps it, then moves; and of one that a pull of value a second
    // changes before it moves something.
    Late,
    Early,
    Fall,
};

// What 1/60 s leaves of a speed that keeps 0.8 of itself in 1/30 s.
constexpr float Slows = 0.8944272f;

struct Constant {
    Scale scale;
    // At 60 fps.
    float value;
    // Push to Lag, PushTime, Late, Early: the share of the speed a 60 fps frame keeps.
    float keep = 0.0f;

    bool operator==(const Constant&) const = default;
};

struct Read {
    // Of the constant itself, or of an instruction that reads it relative to rip.
    u32 address;
    Constant constant;
};

// The instructions that read a constant other code shares, the ones of equal constants adjacent:
// each is c5, two bytes, a rip relative operand, then the displacement. The two of pi make radians
// of a random turn: of a rock that Raven holds, and of the place where a jellyfish circles Yunica.
// 0x68848e also serves the script function applyImpulseAndTorque, which no script calls.
constexpr auto Reads = std::to_array<Read>({
    {0x4e01d6, {Scale::Step, 3.1415927f}},    {0x4f171a, {Scale::Step, 3.1415927f}},
    {0x7143ad, {Scale::Step, 0.0015707964f}}, {0x4a77ab, {Scale::Step, 0.002f}},
    {0x6c15f2, {Scale::Step, 0.003f}},        {0x4a7821, {Scale::Step, 0.005f}},
    {0x5bdcd6, {Scale::Step, 0.5f}},          {0x5a81c1, {Scale::Step, -0.02f}},
    {0x5a81f6, {Scale::Step, -0.02f}},        {0x5a8226, {Scale::Step, -0.02f}},
    {0x5d35c6, {Scale::Step, -0.02f}},        {0x636532, {Scale::Step, -0.02f}},
    {0x636567, {Scale::Step, -0.02f}},        {0x636597, {Scale::Step, -0.02f}},
    {0x73f961, {Scale::Step, -0.02f}},        {0x5a81b7, {Scale::Step, 0.02f}},
    {0x5a81ec, {Scale::Step, 0.02f}},         {0x5a821c, {Scale::Step, 0.02f}},
    {0x5d3685, {Scale::Step, 0.02f}},         {0x68848e, {Scale::Step, 0.033333335f}},
    {0x636528, {Scale::Step, 0.02f}},         {0x63655d, {Scale::Step, 0.02f}},
    {0x63658d, {Scale::Step, 0.02f}},         {0x6c8fe3, {Scale::Step, 0.02f}},
    {0x6c8ffe, {Scale::Step, 0.02f}},         {0x6c92d3, {Scale::Step, 0.02f}},
    {0x6ef17c, {Scale::Step, 0.025f}},        {0x6ef184, {Scale::Step, 0.03f}},
    {0x61169c, {Scale::Step, -0.0375f}},      {0x6116d4, {Scale::Step, -0.0375f}},
    {0x6f087f, {Scale::Step, -0.05f}},        {0x61d958, {Scale::Step, 0.05f}},
    {0x63747e, {Scale::Step, 0.05f}},         {0x6374d4, {Scale::Step, 0.05f}},
    {0x71ae2b, {Scale::Step, 0.05f}},         {0x71aee1, {Scale::Step, 0.05f}},
    {0x76e823, {Scale::Step, 0.05f}},         {0x5cf84c, {Scale::Step, -0.1f}},
    {0x5cf910, {Scale::Step, -0.1f}},         {0x5e3b15, {Scale::Step, -0.1f}},
    {0x6dcfe5, {Scale::Step, -0.1f}},         {0x76e349, {Scale::Step, -0.1f}},
    {0x790245, {Scale::Step, -0.1f}},         {0x4aaedf, {Scale::Step, 0.1f}},
    {0x4b9dc1, {Scale::Step, 0.1f}},          {0x5cf77c, {Scale::Step, 0.1f}},
    {0x5e3e23, {Scale::Step, 0.1f}},          {0x690ccd, {Scale::Step, 0.1f}},
    {0x789304, {Scale::Step, 0.1f}},          {0x6e9bd5, {Scale::Step, 0.1f}},
    {0x7defd5, {Scale::Step, 0.15f}},         {0x5bdccc, {Scale::Step, 0.3f}},
    {0x61173c, {Scale::Step, 0.01f}},         {0x5bdb82, {Scale::Step, 0.01f}},
    {0x5bdef4, {Scale::Step, 0.01f}},         {0x77c721, {Scale::Step, -0.16f}},
    {0x48e995, {Scale::Push, 0.1f, 0.5f}},    {0x6c18af, {Scale::Step, -0.2f}},
    {0x6dd604, {Scale::Step, -0.2f}},         {0x6c18b7, {Scale::Step, -0.2f}},
    {0x77c68c, {Scale::Step, 0.2f}},          {0x6c14f3, {Scale::Step, 1.0f}},
    {0x6c14fd, {Scale::Step, 1.0f}},          {0x6d68c1, {Scale::Rate, -25.0f}},
    {0x4e0508, {Scale::Step, 5.0f}},          {0x4e0510, {Scale::Step, 5.0f}},
    {0x5d3800, {Scale::Keep, 0.5f}},          {0x5d38a8, {Scale::Keep, 0.5f}},
    {0x5d3950, {Scale::Keep, 0.5f}},          {0x79cae5, {Scale::Keep, 0.5f}},
    {0x79caed, {Scale::Keep, 0.5f}},          {0x5d379b, {Scale::Keep, 0.6f}},
    {0x5d37d8, {Scale::Keep, 0.6f}},          {0x5d3843, {Scale::Keep, 0.6f}},
    {0x5d3880, {Scale::Keep, 0.6f}},          {0x5d38eb, {Scale::Keep, 0.6f}},
    {0x5d3928, {Scale::Keep, 0.6f}},          {0x6d7df1, {Scale::Keep, 0.6f}},
    {0x79f255, {Scale::Keep, 0.6f}},          {0x79f25d, {Scale::Keep, 0.6f}},
    {0x128e412, {Scale::Keep, 0.6f}},         {0x5e1493, {Scale::Keep, 0.65f}},
    {0x5d39e7, {Scale::Keep, 0.8f}},          {0x690a45, {Scale::Keep, 0.8f}},
    {0x6c2572, {Scale::Keep, 0.8f}},          {0x6c257f, {Scale::Keep, 0.8f}},
    {0x78c7ba, {Scale::Keep, 0.8f}},          {0x5e1568, {Scale::Keep, 0.85f}},
    {0x76805f, {Scale::Keep, 0.85f}},         {0x76806e, {Scale::Keep, 0.85f}},
    {0x7692b7, {Scale::Keep, 0.85f}},         {0x7692c6, {Scale::Keep, 0.85f}},
    {0x76d47f, {Scale::Keep, 0.85f}},         {0x76d48c, {Scale::Keep, 0.85f}},
    {0x128e53c, {Scale::Keep, 0.85f}},        {0x48a074, {Scale::Keep, 0.9f}},
    {0x48a0c4, {Scale::Keep, 0.9f}},          {0x5bdb69, {Scale::Keep, 0.9f}},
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
    {0x6d4b78, {Scale::Blend, 0.06f}},        {0x48a06c, {Scale::Blend, 0.1f}},
    {0x48a0f1, {Scale::Blend, 0.1f}},         {0x50b9a1, {Scale::Blend, 0.1f}},
    {0x50b9d8, {Scale::Blend, 0.1f}},         {0x4d0a60, {Scale::Blend, 0.1f}},
    {0x7c0804, {Scale::Blend, 0.1f}},         {0x4d3ceb, {Scale::Blend, 0.1f}},
    {0x6e1b50, {Scale::Blend, 0.1f}},         {0x7c0e6d, {Scale::Blend, 0.1f}},
    {0x7c6c42, {Scale::Blend, 0.1f}},         {0x7c6c52, {Scale::Blend, 0.1f}},
    {0x7976d0, {Scale::Blend, 0.100000024f}}, {0x7976d8, {Scale::Blend, 0.100000024f}},
    {0x5db673, {Scale::Blend, 0.2f}},         {0x4aa3f1, {Scale::Blend, 0.25f}},
    {0x1286945, {Scale::Blend, 0.25f}},       {0x1286a0d, {Scale::Blend, 0.25f}},
    {0x129a265, {Scale::Blend, 0.25f}},       {0x129a32d, {Scale::Blend, 0.25f}},
    {0x6d432c, {Scale::Blend, 0.3f}},         {0x6d434e, {Scale::Blend, 0.3f}},
    {0x5db99f, {Scale::Blend, 0.3f}},         {0x5dbae7, {Scale::Blend, 0.3f}},
    {0x5dbbee, {Scale::Blend, 0.3f}},         {0x6eca08, {Scale::Blend, 0.3f}},
    {0x6eca10, {Scale::Blend, 0.3f}},         {0x6ecb52, {Scale::Blend, 0.3f}},
    {0x6ece5b, {Scale::Blend, 0.3f}},         {0x12969cf, {Scale::Blend, 0.3f}},
    {0x79f26d, {Scale::Blend, 0.4f}},         {0x79f27d, {Scale::Blend, 0.4f}},
    {0x4b8335, {Scale::Blend, 0.5f}},         {0x4c3cde, {Scale::Blend, 0.5f}},
    {0x5e0807, {Scale::Blend, 0.5f}},         {0x5e1372, {Scale::Blend, 0.5f}},
    {0x5e1452, {Scale::Blend, 0.5f}},         {0x128e48b, {Scale::Blend, 0.5f}},
    {0x79cafd, {Scale::Blend, 0.5f}},         {0x79cb0d, {Scale::Blend, 0.5f}},
    {0x4a246b, {Scale::Blend, 0.5f}},         {0x4a2413, {Scale::Keep, 0.5f}},
    {0x4a2080, {Scale::Blend, 0.8f}},         {0x4a2088, {Scale::Blend, 0.8f}},
    {0x4b831a, {Scale::Divide, 2.0f}},        {0x4c3cc3, {Scale::Divide, 2.0f}},
    {0x6f09d2, {Scale::Step, 0.4f}},          {0x6f09da, {Scale::Step, 0.4f}},
    {0x6c25b7, {Scale::Push, 10.0f, 0.8f}},   {0x6c25bf, {Scale::Push, 10.0f, 0.8f}},
    {0x49695c, {Scale::Lag, 1.0f, 0.65f}},    {0x5e1516, {Scale::Glide, 1.0f, 0.85f}},
    {0x496974, {Scale::Roll, 1.0f, 0.9f}},    {0x128e51a, {Scale::Glide, -272.0f, 0.85f}},
    {0x6d7de5, {Scale::Pull, -1.8f, 0.6f}},   {0x6d7dd9, {Scale::PullTime, -0.6f, 0.6f}},
    {0x6c2a16, {Scale::Step, -3.0f}},         {0x63b96d, {Scale::Step, -3.0f}},
    {0x63b99b, {Scale::Step, -3.0f}},         {0x640d07, {Scale::Step, -3.0f}},
    {0x6c2e6a, {Scale::Step, -5.0f}},         {0x63d6e6, {Scale::Step, 3.0f}},
    {0x510320, {Scale::Square, 0.01f}},
});

// As Reads, by the 60 Hz ticks that ended in the frame: FUN_004a2670 shakes the camera by random
// numbers while Kat homes in on a target, and FUN_006c0c40 adds random steps to the place of what
// the stasis field just caught.
constexpr auto TickReads = std::to_array<Read>({
    {0x4a282a, {Scale::Noise, 0.017453292f}},
    {0x4a2bdf, {Scale::Blend, 0.2f}},
    {0x4a2c4c, {Scale::Blend, 0.2f}},
    {0x4a2d0d, {Scale::Blend, 0.2f}},
    {0x4a2c1f, {Scale::Keep, 0.8f}},
    {0x4a2c73, {Scale::Keep, 0.8f}},
    {0x6c0d81, {Scale::Noise, 0.05f}},
    {0x6c0d89, {Scale::Noise, 0.05f}},
});
constexpr u32 ReadBytes = 8;
constexpr u32 DisplacementOffset = 4;

// Constants only these steps read: operands in the code, and tables. They move the debris of a
// special attack, the camera of another one, a cat, what the stasis field throws, Kat's feet, the
// noise of a town, and people: out of view, in talks, fading and dropped. The last six: how fast
// the camera follows a fall, the push at the end of a drift and the one to the side in a slide, and
// how the last boss is thrown back and turns.
constexpr auto Places = std::to_array<Read>({
    {0x142b354, {Scale::Step, 1.5f}},           {0x142b410, {Scale::Step, 1.5f}},
    {0x142b414, {Scale::Step, 1.5f}},           {0x142c3cc, {Scale::Step, 0.03f}},
    {0x142c3e0, {Scale::Keep, 0.92f}},          {0x142c3e4, {Scale::Blend, 0.08f}},
    {0x1433860, {Scale::Keep, 0.9f}},           {0x14338ac, {Scale::Keep, 0.9f}},
    {0x14338b0, {Scale::Blend, 0.1f}},          {0x14338b8, {Scale::Step, 0.0001f}},
    {0x14338bc, {Scale::Step, 0.15f}},          {0x1433908, {Scale::Keep, 0.9f}},
    {0x143390c, {Scale::Blend, 0.1f}},          {0x144f9f0, {Scale::Keep, 0.9f}},
    {0x144f9f4, {Scale::Blend, 0.1f}},          {0x1451ee0, {Scale::Step, 0.2f}},
    {0x1451ee4, {Scale::Step, -0.2f}},          {0x1452498, {Scale::Keep, 0.92f}},
    {0x145249c, {Scale::Blend, 0.08f}},         {0x14524ac, {Scale::Keep, 0.96f}},
    {0x14524b0, {Scale::Blend, 0.04f}},         {0x1452588, {Scale::Blend, 0.1f}},
    {0x145258c, {Scale::Blend, 0.05f}},         {0x14589a0, {Scale::Step, -0.04f}},
    {0x14589a4, {Scale::Step, 0.04f}},          {0x1458cfc, {Scale::Step, 0.06f}},
    {0x1458d00, {Scale::Step, 0.16f}},          {0x1458d1c, {Scale::Keep, 0.85f}},
    {0x1458d20, {Scale::Blend, 0.15f}},         {0x1463644, {Scale::Step, 0.1782f}},
    {0x1463648, {Scale::Step, 0.02f}},          {0x14636d0, {Scale::Step, 0.0069813174f}},
    {0x14636d4, {Scale::Step, -0.0069813174f}}, {0x14639a4, {Scale::Step, 0.03f}},
    {0x14639ac, {Scale::Step, -0.03f}},         {0x1463edc, {Scale::Step, 0.01f}},
    {0x1463f40, {Scale::Keep, 0.8f}},           {0x1463f44, {Scale::Keep, 0.8f}},
    {0x1463f48, {Scale::Keep, 0.8f}},           {0x1463f4c, {Scale::Keep, 0.8f}},
    {0x14640c8, {Scale::Step, 0.16f}},          {0x14640cc, {Scale::Step, 0.06f}},
    {0x14640d0, {Scale::Keep, 0.425f}},         {0x14640d4, {Scale::Keep, 0.85f}},
    {0x14643b0, {Scale::Step, 0.01f}},          {0x14645b0, {Scale::Step, 0.01f}},
    {0x14645b4, {Scale::Step, 0.01f}},          {0x14649b0, {Scale::Step, 0.16f}},
    {0x19e8370, {Scale::Blend, 0.03f}},         {0x19e8378, {Scale::Blend, 0.04f}},
    {0x1441be0, {Scale::Blend, 0.45f}},         {0x142bff8, {Scale::Rate, 30.0f}},
    {0x142c8c4, {Scale::Once, 5.0f}},           {0x1461d10, {Scale::Rate, 30.0f}},
    {0x1461f84, {Scale::Step, 0.03490659f}},    {0x1461f88, {Scale::Step, -0.03490659f}},
});

// A state's step makes a person's speed (+0x200), which then moves the body: the way is the sum of
// the frames' speeds. Where the speed changes, that of a 60 fps frame's start or end is not its
// mean, so in shorter frames blows threw 5% less far and Kat's lunges fell 7% short. The steps
// where that shows: after the store of the speed's height comes the rest of the way of 60 fps, made
// from the speed at base + part, or from the direction of a pull there and its strength at rax +
// strength. Those of one store are adjacent.
struct Way {
    u32 store;
    // The person, the register of the height, which is free then, and the base.
    Operand::Code person;
    u8 height;
    Operand::Code base;
    s32 part;
    Constant rest;
    s32 strength = 0;
};
constexpr auto Ways = std::to_array<Way>({
    // Kat: hit, and thrown (with her pull along her up).
    {0x772b59, Operand::RBX, 1, Operand::RAX, 0, {Scale::Late, 1.0f, Slows}},
    {0x7709d6, Operand::R13, 0, Operand::RAX, 0, {Scale::Early, 1.0f, 0.95f}},
    {0x7709d6, Operand::R13, 0, Operand::R13, 0x33d0, {Scale::Fall, 1.0f}, 0x50},
    // Her combo, counter and jump kick, the stasis field in flight, the black hole, the typhoon.
    {0x768050, Operand::RBX, 1, Operand::R12, 0x50, {Scale::Late, 1.0f, 0.85f}},
    {0x7692a8, Operand::RBX, 1, Operand::R12, 0x30, {Scale::Late, 1.0f, 0.85f}},
    {0x76d472, Operand::RBX, 0, Operand::RCX, 0x30, {Scale::Late, 1.0f, 0.85f}},
    {0x77730d, Operand::R13, 0, Operand::R13, 0x920, {Scale::Late, 1.0f, 0.9f}},
    {0x77730d, Operand::R13, 0, Operand::RAX, 0x10, {Scale::Late, 1.0f, 0.95f}},
    {0x6f0a94, Operand::R12, 0, Operand::R12, 0x920, {Scale::Late, 1.0f, 0.95f}},
    {0x782e8e, Operand::R14, 3, Operand::R14, 0x920, {Scale::Late, 1.0f, 0.92f}},
    {0x782e8e, Operand::R14, 3, Operand::RAX, 0, {Scale::Late, 1.0f, 0.9f}},
    // A nevi that is thrown back, and its hop; three bosses; the spider's leap.
    {0x78789e, Operand::R15, 0, Operand::RBX, 0x30, {Scale::Late, 1.0f, Slows}},
    {0x78789e, Operand::R15, 0, Operand::RBX, 0x50, {Scale::Fall, 27.0f}},
    {0x799111, Operand::R14, 0, Operand::RBX, 0x10, {Scale::Late, 1.0f, Slows}},
    {0x7a28cd, Operand::R15, 0, Operand::RBX, 0x10, {Scale::Late, 1.0f, Slows}},
    {0x7c3d15, Operand::RBX, 0, Operand::R15, 0x10, {Scale::Late, 0.5f, Slows}},
    {0x7a4012, Operand::R15, 1, Operand::R14, 0x20, {Scale::Fall, -1.0f}},
});
constexpr s32 PersonSpeed = 0x200;

// vmovss [person + 0x208], height.
constexpr Hooks::Entry HeightStore(const Way& way) {
    const u8 height = static_cast<u8>(way.height << 3);
    const u8 person = way.person & 7;
    const u8 mode = static_cast<u8>(0x80 | height | person);
    if (way.person < Operand::R8) {
        return {way.store, 8, {0xc5, 0xfa, 0x11, mode, 0x08, 0x02}};
    }
    if (way.person == Operand::R12) {
        return {way.store, 10, {0xc4, 0xc1, 0x7a, 0x11, mode, 0x24, 0x08, 0x02}};
    }
    return {way.store, 9, {0xc4, 0xc1, 0x7a, 0x11, mode, 0x08, 0x02}};
}

// A byte of the code that steps a frame counter, and the byte that makes it keep its value: an
// increment, decrement or subtraction becomes a test, an offset of 1 or -1 the frame's ticks (all
// of these counts are compared by order, so that a step of 2 misses no end), a branch around a
// decrement or a roll of the dice is always taken, and a time that must pass is out of reach. The
// sample rings of a touch take two bytes each, a jump over the new sample. So do the two crowds'
// switches on what Kat does: they leave out her attack, which lasts many frames and has each person
// near it roll the dice. And so do their people who run away, who have a chance of 3% in each frame
// to break off with another animation (0x749092, 0x7ee88c). One who waits for company (0x7eba02)
// goes on after 256 frames: two branches to those counts, which start at 0, lead past them. The
// last four: how long a menu keeps a picture out of view, when the lines of its tabs appear, how
// long Kat has touched the crowd (12 frames throw a person down) and how long it lets her through.
struct Counter {
    u32 address;
    u8 running;
    u8 held;
};
constexpr auto Counters = std::to_array<Counter>({
    {0x597a3e, 0x29, 0x85},  {0x5d1169, 0x29, 0x85},  {0x5da936, 0x7e, 0xeb},
    {0x603f1b, 0xff, 0x00},  {0x65722f, 0xff, 0x85},  {0x129ba57, 0x01, 0x00},
    {0x129d5b4, 0x01, 0x00}, {0x129e497, 0x01, 0x00}, {0x129e4c9, 0x01, 0x00},
    {0x129e501, 0x01, 0x00}, {0x129e513, 0x01, 0x00}, {0x129e533, 0x01, 0x00},
    {0x129e5a4, 0x01, 0x00}, {0x129e5d1, 0x01, 0x00}, {0x12a05b7, 0x84, 0x81},
    {0x12a06eb, 0x84, 0x81}, {0x12a29b6, 0x01, 0x00}, {0x12a8188, 0xff, 0x85},
    {0x58981a, 0x8b, 0xeb},  {0x58981b, 0x83, 0x4c},  {0x5d0c0a, 0x8b, 0xeb},
    {0x5d0c0b, 0x83, 0x4c},  {0x5d92f1, 0x8b, 0xeb},  {0x5d92f2, 0x83, 0x4c},
    {0x6dd74f, 0x86, 0x81},  {0x6f0cfd, 0x00, 0x7f},  {0x777244, 0x7f, 0x71},
    {0x782db1, 0x8f, 0x81},  {0x12a59a4, 0x75, 0xeb}, {0x7ed1dc, 0xff, 0x00},
    {0x12a5ac1, 0x75, 0xeb}, {0x12a5ac2, 0x02, 0x6e}, {0x73d84c, 0x05, 0x00},
    {0x73d84e, 0x87, 0x8e},  {0x7e036c, 0x05, 0x00},  {0x7e036e, 0x87, 0x8e},
    {0x749092, 0x74, 0xeb},  {0x7ee88c, 0x74, 0xeb},  {0x7eba02, 0xc7, 0x4c},
    {0x7eba03, 0x00, 0x01},  {0x7eba0a, 0xbf, 0x44},  {0x7eba0b, 0x00, 0x01},
    {0x40d379, 0xff, 0x85},  {0x6054c0, 0xff, 0x85},  {0x7d9b21, 0xff, 0x89},
    {0x7d9bbc, 0xff, 0x00},
});

// The code of other frame counters, which moves to a stub: the instruction at step, of size bytes,
// runs once for each 60 Hz tick of the frame, the rest once. Between the ticks of a frame, end
// compares a count with its last value, if the game looks for just that value or draws the count.
struct Repeat {
    Hooks::Entry site;
    u8 step;
    u8 size;
    std::string_view end;
};
constexpr auto Repeats = std::to_array<Repeat>({
    // The map: its zoom, the name of an area, and how long each part of a double tap takes.
    {{0x5e07ac, 10, {0xff, 0xc0, 0x41, 0x89, 0x84, 0x24, 0xcc, 0x01}}, 0, 2},
    {{0x5e3ae1, 9, {0x29, 0xce, 0x41, 0x89, 0xb7, 0xe8, 0x02}}, 0, 2},
    {{0x5da938, 9, {0xff, 0xc8, 0x41, 0x89, 0x87, 0x54, 0x01}}, 0, 2, "\x85\xc0"},
    {{0x5d927f, 6, {0x41, 0xff, 0x04, 0x24, 0x84, 0xc0}}, 0, 4},
    // The stick on the map: how long it is held for the next icon.
    {{0x632bc1, 5, {0xff, 0xc0, 0x45, 0x31, 0xed}}, 0, 2},
    // Held buttons in the gallery, the costumes and four more menus.
    {{0x6100bf, 6, {0xff, 0xc1, 0x41, 0x89, 0x4d, 0x58}}, 0, 2},
    {{0x752187, 9, {0xff, 0xc2, 0x41, 0x89, 0x97, 0x88, 0x01}}, 0, 2},
    {{0x60ba63, 11, {0x48, 0x89, 0x85, 0xf0, 0xf4, 0xff, 0xff, 0x41, 0xff, 0x47, 0x58}},
     7,
     4,
     "\x41\x83\x7f\x58\x0b"},
    {{0x623b04, 11, {0x48, 0x89, 0x85, 0xf0, 0xf6, 0xff, 0xff, 0x41, 0xff, 0x47, 0x58}},
     7,
     4,
     "\x41\x83\x7f\x58\x0b"},
    {{0x64d371, 5, {0x41, 0xff, 0x44, 0x24, 0x58}}, 0, 5, "\x41\x83\x7c\x24\x58\x0b"},
    {{0x759cb3, 8, {0xff, 0x40, 0x58, 0xc5, 0xfa, 0x10, 0x43, 0x70}}, 0, 3, "\x83\x78\x58\x0a"},
    // The finishing attack's prompt, the pause between contacts, a person's new state.
    {{0x129384e, 9, {0xff, 0xc8, 0x41, 0x89, 0x85, 0x9c, 0x01}}, 0, 2, "\x85\xc0"},
    {{0x129386a, 9, {0xff, 0xc1, 0x41, 0x89, 0x8d, 0x9c, 0x01}}, 0, 2, "\x39\xc1"},
    {{0x51b1d5, 8, {0xff, 0xc8, 0x89, 0x83, 0x14, 0x08}}, 0, 2},
    {{0x7e3874, 9, {0xfe, 0xc2, 0x41, 0x88, 0x97, 0xf6}}, 0, 2},
    // The captions: how far a line has faded in or out, of 15, and its waits.
    {{0x12a05bc, 8, {0xff, 0xc8, 0x89, 0x83, 0xc4}}, 0, 2, "\x85\xc0"},
    {{0x12a05e9, 8, {0xff, 0xc0, 0x89, 0x83, 0xc4}}, 0, 2, "\x83\xf8\x0f"},
    {{0x12a05fc, 8, {0xff, 0xc0, 0x89, 0x83, 0xc8}}, 0, 2, "\x83\xf8\x0f"},
    {{0x12a0638, 8, {0xff, 0xc0, 0x89, 0x83, 0xc8}}, 0, 2, "\x83\xf8\x1e"},
    {{0x12a0693, 5, {0xff, 0xc6, 0x89, 0x72, 0x08}}, 0, 2, "\x83\xfe\x1e"},
    {{0x12a06b7, 5, {0xff, 0xc6, 0x89, 0x72, 0x04}}, 0, 2, "\x83\xfe\x0f"},
    {{0x12a06c4, 5, {0xff, 0xc6, 0x89, 0x72, 0x08}}, 0, 2, "\x83\xfe\x0f"},
    {{0x12a06f0, 5, {0xff, 0xce, 0x89, 0x72, 0x04}}, 0, 2, "\x85\xf6"},
    // How long the gem counter stays and its slide, half of the way left a tick (xmm2 is halved and
    // added), and the steps and the music of a challenge's result.
    {{0x12a5a6f, 8, {0x41, 0xff, 0x8c, 0x24, 0x5c, 0x01}}, 0, 8},
    {{0x12a5ad1, 8, {0xc5, 0xea, 0x59, 0xd3, 0xc5, 0xf2, 0x58, 0xca}}, 0, 8},
    {{0x12a818e, 7, {0x41, 0xff, 0x87, 0xdc}}, 0, 7},
    {{0x12a81e3, 9, {0x29, 0xc8, 0x41, 0x89, 0x87, 0xe0}}, 0, 2},
    // How long the beam of the boss Nushi stays short.
    {{0x12699ed, 7, {0x41, 0xff, 0x85, 0x60, 0x01}}, 0, 7},
});
// Counts at fixed addresses: how long a movie has played before it can be skipped, the waits
// around a movie and before a picture grows in the gallery, and a camera's soft start.
struct FixedCount {
    Hooks::Entry site;
    u64 count;
    s32 step;
};
constexpr auto FixedCounts = std::to_array<FixedCount>({
    {{0x6a73e8, 6, {0xff, 0x05, 0xee, 0x4d, 0xc5, 0x01}}, 0x22fc1dc, 1},
    {{0x610091, 6, {0xff, 0x05, 0xe1, 0x14, 0xcd, 0x01}}, 0x22e1578, 1},
    {{0x61d925, 6, {0xff, 0x0d, 0x69, 0x3c, 0xcc, 0x01}}, 0x22e1594, -1},
    {{0x6c92be, 8, {0xff, 0xc0, 0x89, 0x05, 0xe6, 0xf5, 0xc3, 0x01}}, 0x23088ac, 1},
});

// The game's byte, then one for frames of 1, 2 and 3 ticks: the odds of six rolls of the dice, for
// as many camera shakes and people who stop running as at 60 fps (a new shake drops one that still
// waits), and three branches on one value of a challenge's count, which take all up to it instead.
// The last 14 make whole 1/75000 s of a frame's seconds for animations and other clocks: rounded
// (vcvtss2si), not cut, as that lost half of one in each frame, 0.7% at 1000 fps.
struct ByTicks {
    u32 address;
    std::array<u8, MaxTicks + 1> bytes;
};
constexpr auto TickBytes = std::to_array<ByTicks>({
    {0x6dd75e, {6, 6, 5, 4}},
    {0x6f0d0e, {10, 10, 6, 4}},
    {0x777243, {3, 3, 6, 8}},
    {0x782daf, {3, 3, 6, 8}},
    {0x7490a9, {2, 2, 5, 8}},
    {0x7ee8a3, {2, 2, 5, 8}},
    {0x12a8218, {0x85, 0x8f, 0x8f, 0x8f}},
    {0x12a8bc1, {0x75, 0x7f, 0x7f, 0x7f}},
    {0x12a8d6e, {0x75, 0x7f, 0x7f, 0x7f}},
    {0x423a96, {0x2c, 0x2d, 0x2d, 0x2d}},
    {0x4ad227, {0x2c, 0x2d, 0x2d, 0x2d}},
    {0x51b007, {0x2c, 0x2d, 0x2d, 0x2d}},
    {0x529772, {0x2c, 0x2d, 0x2d, 0x2d}},
    {0x54dd92, {0x2c, 0x2d, 0x2d, 0x2d}},
    {0x561dda, {0x2c, 0x2d, 0x2d, 0x2d}},
    {0x572499, {0x2c, 0x2d, 0x2d, 0x2d}},
    {0x572807, {0x2c, 0x2d, 0x2d, 0x2d}},
    {0x6c6eb7, {0x2c, 0x2d, 0x2d, 0x2d}},
    {0x6cb227, {0x2c, 0x2d, 0x2d, 0x2d}},
    {0x713074, {0x2c, 0x2d, 0x2d, 0x2d}},
    {0x717391, {0x2c, 0x2d, 0x2d, 0x2d}},
    {0x727532, {0x2c, 0x2d, 0x2d, 0x2d}},
    {0x730d0e, {0x2c, 0x2d, 0x2d, 0x2d}},
});

// Four texts of questions fade by 0.255 - (alpha - 0.5)^2 a frame: the stores of the new alpha.
constexpr Hooks::Entry FadeChoice{0x12abaa7, 7, {0xc4, 0xc1, 0x7a, 0x11, 0x44, 0x24, 0x24}};
constexpr Hooks::Entry FadeQuestion{0x12b1e63, 5, {0xc5, 0xfa, 0x11, 0x43, 0x24}};
constexpr Hooks::Entry FadeThird{0x12c82fe, 5, {0xc5, 0xfa, 0x11, 0x43, 0x1c}};
constexpr Hooks::Entry FadeFourth{0x12c95f7, 5, {0xc5, 0xfa, 0x11, 0x43, 0x1c}};
constexpr u64 FadeMiddle = 0x143ea94;
constexpr u64 FadeMost = 0x143ea98;
// The number of gems shown (at rbx) runs to the real one (r15d) by 1 + the way left / 127 a frame.
constexpr Hooks::Entry GemCount{0x12a59a6, 7, {0x8b, 0x03, 0x89, 0xc1, 0x44, 0x29, 0xf9}};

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
// FUN_005bdb10 does the same to the list of the rankings (in r15), whose speed is in steps of a
// frame. The store of a touch's speed.
constexpr Hooks::Entry ListTouch{0x5bdc03, 9, {0xc4, 0xc1, 0x7a, 0x11, 0x8f, 0x4c, 0x01}};
// The doubles -10 and 10, and the float 1.
constexpr u64 ViewerUpStep = 0x1429c20;
constexpr u64 ViewerDownStep = 0x1429c28;
constexpr u64 One = 0x1429be8;

// FUN_012af6d0 takes each frame's time from a challenge's clock, in whole 1/3000 s: it lost the
// rest, a seventh of the time at 1000 fps. The multiplication that makes the count, in xmm0.
constexpr Hooks::Entry ChallengeTime{0x12af869, 8, {0xc5, 0xfa, 0x59, 0x05, 0x27, 0xf0, 0x18}};
constexpr s32 ChallengeTicks = 3000 / 60;

// FUN_007a0870 moves a boss (its jump in rbx) by a speed (+0x40) and pull (+0x30) per 60 Hz tick,
// from its place (+0x10). The start of that step; the code after it takes the new place in xmm0 and
// its height in xmm3 and on the stack.
constexpr Hooks::Entry JumpStep{0x7a0b38, 5, {0xc5, 0xf8, 0x28, 0x43, 0x10}};
constexpr u64 JumpStepBytes = 60;

// FUN_00719850 moves a train, lift, ship or robot of the rails (in rdi) once a frame. It keeps its
// speed, top speed, push and brake per frame, made from the top speed in km/h (+0x30) and the time
// of the frame that placed it.
constexpr Hooks::Entry MoveCart{0x719850, 6, Hooks::FramePrologue};
constexpr u64 CartSpeed = 0x20;
constexpr u64 CartKilometres = 0x30;
// The last half metre to a stop: the brake in xmm1 is also the slowest speed.
constexpr Hooks::Entry CartStop{
    0x71af51, 11, {0xc4, 0xc1, 0x7a, 0x10, 0x4c, 0x24, 0x2c, 0xc5, 0xfa, 0x5c, 0xc1}};
// FUN_007318f0 gives a robot (rdi) its cart's speed, which its step takes per 60 Hz tick.
constexpr Hooks::Entry RobotSpeed{0x7318f0, 8, {0xc5, 0xfa, 0x11, 0x87, 0xe0, 0x0a}};

// FUN_00771650 lets Kat (rbx), thrown to the ground, bounce and fall again: each step takes 1 m/s
// along her up (+0x33d0) from her speed, the pull of 60 fps. The instructions that make that step,
// in xmm0 and xmm1.
constexpr Hooks::Entry BouncePull{0x7716c5, 8, {0xc5, 0xf8, 0x59, 0x05, 0x63, 0xa1, 0xce, 0x00}};
constexpr u64 BouncePullBytes = 24;
// Its last bounce comes after that step: at 60 fps she moves by the whole speed of the bounce for a
// tick before the next pull. The call of FUN_00771ac0, which bounces her or lets her lie, and its
// jump. She is in the air while her footing is 2.
constexpr Hooks::Entry LastBounce{0x771822, 5, {0x31, 0xf6, 0x48, 0x89, 0xdf}};
constexpr u64 LastBounceBytes = 72;
constexpr u64 BounceKat = 0x771ac0;
constexpr u32 Footing = 0x8c8;
constexpr u32 PersonUp = 0x33d0;
constexpr u32 UpHeight = 0x33d8;

// The strength of the shake of FUN_004a2670 is how far Kat moved in the frame (xmm4, xmm5).
constexpr Hooks::Entry ShakeStrength{0x4a27be, 8, {0xc5, 0xda, 0x59, 0xdc, 0xc5, 0xea, 0x59, 0xd2}};

// FUN_004b64d0 adds a pull (+0x250) to the speed of a boss's arcing shot (rbx), and FUN_004d55e0
// turns a missile (rbx) toward Kat by a share (+0x160) of the way; then both add the speed to the
// place, once a frame. Speeds are per 60 Hz tick, as Sixty makes them.
constexpr Hooks::Entry ArcPull{0x4b652b, 8, {0xc5, 0xf0, 0x58, 0x83, 0x50, 0x02}};
constexpr u64 ArcPullBytes = 21;
constexpr Hooks::Entry ArcMove{0x4b658e, 5, {0xc5, 0xf8, 0x58, 0x45, 0xd0}};
constexpr Hooks::Entry MoveMissile{0x4d55e0, 6, Hooks::FramePrologue};
constexpr u64 MissileShare = 0x160;
constexpr Hooks::Entry MissileTurn{0x4d58b4, 8, {0xc5, 0xfa, 0x10, 0x8b, 0x60, 0x01}};
constexpr Hooks::Entry MissileMove{0x4d5982, 5, {0xc4, 0xc1, 0x70, 0x58, 0xc8}};
constexpr u64 MoveBytes = 10;

// FUN_00513470, FUN_00513840 and FUN_00514140 turn three kinds of shots about themselves once a
// frame, by a quaternion in the shot: one degree, or 169 for a boss's bullets. Where they load it
// whole and its upper half again.
constexpr Hooks::Entry TurnStraight{0x513470, 6, Hooks::FramePrologue};
constexpr Hooks::Entry TurnHoming{0x513840, 6, Hooks::FramePrologue};
constexpr Hooks::Entry TurnThrown{0x514140, 6, Hooks::FramePrologue};
constexpr Hooks::Entry SpinStraight{0x5135e9, 10, {0xc4, 0xc1, 0x79, 0x6f, 0x8c, 0x24, 0x60, 0x02}};
constexpr Hooks::Entry SpinHoming{0x5139b9, 10, {0xc4, 0xc1, 0x79, 0x6f, 0x8c, 0x24, 0x80, 0x02}};
constexpr Hooks::Entry SpinThrown{0x5142b9, 10, {0xc4, 0xc1, 0x79, 0x6f, 0x8c, 0x24, 0x60, 0x02}};
constexpr u64 SpinBytes = 20;

// FUN_0053d2e0 shakes a person that was hit along the blow, FUN_006b8b20 an object, by a sine over
// the time left (here in eax) of the shake's time (off rbx). Of its up to 37 swings a second, 60
// fps shows a few points: for Kat, who swings 30 times, the zeros, so she does not shake at all.
// The code that takes the time left: it now gets that of the shake's last 60 Hz tick.
constexpr std::array<u8, 11> TakeTime{0xc5, 0xf8, 0x57, 0xc0, 0xc4, 0xe1, 0xfa, 0x2a, 0xc0};
constexpr Hooks::Entry PersonShake{0x53d6a4, 9, TakeTime};
constexpr Hooks::Entry ObjectShake{0x6b8b8f, 9, TakeTime};
constexpr u32 PersonShakeTime = 0x132c;
constexpr u32 ObjectShakeTime = 0xe4;
constexpr s32 TickTime = 75000 / 60;

// FUN_00423a60 moves the clock of a model's curves (75000 a second) by the frame's time. A curve
// can hold how many of an effect of the model run: often 1 at one key and 0 at the next. A 60 fps
// frame meets each key, most others pass it by and no effect starts: at 240 fps Kat fell without
// the streaks of the wind. The clock of such curves now moves on by whole ticks of 60 Hz and meets
// each key from 30 fps up; the time left over waits at ClockLeft.
constexpr Hooks::Entry MoveCurves{
    0x423a60, 9, {0x55, 0x48, 0x89, 0xe5, 0x53, 0x48, 0x83, 0xec, 0x38}};
constexpr s32 KeyTime = 2 * TickTime;
constexpr u64 PlayerModel = 0x20;
constexpr u64 PlayerClock = 0x30;
constexpr u64 PlayerTargets = 0x40;
constexpr u64 TargetBytes = 0x20;
constexpr u64 TargetObject = 0x10;
constexpr u64 ModelEffectCount = 0x78;
constexpr u64 ModelEffects = 0x7c;
constexpr u64 ModelLists = 0x90;
constexpr u64 ClockCurveSet = 0x80;
constexpr u64 CurveSetData = 0x18;
constexpr u64 CurveCount = 0x12;
constexpr u64 ClockTime = 0x90;
constexpr u64 ClockMoves = 0x96;
// 1 once the clock was started, which the game compares with 0 alone.
constexpr u64 ClockStarted = 0x9a;
constexpr u64 ClockCurvesOn = 0x9c;
// The object's last two bytes, which the game leaves alone.
constexpr u64 ClockLeft = 0x9e;

// FUN_008955e0 gives the trail of a particle (rdi + rsi) a new point in each frame, or in each of
// so many (+0x162, at most 100), and draws the last few: at 1000 fps the streaks of the wind and of
// kicks were 17 times shorter. The code that counts the frames (+0x164, from -1) and moves on the
// newest point (+0x166). It now counts TrailTick for the time of a 60 fps frame.
constexpr float TrailTick = 512.0f;
constexpr Hooks::Entry TrailPoint{0x89564d, 8, {0x66, 0x8b, 0x84, 0x37, 0x64, 0x01}};
constexpr u64 TrailPointBytes = 0x36;

// FUN_004a4d70 lets Kat (r12) tremble while she slides: each frame it sends her pose off to a new
// random place, 0.05 s away. The start and the end of that code, left out between two ticks: 1000
// new places a second cancel out.
constexpr Hooks::Entry SlideTremble{0x4a87a8, 8, {0x49, 0x8d, 0xbc, 0x24, 0xb0}};
constexpr u64 SlideTrembled = 0x4a8b6d;

// FUN_004df280 turns a rock that Raven threw (r15), once a frame, by the whole angle it had when it
// left her. The load of that angle.
constexpr Hooks::Entry RockTurn{0x4dfe28, 9, {0xc4, 0xc1, 0x7a, 0x10, 0x87, 0xa8, 0x03}};

// FUN_004e7820 and FUN_004e85d0 push what Raven and Yunica throw once in each frame, so it flew off
// faster the more frames there were: a rock took 0.09 s instead of 0.42 s at 1000 fps. The loads of
// the push (rbx + 0x28). A ball of the kind PacedBall gets its speed anew in each frame while it
// homes in: there the push is a part of that speed.
constexpr u32 ThrownPush = 0x28;
constexpr std::array<u8, 11> LoadPush{0xc5, 0xfa, 0x10, 0x43, ThrownPush};
constexpr std::array ThrownPushes{Hooks::Entry{0x4e78a0, 5, LoadPush},
                                  Hooks::Entry{0x4e87e2, 5, LoadPush},
                                  Hooks::Entry{0x4e8878, 5, LoadPush}};
constexpr u64 HomingPush = 0x4e87e2;
constexpr u64 PacedBall = 0x1acc7f0;

// FUN_004a14c0, the camera of the special attack, turns its aim at the target half of the way to
// the goal in each frame: at 1000 fps it was there at once. The jump to the plain mix, which the
// game takes for small turns: every turn takes it now, as the sum is scaled to length 1 anyway,
// with the frame's shares of the goal (xmm0) and of the last aim (xmm1), which two of Reads load.
constexpr Hooks::Entry AimMix{0x4a23d9, 6, {0x0f, 0x86, 0x8c, 0x00, 0x00, 0x00}};
constexpr u64 AimMixBytes = 0x9e;
constexpr u32 GoalShare = 0x4a246b;
constexpr u32 LastShare = 0x4a2413;
// So does FUN_0048dff0, the first-person view.
constexpr Hooks::Entry HeldViewMix{0x48f5f2, 6, {0x0f, 0x86, 0x96, 0x00, 0x00, 0x00}};
constexpr u64 HeldViewMixBytes = 0xa8;

// It turns that view by the right stick, up and to the side (rbp - 0x140, - 0xd0), plus half of
// the last frame's turn (r14 + 0x140, + 0x144): at 1000 fps a quick push turned it 19% less.
// Where it takes the first half; one of Reads is the least turn up that counts.
constexpr Hooks::Entry ViewPush{0x48e939, 9, {0xc4, 0xc1, 0x2a, 0x59, 0xa6, 0x40, 0x01}};

// FUN_0076a690, the gravity kick, and FUN_00783e00, the Spiralling Claw, turn Kat's fall toward the
// target by a share of the way in each frame. Where each limits that share to 1 (in xmm3, xmm7) and
// clears the register it is compared with. FUN_005eb320(value, time, unit) is a Blend.
constexpr Hooks::Entry KickHoming{0x76b03b, 8, {0xc5, 0xfa, 0x5d, 0xcb, 0xc5, 0xf8, 0x57, 0xc0}};
constexpr Hooks::Entry ClawHoming{0x78447a, 8, {0xc5, 0xf2, 0x5d, 0xd7, 0xc5, 0xf0, 0x57, 0xc9}};
constexpr u64 BlendShare = 0x5eb320;

// The kick turns Kat to the new direction within 0.25 s less that share, that of 60 fps (in xmm5).
// The code that makes this time, in xmm2.
constexpr Hooks::Entry KickTurn{0x76b1f6, 8, {0xc5, 0xfa, 0x10, 0x15, 0x5a, 0xff, 0xce, 0x00}};
constexpr u64 KickTurnBytes = 12;
constexpr u64 KickTurnTime = 0x145b158;

// FUN_004a9e70 steers a slide to the side: its speed, which keeps 0.8 in 1/30 s before the stick
// (rbp - 0x80) pushes it, was 5% lower at 1000 fps.
constexpr Hooks::Entry SidePush{0x4aaa17, 5, {0xc5, 0xf9, 0x6f, 0x4d, 0x80}};

// FUN_00498b90 turns the camera by the right stick, up and to the side: each frame the stick pushes
// the turn by a strength (rbp - 0x60, - 0x68) times half the frame's ticks, and the turn keeps a
// share (rbp - 0x80, xmm0) made from half that strength: at 1000 fps a stick held part of the way
// turned the camera 15% slower. The code that makes the pushes, in xmm2 and xmm1.
constexpr Hooks::Entry CameraPush{0x498f17, 5, {0xc5, 0xfa, 0x10, 0x4d, 0xa0}};
constexpr u64 CameraPushBytes = 26;
constexpr u64 Half = 0x142bf6c;

// FUN_004a4d70 ends a slide: its speed (at rbx) keeps 0.86 in 1/30 s and FUN_004a9e70 still pushes
// it, toward a steady speed that was 4% lower at 1000 fps: the skid ended 5% short. The call.
constexpr Hooks::Entry SkidPush{0x4a7ee0, 8, {0xc5, 0xfa, 0x10, 0x05, 0x48, 0x48, 0xf8, 0x00}};
constexpr u64 SkidPushBytes = 16;
constexpr u64 PushSlide = 0x4a9e70;

// FUN_0077fd40 lets the speed of a landing (in xmm0) fade as Kat starts to run, after it was taken
// to move her: as Ways. The code that takes it.
constexpr Hooks::Entry RunSlide{0x780816, 5, {0xc5, 0xf8, 0x29, 0x45, 0xb0}};
constexpr u64 RunSlideBytes = 16;

// FUN_004e6bf0 pushes Yunica's drones toward their goal by the frame's time (at rax), and the
// physics then slows them by 5 times that time: their top speed was 8% higher at 1000 fps.
constexpr Hooks::Entry DronePush{0x4e6dcc, 9, {0xc5, 0xfa, 0x10, 0x10, 0xc5, 0xf9, 0x70, 0xda}};

// FUN_004a94e0 moves Kat's legs as she changes sides in a slide: 0.8 of the way in one frame, then
// after a wait (+0xe8 of what r13 + 8 points to) 0.8 of the rest in each. The code that takes 0.8.
constexpr Hooks::Entry LegShare{0x4a97a1, 8, {0xc5, 0xf8, 0x28, 0x25, 0xd7, 0x2e, 0xf8, 0x00}};
constexpr u64 LegShareBytes = 0x14;

// FUN_00776dd0 turns the stasis field (+0x54 at rax) in each frame by a step (+0x58) that is drawn
// at random as the field opens.
constexpr Hooks::Entry FieldTurn{0x776f1c, 5, {0xc5, 0xfa, 0x10, 0x40, 0x54}};
constexpr u64 FieldTurnBytes = 10;

// FUN_004938a0 and FUN_0049f4e0, the cameras of a flight and of a slide, shake by a share of their
// speed: the way since the last frame over its time. At 1000 fps a single step away from a wall
// became hundreds of m/s and threw the slide's camera metres off. The calls that take it. A flight
// starts from the place at hand; FUN_0049e960, the start of a slide (rbx is its camera), leaves the
// last place (+0x90) at the end of the slide before, so the camera could start far away, at 60 fps
// too.
constexpr Hooks::Entry FlightSpeed{0x495bf6, 5, {0xe8, 0x95, 0xba, 0x16, 0x00}};
constexpr Hooks::Entry SlideSpeed{0x49fdd5, 5, {0xe8, 0xb6, 0x18, 0x16, 0x00}};
constexpr Hooks::Entry SlideStart{0x49ec84, 10, {0xc7, 0x83, 0x4c, 0x01}};

// A frame's whole count of 1/75000 s times the speed of an animation (three kinds of players) or of
// Kat's own clock, cut to a whole count again: 1.3% slower at half speed and 1000 fps, 37 of 37.5.
// A share that differs from frame to frame (g_phase), added before the cut, keeps the mean.
constexpr Hooks::Entry JointSpeed{0x693dd7, 8, {0xc5, 0xfa, 0x59, 0x83, 0x00, 0x01, 0x00, 0x00}};
constexpr Hooks::Entry PoseSpeed{0x697587, 8, {0xc5, 0xfa, 0x59, 0x83, 0xec, 0x00, 0x00, 0x00}};
constexpr Hooks::Entry MixSpeed{
    0x6978da, 9, {0xc4, 0xc1, 0x7a, 0x59, 0x86, 0xec, 0x00, 0x00, 0x00}};
constexpr Hooks::Entry KatSpeed{0x7807f2, 8, {0xc5, 0xfa, 0x59, 0x82, 0x7c, 0x02, 0x00, 0x00}};

// FUN_00767bf0 takes a ground attack's clock from the frame's seconds times its speed, Kat's pose
// from the whole count times the same speed (PoseSpeed): both from the count, or they part.
constexpr Hooks::Entry AttackClock{0x768289, 5, {0xc5, 0xfa, 0x59, 0x01, 0xc5}};
constexpr u64 AttackClockBytes = 20;
constexpr u64 FrameCount = 0x19e843c;
// How long the stick is held in the rankings.
constexpr Hooks::Entry RankingHold{
    0x6493de, 10, {0x4c, 0x8d, 0x35, 0xb7, 0x05, 0xca, 0x01, 0x41, 0xff, 0x06}};
constexpr u64 RankingHeld = 0x22e999c;

// A step of the scripts' garbage collector for every fifth of their states, the next ones in each
// frame: here in frames with a 60 Hz tick. Their allocations step it too.
constexpr Hooks::Entry CollectScripts{0x53259a, 5, {0xe8, 0x21, 0x65, 0xff, 0xff}};
constexpr u64 StepCollectors = 0x528ac0;

// Havok gives back up to three free blocks of its pools a frame, in FUN_005323d0 on Main after the
// physics step, each after a walk over every free cell of a pool. Here three in 1/60 s.
constexpr Hooks::Entry CollectBlocks{
    0x5323f2, 10, {0xbf, 0x03, 0x00, 0x00, 0x00, 0xe8, 0x94, 0x1c, 0xf3, 0xff}};
constexpr u64 GiveBackBlocks = 0x464090;

constexpr std::array Sites{
    ViewerUp,      ViewerDown,   ViewerStick,  ViewerTouch,  ViewerKeep,  ViewerStep,
    ChallengeTime, JumpStep,     CartStop,     RobotSpeed,   ArcPull,     ArcMove,
    MissileTurn,   MissileMove,  SpinStraight, SpinHoming,   SpinThrown,  ShakeStrength,
    PersonShake,   ObjectShake,  BouncePull,   SlideTremble, ListTouch,   RockTurn,
    FadeChoice,    FadeQuestion, FadeThird,    FadeFourth,   GemCount,    TrailPoint,
    AimMix,        KickHoming,   KickTurn,     ClawHoming,   SidePush,    CameraPush,
    DronePush,     LastBounce,   RunSlide,     SkidPush,     HeldViewMix, ViewPush,
    LegShare,      FieldTurn,    FlightSpeed,  SlideSpeed,   SlideStart,  JointSpeed,
    PoseSpeed,     MixSpeed,     KatSpeed,     RankingHold,  AttackClock, CollectScripts,
    CollectBlocks};
constexpr size_t SiteBytes = 8192;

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

// Steps that turn an object of each of their records once a frame, by a quaternion in the record;
// above 60 fps the objects spun faster. FUN_006bfd90 steps what the stasis field (rdi) holds, and
// FUN_004889f0 the debris of a special attack, in the player (rdi).
struct Spinner {
    Hooks::Entry step;
    u32 records;
    u32 record_bytes;
    // In the first record: its state, 0 while it is free, and its turn.
    u32 state;
    u32 turn;
};
constexpr std::array Spinners{
    Spinner{{0x6bfd90, 6, Hooks::FramePrologue}, 5, 0x1d0, 0x1c8, 0x150},
    Spinner{{0x4889f0, 6, Hooks::FramePrologue}, 20, 0xd0, 0x16b0, 0x1730},
};
// The step that takes a piece of debris from the first state to the second slows its turn.
constexpr u8 Rising = 2;
constexpr u8 Following = 3;
using SpinnerStep = void PS4_SYSV_ABI (*)(u64 object);
using Turn = std::array<float, 4>;

// FUN_006c3920(record, field) moves what the stasis field holds towards its place beside Kat, once
// a frame, by the share of the way in its record; above 60 fps things snapped there and no longer
// bobbed. A throw then goes only ThrownShare of the step (0x6c17a2).
constexpr Hooks::Entry HeldStep{0x6c3920, 6, Hooks::FramePrologueR14};
constexpr u64 HeldState = 0x4;
constexpr u64 HeldShare = 0x90;
constexpr u32 Holding = 1;
constexpr float ThrownShare = 0.8f;
// The place it returns: x and y in xmm0, z in xmm1.
using HeldPlace = std::array<double, 2>;
using HeldStepFunction = HeldPlace PS4_SYSV_ABI (*)(u64 record, u64 field);

// FUN_006e4880 adds the pull of a frame (xmm0, its height in xmm1) to the lasting speed (+0x920) of
// Kat, within her limits, as she jumps, falls or shifts; that speed then moves her, by the step of
// FUN_006d2260 for her body, whose person is at +0x2a0. In shorter frames she jumped 3% higher.
constexpr Hooks::Entry PullKat{0x6e4880, 8, {0xc5, 0xfa, 0x7e, 0xa7, 0x20, 0x09}};
constexpr Hooks::Entry MovePerson{0x6d2260, 6, Hooks::FramePrologue};
constexpr u64 LastingSpeed = 0x920;
constexpr u64 BodyPerson = 0x2a0;
// For some time after a blow in the air a speed of its own moves her instead.
constexpr u64 BlowSpeed = 0x2700;
constexpr u64 BlowTime = 0x2758;
using Speed = std::array<float, 3>;
using PullFunction = void PS4_SYSV_ABI (*)(double pull, float height, float fall_limit,
                                           float side_limit, u64 kat);

// FUN_006e5400 slows Kat's landing slide, after that speed was taken to move her: as Ways, but the
// share kept depends on the stick.
constexpr Hooks::Entry SlowKat{0x6e5400, 6, Hooks::FramePrologueR14};
using SlowFunction = u32 PS4_SYSV_ABI (*)(float keep, float most, u64 kat, Speed& speed);

// Where a constant is read: one float, two for the instructions that take pairs, or four.
struct Slot {
    float* values;
    u32 count;
    Constant constant;
    // Of TickReads.
    bool ticks = false;
};

u64 g_base = 0;
std::vector<Slot> g_slots;
float* g_phase = nullptr;
u32 g_ticks = 1;
std::array<SpinnerStep, Spinners.size()> g_spinner_steps{};
HeldStepFunction g_held_step = nullptr;
PullFunction g_pull_kat = nullptr;
SlowFunction g_slow_kat = nullptr;
// What the steps leave out of Kat's way in this frame, as a speed.
u64 g_rest_of = 0;
Speed g_rest{};

u8* At(u64 address) {
    return reinterpret_cast<u8*>(g_base + address - Hooks::CodeBase);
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
    case Scale::Square:
        return value * t * t;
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
    case Scale::Glide:
        return Scaled({Scale::Push, value, keep}, t) / std::max(t, 1.0f);
    case Scale::Roll:
        return Scaled({Scale::Pull, value, keep}, t) / std::max(t, 1.0f);
    case Scale::Lag:
        return Scaled({Scale::Push, value, keep}, t) * (1.0f - std::pow(0.5f, t)) / (0.5f * t);
    case Scale::Noise:
        return value * std::sqrt(t);
    case Scale::PushTime:
        return Scaled({Scale::Push, value, keep}, t) / t;
    case Scale::Rate:
        return value / t;
    case Scale::Once:
        return 1.0f + (value - 1.0f) / t;
    case Scale::Late:
        return Scaled({Scale::PushTime, value, keep}, t) - value;
    case Scale::Early:
        return Scaled({Scale::PullTime, value, keep}, t) - value;
    case Scale::Fall:
        return value * (1.0f - t) / 120.0f;
    }
    return value;
}

void PS4_SYSV_ABI OnFrameRate(u32, const Hooks::Arguments*, u64) {
    const float t = ReadAt<float>(FrameTicks);
    if (!(t > 0.0f)) {
        return;
    }
    const u32 ticks = ReadAt<u32>(Ticks);
    // Steps of the golden ratio spread evenly. A 60 fps frame cuts as the game does.
    static float phase = 0.0f;
    phase = std::fmod(phase + std::numbers::phi_v<float>, 1.0f);
    *g_phase = t < 1.0f ? 0.999f * phase : 0.0f;
    for (const Slot& slot : g_slots) {
        const float time = slot.ticks ? static_cast<float>(ticks) : t;
        std::fill_n(slot.values, slot.count, Scaled(slot.constant, time));
    }
    if (ticks == g_ticks) {
        return;
    }
    for (const Counter& counter : Counters) {
        const bool offset = counter.held == 0 && (counter.running == 1 || counter.running == 0xff);
        const u8 running = offset ? static_cast<u8>(counter.running * ticks) : counter.running;
        *At(counter.address) = ticks == 0 ? counter.held : running;
    }
    for (const ByTicks& place : TickBytes) {
        *At(place.address) = place.bytes[std::clamp(ticks, 1u, MaxTicks)];
    }
    static const auto switched = [] {
        const auto address = [](const auto& place) {
            return reinterpret_cast<VAddr>(At(place.address));
        };
        std::array<VAddr, Counters.size() + TickBytes.size()> addresses;
        const auto rest = std::ranges::transform(Counters, addresses.begin(), address);
        std::ranges::transform(TickBytes, rest.out, address);
        return addresses;
    }();
    Core::Recompiled::Switched(switched, std::min(ticks, MaxTicks));
    g_ticks = ticks;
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

// The turn q, of any length, taken t times: the same axis, t times the angle.
Turn TurnShare(const Turn& q, float t) {
    const float length = std::hypot(q[0], q[1], q[2]);
    if (length < 1e-6f) {
        return q;
    }
    const float half = std::atan2(length, q[3]) * t;
    const float share = std::sin(half) / length;
    return {q[0] * share, q[1] * share, q[2] * share, std::cos(half)};
}

void PS4_SYSV_ABI OnCollectBlocks() {
    static float due = 0.0f;
    due = std::min(due + 3.0f * ReadAt<float>(FrameTicks), 3.0f);
    const u32 blocks = static_cast<u32>(due);
    due -= static_cast<float>(blocks);
    // The game's function takes none for one.
    if (blocks != 0) {
        Core::Recompiled::Call(reinterpret_cast<void PS4_SYSV_ABI (*)(u32)>(At(GiveBackBlocks)),
                               blocks);
    }
}

// Each step turns an object by the share of its turn the frame's time is. A record the step gives a
// new turn keeps it.
template <size_t Index>
void PS4_SYSV_ABI OnSpinnerStep(u64 object) {
    constexpr Spinner Kind = Spinners[Index];
    const float t = ReadAt<float>(FrameTicks);
    std::array<Turn, Kind.records> turns{};
    std::array<Turn, Kind.records> shares{};
    std::array<u8, Kind.records> states{};
    const auto at = [object](u32 offset, u32 record) {
        return reinterpret_cast<u8*>(object + offset + record * Kind.record_bytes);
    };
    for (u32 i = 0; i < Kind.records && t > 0.0f; i++) {
        states[i] = *at(Kind.state, i);
        if (states[i] == 0) {
            continue;
        }
        std::memcpy(turns[i].data(), at(Kind.turn, i), sizeof(Turn));
        shares[i] = TurnShare(turns[i], t);
        std::memcpy(at(Kind.turn, i), shares[i].data(), sizeof(Turn));
    }
    Core::Recompiled::Call(g_spinner_steps[Index], object);
    for (u32 i = 0; i < Kind.records; i++) {
        if (states[i] == 0) {
            continue;
        }
        Turn turn;
        std::memcpy(turn.data(), at(Kind.turn, i), sizeof(Turn));
        if (turn == shares[i]) {
            turn = turns[i];
        } else if (states[i] == Rising && *at(Kind.state, i) == Following) {
            turn = TurnShare(turn, 1.0f / t);
        }
        std::memcpy(at(Kind.turn, i), turn.data(), sizeof(Turn));
    }
}

constexpr std::array<SpinnerStep, Spinners.size()> SpinnerSteps{&OnSpinnerStep<0>,
                                                                &OnSpinnerStep<1>};

HeldPlace PS4_SYSV_ABI OnHeldStep(u64 record, u64 field) {
    const bool holding = *reinterpret_cast<const u32*>(record + HeldState) == Holding;
    const float part = holding ? 1.0f : ThrownShare;
    float& share = *reinterpret_cast<float*>(record + HeldShare);
    const float whole = share;
    share = (1.0f - std::pow(1.0f - part * whole, ReadAt<float>(FrameTicks))) / part;
    const HeldPlace place = Core::Recompiled::Call(g_held_step, record, field);
    share = whole;
    return place;
}

// A cart's speeds follow the frame's time.
void PS4_SYSV_ABI OnMoveCart(u32, const Hooks::Registers* registers, u64) {
    const u64 cart = registers->rdi;
    auto& [speed, top, push, brake] = *reinterpret_cast<std::array<float, 4>*>(cart + CartSpeed);
    const float now = *reinterpret_cast<const float*>(cart + CartKilometres) * 1000.0f / 3600.0f *
                      ReadAt<float>(FrameSeconds);
    if (!(top > 0.0f) || !(now > 0.0f)) {
        return;
    }
    const float scale = now / top;
    speed *= scale;
    top = now;
    push *= scale * scale;
    brake *= scale * scale;
}

// For the missile about to move, the share of the way it turns in this frame; for the shot about to
// move, its turn. The code at MissileTurn and at the loads of turns takes them.
float* g_missile_share = nullptr;
Turn* g_shot_turn = nullptr;

void PS4_SYSV_ABI OnMoveMissile(u32, const Hooks::Registers* registers, u64) {
    const float share = *reinterpret_cast<const float*>(registers->rdi + MissileShare);
    *g_missile_share = Scaled({Scale::Blend, share}, ReadAt<float>(FrameTicks));
}

void PS4_SYSV_ABI OnTurnShot(u32 offset, const Hooks::Registers* registers, u64) {
    *g_shot_turn = TurnShare(*reinterpret_cast<const Turn*>(registers->rdi + offset),
                             ReadAt<float>(FrameTicks));
}

// The clock of a model's curves about to move by the frame's time (xmm0): see MoveCurves.
void PS4_SYSV_ABI OnMoveCurves(u32, const Hooks::Registers* registers, u64) {
    const auto read = []<typename T>(u64 address, T) {
        return *reinterpret_cast<const T*>(address);
    };
    const u64 player = registers->rdi;
    const u64 model = read(player + PlayerModel, u64{});
    const u64 clock = read(player + PlayerClock, u64{});
    const u32 effect_count = read(model + ModelEffectCount, u32{});
    const float seconds = std::bit_cast<float>(static_cast<u32>(registers->xmm0));
    if (effect_count == 0 || read(clock + ClockCurvesOn, u8{}) == 0 ||
        read(clock + ClockMoves, u8{}) == 0 || !(seconds > 0.0f)) {
        return;
    }
    const std::span effects{reinterpret_cast<const u64*>(read(model + ModelLists, u64{}) +
                                                         read(model + ModelEffects, s32{})),
                            effect_count};
    const u64 curves = read(read(clock + ClockCurveSet, u64{}) + CurveSetData, u64{});
    const u64 targets = read(player + PlayerTargets, u64{});
    bool drives_effect = false;
    for (u32 i = 0; !drives_effect && i < read(curves + CurveCount, u16{}); i++) {
        const u64 object = read(targets + i * TargetBytes + TargetObject, u64{});
        drives_effect = std::ranges::find(effects, object) != effects.end();
    }
    if (!drives_effect) {
        return;
    }
    auto& time = *reinterpret_cast<s32*>(clock + ClockTime);
    auto& started = *reinterpret_cast<u8*>(clock + ClockStarted);
    auto& left = *reinterpret_cast<u16*>(clock + ClockLeft);
    // The time that the game is about to add, here and to the joints' clock.
    const s32 moved = std::lrint(seconds * 3000.0f * 25.0f);
    // A loop, or a start at the frame's time, can leave the clock off a tick.
    s32 ahead = moved + time % TickTime;
    s32 from = time - time % TickTime;
    if (started == 1) {
        started = 2;
        // A start on a key has yet to show it.
        if (from != 0 && from % KeyTime == 0) {
            from -= TickTime;
            ahead += TickTime;
        }
        // Half a tick more, so that no tick at 60 frames a second comes a frame late.
        ahead = std::max(ahead + TickTime / 2, TickTime);
    } else {
        ahead += left;
    }
    s32 ticks = ahead / TickTime;
    const s32 to_key = (KeyTime - from % KeyTime) / TickTime;
    if (ticks > to_key && ahead < (to_key + 3) * TickTime) {
        ticks = to_key;
    } else if (ticks > 1 && (from + ticks * TickTime) % KeyTime != 0) {
        // Below 30 frames a second there are more keys than frames.
        ticks--;
    }
    left = static_cast<u16>(ahead - ticks * TickTime);
    time = from + ticks * TickTime - moved;
}

void SetRest(u64 kat, const Speed& speed, float share) {
    g_rest = {speed[0] * share, speed[1] * share, speed[2] * share};
    g_rest_of = kat;
}

void PS4_SYSV_ABI OnPullKat(double pull, float height, float fall_limit, float side_limit,
                            u64 kat) {
    const auto& speed = *reinterpret_cast<const Speed*>(kat + LastingSpeed);
    const Speed before = speed;
    Core::Recompiled::Call(g_pull_kat, pull, height, fall_limit, side_limit, kat);
    const auto [x, y] = std::bit_cast<std::array<float, 2>>(pull);
    const Speed change{speed[0] - before[0], speed[1] - before[1], speed[2] - before[2]};
    // A limit can take far more of the speed at once: that is no pull.
    const bool pulled =
        std::hypot(change[0], change[1], change[2]) <= 1.01f * std::hypot(x, y, height);
    const float t = ReadAt<float>(FrameTicks);
    SetRest(kat, change, pulled && t > 0.0f ? 0.5f * (1.0f - t) / t : 0.0f);
}

u32 PS4_SYSV_ABI OnSlowKat(float keep, float most, u64 kat, Speed& speed) {
    const Speed before = speed;
    const u32 result = Core::Recompiled::Call(g_slow_kat, keep, most, kat, speed);
    const float fast = std::hypot(before[0], before[1], before[2]);
    const float t = ReadAt<float>(FrameTicks);
    // Its other caller slows the lasting speed, by a share that does not show.
    if (fast > 0.0f && t > 0.0f && reinterpret_cast<u64>(&speed) != kat + LastingSpeed) {
        const float kept = std::hypot(speed[0], speed[1], speed[2]) / fast;
        SetRest(kat, before, Scaled({Scale::Late, 1.0f, std::pow(kept, 1.0f / t)}, t));
    }
    return result;
}

void PS4_SYSV_ABI OnMovePerson(u32, const Hooks::Registers* registers, u64) {
    const u64 person = *reinterpret_cast<const u64*>(registers->rdi + BodyPerson);
    if (person == 0 || person != g_rest_of) {
        return;
    }
    auto& speed = *reinterpret_cast<Speed*>(person + PersonSpeed);
    // The speed of a blow moves her instead, then keeps 0.92 of itself.
    if (*reinterpret_cast<const u32*>(person + BlowTime) != 0 &&
        speed == *reinterpret_cast<const Speed*>(person + BlowSpeed)) {
        SetRest(person, speed, Scaled({Scale::Late, 1.0f, 0.92f}, ReadAt<float>(FrameTicks)));
    }
    g_rest_of = 0;
    for (size_t i = 0; i < speed.size(); i++) {
        speed[i] += g_rest[i];
    }
}

// What runs before the functions that move something once a frame.
struct Mover {
    Hooks::Entry function;
    Hooks::EntryObserver observer;
    // Where a shot keeps its turn.
    u32 id = 0;
};
constexpr auto Movers = std::to_array<Mover>({
    {MoveCart, &OnMoveCart},
    {MoveCurves, &OnMoveCurves},
    {MoveMissile, &OnMoveMissile},
    {MovePerson, &OnMovePerson},
    {TurnStraight, &OnTurnShot, 0x260},
    {TurnHoming, &OnTurnShot, 0x280},
    {TurnThrown, &OnTurnShot, 0x260},
});

// The address an instruction of RateReads loads.
u64 LoadedAddress(u32 load) {
    return load + LoadBytes + ReadAt<s32>(load + LoadOperand);
}

// The constant an instruction of Reads or TickReads reads, or nullptr when it is not the expected
// code.
const u8* Operand(const Read& read) {
    const u8* const site = At(read.address);
    if (site[0] != 0xc5 || (site[3] & 0xc7) != 0x05) {
        return nullptr;
    }
    return site + ReadBytes + ReadAt<s32>(read.address + DisplacementOffset);
}

bool IsExpected() {
    const auto reads = [](const Read& read) {
        const u8* const operand = Operand(read);
        return operand && std::memcmp(operand, &read.constant.value, sizeof(float)) == 0;
    };
    if (!std::ranges::all_of(Reads, reads) || !std::ranges::all_of(TickReads, reads)) {
        return false;
    }
    for (const Read& place : Places) {
        if (std::memcmp(At(place.address), &place.constant.value, sizeof(float)) != 0) {
            return false;
        }
    }
    const auto matches = [](const Hooks::Entry& site) {
        return std::memcmp(At(site.address), site.bytes.data(), site.size) == 0;
    };
    if (!std::ranges::all_of(Sites, matches) || !std::ranges::all_of(PadSites, matches) ||
        !std::ranges::all_of(ThrownPushes, matches) || !matches(ReadPad) || !matches(PullKat) ||
        !matches(SlowKat) || !std::ranges::all_of(Ways, matches, &HeightStore) ||
        !std::ranges::all_of(Movers, matches, &Mover::function) ||
        !std::ranges::all_of(Repeats, matches, &Repeat::site) ||
        !std::ranges::all_of(FixedCounts, matches, &FixedCount::site) ||
        !std::ranges::all_of(
            TickBytes, [](const ByTicks& place) { return *At(place.address) == place.bytes[0]; })) {
        return false;
    }
    const auto loads = [](u32 address) {
        const u64 loaded = LoadedAddress(address);
        return std::memcmp(At(address), LoadAddress.data(), LoadAddress.size()) == 0 &&
               (loaded == FrameRate || loaded == FrameSeconds);
    };
    if (ReadAt<float>(Sixty) != 60.0f || ReadAt<float>(Sixtieth) != 1.0f / 60.0f ||
        !std::ranges::all_of(RateReads, loads)) {
        return false;
    }
    return std::ranges::all_of(
        Counters, [](const Counter& counter) { return *At(counter.address) == counter.running; });
}

// Scales the steps of Sites by the frame's time in 60 Hz ticks.
void ScaleSites(Xbyak::CodeGenerator& c, size_t capacity) {
    using namespace Xbyak::util;
    g_missile_share = reinterpret_cast<float*>(const_cast<u8*>(c.getCurr()));
    c.dd(0);
    const u8* const turn = c.getCurr();
    g_shot_turn = reinterpret_cast<Turn*>(const_cast<u8*>(turn));
    c.dq(0);
    c.dq(0);
    const auto at = [](u64 address) { return ptr[rip + static_cast<const void*>(At(address))]; };
    const auto replace = [&c, capacity](const Hooks::Entry& site, const auto& code, u64 bytes = 0) {
        const u8* const stub = c.getCurr();
        code();
        c.jmp(At(site.address + (bytes ? bytes : site.size)), Xbyak::CodeGenerator::T_NEAR);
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
    // The touch moves only in frames with a new state of the pad, every 4 ms: its speed (in speed)
    // is taken over a 60 Hz tick, or a touch that ends in another frame would leave none.
    const auto smooth = [&c, &at](const Xbyak::Xmm& speed, const Xbyak::Address& last) {
        c.vmovss(xmm3, at(FrameTicks));
        c.vminss(xmm3, xmm3, at(One));
        c.vsubss(xmm2, speed, last);
        c.vmulss(xmm2, xmm2, xmm3);
        c.vaddss(xmm2, xmm2, last);
    };
    // The touch moved the text as far as it went in the frame: its speed is that over the time.
    replace(ViewerTouch, [&] {
        c.vmulss(xmm2, xmm2, ptr[r14 + 0x4c]);
        c.vdivss(xmm2, xmm2, at(FrameTicks));
        smooth(xmm2, ptr[r14 + 0xa8]);
    });
    replace(ListTouch, [&] {
        smooth(xmm1, ptr[r15 + 0x14c]);
        c.vmovss(ptr[r15 + 0x14c], xmm2);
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
    replace(ChallengeTime, [&] {
        c.imul(eax, at(Ticks), ChallengeTicks);
        c.vcvtsi2ss(xmm0, xmm0, eax);
    });
    const auto count = [](u64 address) {
        return dword[rip + static_cast<const void*>(At(address))];
    };
    // Runs step for each tick of the frame from the one named on. The flags are the last step's, or
    // those of a count at its end.
    const auto each_tick = [&c, &count](u32 first, const auto& step, std::string_view end = {}) {
        Xbyak::Label done;
        for (u32 tick = MaxTicks; tick >= first; tick--) {
            Xbyak::Label next;
            c.cmp(count(Ticks), tick);
            c.jb(next);
            step();
            if (!end.empty() && tick > 1) {
                c.db(reinterpret_cast<const u8*>(end.data()), end.size());
                c.je(done, Xbyak::CodeGenerator::T_NEAR);
            }
            c.L(next);
        }
        c.L(done);
    };
    for (const auto& [site, step, size, end] : Repeats) {
        const u8* const code = At(site.address);
        replace(site, [&] {
            const u32 rest = step + size;
            c.db(code, step);
            each_tick(1, [&] { c.db(code + step, size); }, end);
            c.db(code + rest, site.size - rest);
        });
    }
    for (const auto& [site, address, step] : FixedCounts) {
        replace(site, [&] { each_tick(1, [&] { c.add(count(address), step); }); });
    }
    // xmm0 has gone one step from the alpha in memory; without a tick it goes back.
    const auto fade = [&](const Xbyak::Address& alpha) {
        Xbyak::Label held;
        c.cmp(count(Ticks), 0);
        c.je(held, Xbyak::CodeGenerator::T_NEAR);
        each_tick(2, [&] {
            Xbyak::Label falls, stepped;
            c.vaddss(xmm1, xmm0, at(FadeMiddle));
            c.vmulss(xmm1, xmm1, xmm1);
            c.vmovss(xmm2, at(FadeMost));
            c.vsubss(xmm1, xmm2, xmm1);
            c.vucomiss(xmm0, alpha);
            c.jb(falls);
            c.vaddss(xmm0, xmm0, xmm1);
            c.jmp(stepped);
            c.L(falls);
            c.vsubss(xmm0, xmm0, xmm1);
            c.L(stepped);
        });
        c.vmovss(alpha, xmm0);
        c.L(held);
        c.vmovss(xmm0, alpha);
    };
    replace(FadeChoice, [&] { fade(ptr[r12 + 0x24]); });
    replace(FadeQuestion, [&] { fade(ptr[rbx + 0x24]); });
    replace(FadeThird, [&] { fade(ptr[rbx + 0x1c]); });
    replace(FadeFourth, [&] { fade(ptr[rbx + 0x1c]); });
    // All steps but the last, which is the game's.
    replace(GemCount, [&] {
        each_tick(2, [&] {
            Xbyak::Label there;
            c.mov(eax, r15d);
            c.sub(eax, ptr[rbx]);
            c.je(there);
            c.cdq();
            c.mov(ecx, edx);
            c.or_(ecx, 1);
            c.add(ptr[rbx], ecx);
            c.mov(ecx, 127);
            c.idiv(ecx);
            c.add(ptr[rbx], eax);
            c.L(there);
        });
        c.mov(eax, ptr[rbx]);
        c.mov(ecx, eax);
        c.sub(ecx, r15d);
    });
    const auto jump = [&] {
        c.vbroadcastss(xmm2, at(FrameTicks));
        c.vmulps(xmm1, xmm2, ptr[rbx + 0x30]);
        c.vaddps(xmm1, xmm1, ptr[rbx + 0x40]);
        c.vmovq(ptr[rbx + 0x40], xmm1);
        c.vextractps(ptr[rbx + 0x48], xmm1, 2);
        c.vmulps(xmm1, xmm1, xmm2);
        c.vaddps(xmm0, xmm1, ptr[rbx + 0x10]);
        c.vpshufd(xmm3, xmm0, 2);
        c.vmovss(ptr[rbp - 0x84], xmm3);
    };
    replace(JumpStep, jump, JumpStepBytes);
    replace(CartStop, [&] {
        c.vmovss(xmm1, ptr[r12 + 0x2c]);
        c.vsubss(xmm0, xmm0, xmm1);
        c.vdivss(xmm1, xmm1, at(FrameTicks));
    });
    replace(RobotSpeed, [&] {
        c.vdivss(xmm0, xmm0, at(FrameTicks));
        c.vmovss(ptr[rdi + 0xae0], xmm0);
    });
    replace(ShakeStrength, [&] {
        c.vbroadcastss(xmm3, at(FrameTicks));
        c.vdivps(xmm4, xmm4, xmm3);
        c.vdivss(xmm5, xmm5, xmm3);
        c.vpshufd(xmm2, xmm4, 1);
        c.vmulss(xmm3, xmm4, xmm4);
        c.vmulss(xmm2, xmm2, xmm2);
    });
    const auto shake = [&](u32 time) {
        c.mov(ecx, eax);
        c.mov(eax, ptr[rbx + time]);
        c.sub(eax, ecx);
        c.xor_(edx, edx);
        c.mov(esi, TickTime);
        c.div(esi);
        c.add(edx, ecx);
        c.vxorps(xmm0, xmm0, xmm0);
        c.vcvtsi2ss(xmm0, xmm0, rdx);
    };
    replace(PersonShake, [&] { shake(PersonShakeTime); });
    replace(ObjectShake, [&] { shake(ObjectShakeTime); });
    const auto trail = [&] {
        Xbyak::Label held;
        c.vmovss(xmm0, at(FrameTicks));
        c.vminss(xmm0, xmm0, at(One));
        c.mov(eax, std::bit_cast<u32>(TrailTick));
        c.vmovd(xmm1, eax);
        c.vmulss(xmm0, xmm0, xmm1);
        c.vcvtss2si(eax, xmm0);
        c.add(ax, ptr[rdi + rsi + 0x164]);
        c.movzx(eax, ax);
        // The first point is due after one frame.
        c.movzx(r8d, word[rdi + rsi + 0x166]);
        c.movzx(edx, word[rdi + rsi + 0x162]);
        c.mov(r10d, 1);
        c.test(r8d, r8d);
        c.cmove(edx, r10d);
        c.imul(edx, edx, static_cast<int>(TrailTick));
        c.cmp(eax, edx);
        c.jb(held);
        c.sub(eax, edx);
        c.inc(r8d);
        c.mov(ptr[rdi + rsi + 0x166], r8w);
        c.L(held);
        c.mov(ptr[rdi + rsi + 0x164], ax);
    };
    replace(TrailPoint, trail, TrailPointBytes);
    const auto aim = [&] {
        c.vmovss(xmm0, ptr[rip + static_cast<const void*>(Operand({GoalShare}))]);
        c.vmovss(xmm1, ptr[rip + static_cast<const void*>(Operand({LastShare}))]);
    };
    replace(AimMix, aim, AimMixBytes);
    replace(HeldViewMix, aim, HeldViewMixBytes);
    const auto drop = [&] {
        c.vxorps(xmm2, xmm2, xmm2);
        c.vsubss(xmm1, xmm2, at(FrameTicks));
        c.vpshufd(xmm2, xmm1, 0);
        c.vmulps(xmm0, xmm0, xmm2);
        c.vmulss(xmm1, xmm1, ptr[rbx + UpHeight]);
    };
    replace(BouncePull, drop, BouncePullBytes);
    const auto bounce = [&] {
        Xbyak::Label lies;
        c.xor_(esi, esi);
        c.mov(rdi, rbx);
        c.call(At(BounceKat));
        c.cmp(dword[rbx + Footing], 2);
        c.jne(lies);
        c.vmovss(xmm0, at(One));
        c.vsubss(xmm0, xmm0, at(FrameTicks));
        c.vpshufd(xmm0, xmm0, 0);
        c.vmulps(xmm0, xmm0, ptr[rbx + PersonUp]);
        c.vaddps(xmm0, xmm0, ptr[rbx + LastingSpeed]);
        c.vmovq(ptr[rbx + LastingSpeed], xmm0);
        c.vextractps(ptr[rbx + LastingSpeed + 8], xmm0, 2);
        c.L(lies);
    };
    replace(LastBounce, bounce, LastBounceBytes);
    replace(SlideTremble, [&] {
        Xbyak::Label tick;
        c.cmp(dword[rip + static_cast<const void*>(At(Ticks))], 0);
        c.jne(tick);
        c.jmp(At(SlideTrembled), Xbyak::CodeGenerator::T_NEAR);
        c.L(tick);
        c.lea(rdi, ptr[r12 + 0xb0]);
    });
    const auto load = [&c](const Xbyak::Xmm& to, float value) {
        c.mov(eax, std::bit_cast<u32>(value));
        c.vmovd(to, eax);
    };
    // The frame's share of the angle within half a turn: whole turns do not show at 60 fps. Raven
    // lets go 2.5 frames late at any rate, and a held rock turns 20 degrees in a frame at 60 fps:
    // so the angle gets the part that shorter frames left out. What she caught has none.
    replace(RockTurn, [&] {
        Xbyak::Label caught;
        c.vmovss(xmm0, ptr[r15 + 0x3a8]);
        c.cmp(dword[r15 + 0x3a8], 0);
        c.je(caught);
        load(xmm1, 1.0f);
        c.vsubss(xmm1, xmm1, at(FrameTicks));
        load(xmm2, 2.5f * 20.0f * std::numbers::pi_v<float> / 180.0f);
        c.vmulss(xmm1, xmm1, xmm2);
        c.vaddss(xmm0, xmm0, xmm1);
        c.L(caught);
        load(xmm1, 0.5f * std::numbers::inv_pi_v<float>);
        c.vmulss(xmm1, xmm1, xmm0);
        c.vroundss(xmm1, xmm1, xmm1, 0);
        load(xmm2, 2.0f * std::numbers::pi_v<float>);
        c.vmulss(xmm1, xmm1, xmm2);
        c.vsubss(xmm0, xmm0, xmm1);
        c.vmulss(xmm0, xmm0, at(FrameTicks));
    });
    for (const Hooks::Entry& load : ThrownPushes) {
        replace(load, [&] {
            Xbyak::Label paced;
            c.vmovss(xmm0, ptr[rbx + ThrownPush]);
            if (load.address == HomingPush) {
                c.mov(rax, reinterpret_cast<u64>(At(PacedBall)));
                c.cmp(ptr[rbx], rax);
                c.je(paced);
            }
            c.vmulss(xmm0, xmm0, at(FrameTicks));
            c.L(paced);
        });
    }
    const auto pull = [&] {
        c.vbroadcastss(xmm4, at(FrameTicks));
        c.vmulps(xmm0, xmm4, ptr[rbx + 0x250]);
        c.vaddps(xmm0, xmm0, xmm1);
        c.vpshufd(xmm2, xmm0, 1);
        c.vmulss(xmm1, xmm4, ptr[rbx + 0x258]);
        c.vaddss(xmm1, xmm1, xmm3);
    };
    replace(ArcPull, pull, ArcPullBytes);
    const auto fall = [&] {
        c.vbroadcastss(xmm2, at(FrameTicks));
        c.vmulps(xmm0, xmm0, xmm2);
        c.vaddps(xmm0, xmm0, ptr[rbp - 0x30]);
        c.vmulss(xmm1, xmm1, xmm2);
        c.vaddss(xmm1, xmm1, ptr[rbp - 0x28]);
    };
    replace(ArcMove, fall, MoveBytes);
    replace(MissileTurn,
            [&] { c.vmovss(xmm1, ptr[rip + static_cast<const void*>(g_missile_share)]); });
    const auto fly = [&] {
        c.vbroadcastss(xmm2, at(FrameTicks));
        c.vmulps(xmm1, xmm1, xmm2);
        c.vaddps(xmm1, xmm1, xmm8);
        c.vmulss(xmm2, xmm2, xmm4);
        c.vaddss(xmm2, xmm2, xmm10);
    };
    replace(MissileMove, fly, MoveBytes);
    const auto spin = [&] {
        c.vmovups(xmm1, ptr[rip + static_cast<const void*>(turn)]);
        c.vmovq(xmm2, ptr[rip + static_cast<const void*>(turn + 2 * sizeof(float))]);
    };
    for (const Hooks::Entry& site : {SpinStraight, SpinHoming, SpinThrown}) {
        replace(site, spin, SpinBytes);
    }
    const auto blend = [&] {
        c.vmovss(xmm1, at(FrameSeconds));
        c.vmovss(xmm2, at(Sixtieth));
        c.call(At(BlendShare));
    };
    const auto slot = [&c](u32 count, const Constant& constant) {
        const auto values = reinterpret_cast<float*>(const_cast<u8*>(c.getCurr()));
        c.dq(0);
        c.dq(0);
        g_slots.push_back({values, count, constant});
        return ptr[rip + static_cast<const void*>(values)];
    };
    const u8* const kick_share = c.getCurr();
    c.dd(0);
    replace(KickHoming, [&] {
        c.vminss(xmm0, xmm0, xmm3);
        c.vmovss(ptr[rip + static_cast<const void*>(kick_share)], xmm0);
        blend();
        c.vmovaps(xmm1, xmm0);
        c.vxorps(xmm0, xmm0, xmm0);
    });
    const auto turn_kick = [&] {
        c.vmovss(xmm2, at(KickTurnTime));
        c.vsubss(xmm2, xmm2, ptr[rip + static_cast<const void*>(kick_share)]);
    };
    replace(KickTurn, turn_kick, KickTurnBytes);
    const auto side = slot(1, {Scale::PushTime, 1.0f, Slows});
    replace(SidePush, [&] {
        c.vmovss(xmm1, ptr[rbp - 0x80]);
        c.vmulss(xmm1, xmm1, side);
    });
    const auto skid_rest = slot(4, {Scale::Late, 1.0f, 0.9273618f});
    const auto skid = [&] {
        c.sub(rsp, 16);
        c.vmovups(xmm0, ptr[rbx]);
        c.vmovups(ptr[rsp], xmm0);
        c.vmovss(xmm0, at(One));
        c.mov(rdi, r12);
        c.call(At(PushSlide));
        c.vmovups(xmm0, ptr[rbx]);
        c.vsubps(xmm1, xmm0, ptr[rsp]);
        c.vmulps(xmm1, xmm1, skid_rest);
        c.vaddps(xmm0, xmm0, xmm1);
        c.vmovq(ptr[rbx], xmm0);
        c.vextractps(ptr[rbx + 8], xmm0, 2);
        c.add(rsp, 16);
    };
    replace(SkidPush, skid, SkidPushBytes);
    const auto run_slide = slot(4, {Scale::PushTime, 1.0f, Slows});
    const auto slide = [&] {
        c.vmulps(xmm0, xmm0, run_slide);
        c.vmovaps(ptr[rbp - 0x50], xmm0);
        c.vextractps(ptr[rbp - 0x54], xmm0, 2);
    };
    replace(RunSlide, slide, RunSlideBytes);
    // The way to the target, xmm4 and xmm5, and its length, xmm0, are still needed.
    replace(ClawHoming, [&] {
        c.sub(rsp, 48);
        c.vmovups(ptr[rsp], xmm0);
        c.vmovups(ptr[rsp + 16], xmm4);
        c.vmovups(ptr[rsp + 32], xmm5);
        c.vminss(xmm0, xmm1, xmm7);
        blend();
        c.vmovaps(xmm2, xmm0);
        c.vmovups(xmm0, ptr[rsp]);
        c.vmovups(xmm4, ptr[rsp + 16]);
        c.vmovups(xmm5, ptr[rsp + 32]);
        c.add(rsp, 48);
        c.vmovss(xmm7, at(One));
        c.vxorps(xmm1, xmm1, xmm1);
    });
    // As Push: half a tick's push * (1 - the share kept in the frame) / (1 - the one in a tick).
    const auto turn_camera = [&] {
        const auto push = [&](const Xbyak::Xmm& to, const Xbyak::Operand& kept,
                              const Xbyak::Address& strength) {
            c.vsqrtss(xmm3, xmm3, xmm3);
            c.vsubss(xmm3, xmm4, xmm3);
            c.vsubss(to, xmm4, kept);
            c.vdivss(to, to, xmm3);
            c.vmulss(to, to, at(Half));
            c.vmulss(to, to, strength);
        };
        c.vmovss(xmm4, at(One));
        c.mov(rax, ptr[rbx + 0x18]);
        c.vmovss(xmm3, at(Half));
        c.vmulss(xmm3, xmm3, ptr[rax]);
        push(xmm2, ptr[rbp - 0x80], ptr[rbp - 0x60]);
        c.vmovss(xmm3, ptr[rbp - 0x6c]);
        push(xmm1, xmm0, ptr[rbp - 0x68]);
    };
    replace(CameraPush, turn_camera, CameraPushBytes);
    const auto leg_share = slot(4, {Scale::Blend, 0.8f});
    const auto legs = [&] {
        Xbyak::Label each_frame;
        c.vmovups(xmm4, leg_share);
        c.mov(rcx, ptr[r13 + 8]);
        c.cmp(dword[rcx + 0xe8], 0);
        c.je(each_frame);
        c.mov(ecx, std::bit_cast<u32>(0.8f));
        c.vmovd(xmm4, ecx);
        c.vshufps(xmm4, xmm4, xmm4, 0);
        c.L(each_frame);
        c.vmovaps(xmm5, xmm4);
        c.vmulps(xmm2, xmm2, xmm4);
    };
    replace(LegShare, legs, LegShareBytes);
    const auto turn_field = [&] {
        c.vmovss(xmm0, ptr[rax + 0x58]);
        c.vmulss(xmm0, xmm0, at(FrameTicks));
        c.vaddss(xmm0, xmm0, ptr[rax + 0x54]);
    };
    replace(FieldTurn, turn_field, FieldTurnBytes);
    // Over a 60 Hz tick: the last place, at rdi, takes the frame's share of the way to the new one.
    const auto view_speed = [&] {
        Xbyak::Label on_the_way;
        c.vmovss(xmm1, at(FrameTicks));
        c.vminss(xmm2, xmm1, at(One));
        c.vshufps(xmm2, xmm2, xmm2, 0);
        c.vmovaps(xmm3, ptr[rsi]);
        c.vmovups(xmm4, ptr[rdi]);
        c.vsubps(xmm0, xmm3, xmm4);
        c.vmulps(xmm0, xmm0, xmm2);
        c.vaddps(xmm2, xmm4, xmm0);
        c.vcmpneqps(xmm5, xmm2, xmm4);
        c.vmovmskps(eax, xmm5);
        c.test(eax, 7);
        c.jnz(on_the_way);
        c.vmovaps(xmm2, xmm3);
        c.L(on_the_way);
        c.vblendps(xmm2, xmm2, xmm4, 8);
        c.vmovups(ptr[rdi], xmm2);
        c.vmulss(xmm1, xmm1, at(Half));
        c.vshufps(xmm1, xmm1, xmm1, 0);
        c.vdivps(xmm0, xmm0, xmm1);
        c.vmovaps(ptr[rdx], xmm0);
        c.vdpps(xmm0, xmm0, xmm0, 0x71);
        c.vsqrtss(xmm0, xmm0, xmm0);
    };
    replace(CollectScripts, [&] {
        Xbyak::Label rest;
        c.cmp(dword[rip + static_cast<const void*>(At(Ticks))], 0);
        c.je(rest);
        c.call(At(StepCollectors));
        c.L(rest);
    });
    replace(CollectBlocks, [&] { Hooks::Call(c, Core::Recompiled::Host<&OnCollectBlocks>); });
    replace(FlightSpeed, view_speed);
    replace(SlideSpeed, view_speed);
    replace(SlideStart, [&] {
        c.mov(dword[rbx + 0x14c], 0);
        c.vmovups(xmm0, ptr[rbx + 0x20]);
        c.vmovups(ptr[rbx + 0x90], xmm0);
    });
    g_phase = reinterpret_cast<float*>(const_cast<u8*>(c.getCurr()));
    c.dd(0);
    const auto at_speed = [&](const Xbyak::Operand& speed) {
        c.vmulss(xmm0, xmm0, speed);
        c.vaddss(xmm0, xmm0, ptr[rip + static_cast<const void*>(g_phase)]);
        c.vroundss(xmm0, xmm0, xmm0, 1);
    };
    replace(JointSpeed, [&] { at_speed(ptr[rbx + 0x100]); });
    replace(PoseSpeed, [&] { at_speed(ptr[rbx + 0xec]); });
    replace(MixSpeed, [&] { at_speed(ptr[r14 + 0xec]); });
    replace(KatSpeed, [&] { at_speed(ptr[rdx + 0x27c]); });
    const auto attack = [&] {
        c.vcvtsi2ss(xmm1, xmm1, count(FrameCount));
        at_speed(xmm1);
    };
    replace(AttackClock, attack, AttackClockBytes);
    replace(RankingHold, [&] {
        c.mov(eax, count(Ticks));
        c.lea(r14, at(RankingHeld));
        c.add(dword[r14], eax);
    });
    const auto view_push = slot(1, {Scale::Push, 1.0f, 0.5f});
    replace(ViewPush, [&] {
        c.vmovss(xmm4, view_push);
        load(xmm5, 2.0f);
        c.vsubss(xmm5, xmm5, xmm4);
        const auto scale = [&](const Xbyak::Address& turn, const Xbyak::Xmm& by) {
            c.vmulss(xmm6, by, turn);
            c.vmovss(turn, xmm6);
        };
        scale(ptr[rbp - 0x140], xmm4);
        scale(ptr[rbp - 0xd0], xmm4);
        scale(ptr[r14 + 0x140], xmm5);
        scale(ptr[r14 + 0x144], xmm5);
        c.db(At(ViewPush.address), ViewPush.size);
    });
    replace(DronePush, [&] {
        c.vmovss(xmm2, ptr[rax]);
        load(xmm3, 5.0f);
        c.vmulss(xmm3, xmm3, xmm2);
        c.vmovss(xmm4, at(One));
        c.vsubss(xmm3, xmm4, xmm3);
        load(xmm4, 1.0f - 5.0f / 60.0f);
        c.vdivss(xmm3, xmm4, xmm3);
        c.vmulss(xmm2, xmm2, xmm3);
        c.vpshufd(xmm3, xmm2, 0);
    });
    std::vector<Xbyak::Address> rests;
    for (const Way& way : Ways) {
        rests.push_back(slot(4, way.rest));
    }
    for (size_t i = 0; i < Ways.size();) {
        const Hooks::Entry store = HeightStore(Ways[i]);
        replace(store, [&] {
            c.db(At(store.address), store.size);
            for (; i < Ways.size() && Ways[i].store == store.address; i++) {
                const Way& way = Ways[i];
                const Xbyak::Xmm rest(way.height);
                const Xbyak::Reg64 person(way.person);
                const auto part = ptr[Xbyak::Reg64(way.base) + way.part];
                if (way.strength != 0) {
                    c.vbroadcastss(rest, ptr[rax + way.strength]);
                    c.vmulps(rest, rest, part);
                } else {
                    c.vmovups(rest, part);
                }
                c.vmulps(rest, rest, rests[i]);
                c.vaddps(rest, rest, ptr[person + PersonSpeed]);
                c.vmovq(ptr[person + PersonSpeed], rest);
                c.vextractps(ptr[person + PersonSpeed + 8], rest, 2);
            }
        });
    }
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
    if (capacity - c.getSize() < (Reads.size() + TickReads.size() + 1) * SlotBytes + SiteBytes ||
        Hooks::ObserveReturn(module_base, SetFrameRate, c, capacity, &OnFrameRate, 0) !=
            Hooks::Result::Chained) {
        LOG_ERROR(Render_Vulkan, "GRRport: no room for the frame steps");
        return;
    }
    c.align(SlotBytes);
    const auto follow = [&c](const auto& reads, bool ticks) {
        for (const Read& read : reads) {
            if (g_slots.empty() || g_slots.back().ticks != ticks ||
                !(g_slots.back().constant == read.constant)) {
                auto* const values = reinterpret_cast<float*>(const_cast<u8*>(c.getCurr()));
                const std::array<float, 4> pair{read.constant.value, read.constant.value};
                c.db(reinterpret_cast<const u8*>(pair.data()), sizeof(pair));
                g_slots.push_back({values, 2, read.constant, ticks});
            }
            u8* const site = At(read.address);
            const auto displacement = static_cast<s32>(
                reinterpret_cast<const u8*>(g_slots.back().values) - (site + ReadBytes));
            std::memcpy(site + DisplacementOffset, &displacement, sizeof(displacement));
            Core::Recompiled::Rewritten(reinterpret_cast<VAddr>(site), ReadBytes);
        }
    };
    follow(Reads, false);
    follow(TickReads, true);
    for (const Read& place : Places) {
        g_slots.push_back({reinterpret_cast<float*>(At(place.address)), 1, place.constant});
    }
    for (const u32 address : RateReads) {
        const u64 constant = LoadedAddress(address) == FrameRate ? Sixty : Sixtieth;
        const auto displacement = static_cast<s32>(constant - (address + LoadBytes));
        std::memcpy(At(address + LoadOperand), &displacement, sizeof(displacement));
        Core::Recompiled::Rewritten(reinterpret_cast<VAddr>(At(address)), LoadBytes);
    }
    ScaleSites(c, capacity);
    for (const auto& [function, observer, id] : Movers) {
        if (Hooks::ObserveEntry(module_base, function, c, capacity, observer, id) !=
            Hooks::Result::Hooked) {
            LOG_ERROR(Render_Vulkan, "GRRport: no room for a hook on trains, lifts and shots");
        }
    }
    if (Hooks::ObserveReturn(module_base, ReadPad, c, capacity, &OnReadPad, 0) !=
        Hooks::Result::Hooked) {
        LOG_ERROR(Render_Vulkan, "GRRport: no room for the pad hook");
    }
    for (size_t i = 0; i < Spinners.size(); i++) {
        const void* original = nullptr;
        if (Hooks::Replace(module_base, Spinners[i].step, c, capacity,
                           reinterpret_cast<const void*>(SpinnerSteps[i]),
                           &original) == Hooks::Result::Hooked) {
            g_spinner_steps[i] = reinterpret_cast<SpinnerStep>(const_cast<void*>(original));
        } else {
            LOG_ERROR(Render_Vulkan,
                      "GRRport: the step of turning objects is not the expected code");
        }
    }
    const void* pull_kat = nullptr;
    if (Hooks::Replace(module_base, PullKat, c, capacity, reinterpret_cast<const void*>(&OnPullKat),
                       &pull_kat) == Hooks::Result::Hooked) {
        g_pull_kat = reinterpret_cast<PullFunction>(const_cast<void*>(pull_kat));
    } else {
        LOG_ERROR(Render_Vulkan, "GRRport: the step of Kat's pull is not the expected code");
    }
    const void* slow_kat = nullptr;
    if (Hooks::Replace(module_base, SlowKat, c, capacity, reinterpret_cast<const void*>(&OnSlowKat),
                       &slow_kat) == Hooks::Result::Hooked) {
        g_slow_kat = reinterpret_cast<SlowFunction>(const_cast<void*>(slow_kat));
    } else {
        LOG_ERROR(Render_Vulkan, "GRRport: the step of Kat's landing is not the expected code");
    }
    const void* held_step = nullptr;
    if (Hooks::Replace(module_base, HeldStep, c, capacity,
                       reinterpret_cast<const void*>(&OnHeldStep),
                       &held_step) == Hooks::Result::Hooked) {
        g_held_step = reinterpret_cast<HeldStepFunction>(const_cast<void*>(held_step));
    } else {
        LOG_ERROR(Render_Vulkan, "GRRport: the step of held things is not the expected code");
    }
    LOG_INFO(Render_Vulkan, "GRRport: {} frame steps follow the frame time",
             Reads.size() + TickReads.size() + Places.size() + Counters.size() + RateReads.size() +
                 Sites.size() + ThrownPushes.size() + Movers.size() + Spinners.size() +
                 Repeats.size() + FixedCounts.size() + TickBytes.size() + Ways.size() + 3);
}

} // namespace GrrPort::Grr::Steps
