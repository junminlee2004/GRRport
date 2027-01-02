// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <charconv>
#include <cstddef>
#include <cstring>
#include <initializer_list>
#include <numeric>
#include <ranges>
#include <span>
#include <string_view>
#include <thread>
#include <utility>
#include <xbyak/xbyak.h>

#include "common/logging/log.h"
#include "common/x86_vectors.h"
#include "core/recompiled/recompiled.h"
#include "graphics/grrport/grr/field_of_view.h"
#include "graphics/grrport/grr/game_work.h"
#include "graphics/grrport/grr/scripts.h"
#include "graphics/grrport/hooks.h"
#include "graphics/grrport/settings.h"

namespace GrrPort::Grr::GameWork {

namespace {

constexpr u64 ImageBase = 0x400000;

// The 3D frame, FUN_00428de0(result, renderer, frame packet). Of its passes these change what the
// CPU reads: the auto exposure, FUN_006732b0(result, renderer + 0xab70, packet), whose results the
// game's logic and the capture read, and the particles' draws, FUN_006a6570(system, packet) and
// FUN_006a6830(system, packet, list), which sort them and which the capture observes.
constexpr Hooks::Entry DrawFrame{0x428de0, 6, Hooks::FramePrologue};
constexpr u64 Exposure = 0x6732b0;
constexpr u64 RendererExposure = 0xab70;
constexpr u64 Particles = 0x6a6570;
constexpr u64 Distortion = 0x6a6830;
constexpr u64 ParticleSystem = 0x4930;
constexpr u64 DistortionBefore = 0x80;
constexpr u64 DistortionAfter = 0xa0;
constexpr u32 Drawn = 0x10000000;
// The renderer's byte for a copy of the scene made in the frame before, which the first
// distortion list draws with, and what makes the frame copy it: the motion blur's switch, the
// distortion and refraction items' and the stones' counts, and the two distortion lists' spans.
constexpr u64 SceneCopied = 0xfd70;
constexpr u64 MotionBlur = 0x22a33f2;
constexpr std::array<u64, 5> CopyCounts{0x4bd8, 0x4bdc, 0x4be0, 0x4be4, 0x4c18};
constexpr std::array<u64, 2> CopySpans{0x49b8, 0x49d8};

// The queue's sort, FUN_0066cfc0(packet): its keys by their low halves, each an item's category,
// variant and id, then the place of each category's first from their counts.
constexpr Hooks::Entry SortKeys{0x66cfc0, 5, {0x55, 0x48, 0x89, 0xe5, 0x53}};
constexpr u64 CategoryFirsts = 0x4a40;
constexpr u32 QueueCategories = 70;

// The device wrapper's draws, FUN_00413d30 and FUN_004142c0, which the capture observes as they
// are called. The wrapper's end of a frame, FUN_004120e0(device): the commands' submission, which
// ends with the GPU writing the device's frame number (+0x58) to its label (*+0x78), for which
// FUN_00411860 and FUN_00411da0 spin; the open device (0x22a72d8) and its thread (+0x1c0) cleared.
constexpr Hooks::Entry Draw{0x413d30, 6, Hooks::FramePrologue};
constexpr Hooks::Entry DrawIndexed{0x4142c0, 6, Hooks::FramePrologue};
constexpr Hooks::Entry EndDevice{0x4120e0, 6, Hooks::FramePrologue};
constexpr u64 DeviceFrame = 0x58;
constexpr u64 DeviceLabel = 0x78;
constexpr u64 DeviceThread = 0x1c0;
constexpr u64 OpenDevice = 0x22a72d8;

// The frame packet's list of the models to cull, which threads share.
struct ModelList {
    u64* models;
    u32 pushed;
    u32 claimed;
    u32 written; // those before it are in models
    u32 end;     // ~0 until all are pushed
};
constexpr u64 CullList = 0x2a68;

// The job that makes a frame's items, which Main starts (FUN_00426ab0(renderer)) and FUN_00426690
// saw through on a thread of its own. Three threads cull, FUN_0066d870(packet), with
// FUN_0066d010(result, packet, model) for a model and those under it, which pushes the visible ones
// on the second list (the packet at rbp - 0x78, the model at rbp - 0x80). Three others,
// FUN_0066dbe0(packet), make their items with FUN_0066dd30(result, packet, model, copy, number).
// Then the particles' thread runs FUN_0066d990(packet) over the third list, the visible emitters,
// and Main and the draw thread go on. Here all six cull, each makes the items of what it culled,
// which it has in its cache, and the last to end sees to the particles and wakes the two. A few
// models hold most of a city under them, so a thread hands those on once others run out of work.
constexpr Hooks::Entry StartJob{0x426ab0, 7, {0x48, 0x81, 0xc7, 0xa8, 0xee, 0x01, 0x00}};
constexpr Hooks::Entry CullModels{0x66d870, 6, Hooks::FramePrologue};
constexpr Hooks::Entry DrawModels{0x66dbe0, 6, Hooks::FramePrologue};
constexpr u64 CullModel = 0x66d010;
constexpr u64 DrawModel = 0x66dd30;
constexpr Hooks::Entry PushVisible{0x66d43e, 7, {0x48, 0x8d, 0xba, 0x98, 0x2a, 0x00, 0x00}};
constexpr u64 VisiblePushed = 0x66d4c0;
// The loop of FUN_0066d010 over the models under the one at r13, from the padding before it.
constexpr Hooks::Entry ModelsUnder{0x66d4f1, 6, {0x66, 0x66, 0x66, 0x66, 0x66, 0x66}};
constexpr u64 ModelsUnderEnd = 0x66d6dc;
constexpr u64 UnderCount = 0x38;
constexpr u64 UnderOffset = 0x40;
constexpr u64 ModelPartCount = 0x18;
constexpr u64 ModelParts = 0x1c;
constexpr u64 ModelNodes = 0x2c;
constexpr u64 ModelTables = 0x90;
constexpr u64 ModelInUse = 0x190;
constexpr u64 ModelHidden = 0x198;
constexpr u64 ModelDetail = 0x254;
constexpr u64 ModelFade = 0x26c;
constexpr u32 ModelsAhead = 4;
// A part of a model: its drawer, which holds its materials, and the places of its matrix in its
// node's and of the node in the model's table.
constexpr u64 PartStride = 0x50;
constexpr u64 PartMatrix = 0x8;
constexpr u64 PartNode = 0xa;
constexpr u64 PartFirstDetail = 0xe;
constexpr u64 PartLastDetail = 0xf;
constexpr u64 PartNearest = 0x10;
constexpr u64 PartFarthest = 0x14;
constexpr u64 NodeMatrices = 0x30;
constexpr u64 DrawerMaterialCount = 0x1a;
constexpr u64 DrawerParameters = 0x178;
constexpr u64 DrawerMaterials = 0x200;
constexpr u64 MaterialFlags = 0x2e;
constexpr u64 FrameSeconds = 0x19e8434;
constexpr u64 Signal = 0x4018c0;
constexpr u64 Renderer = 0x22a9e88;
constexpr u64 RendererPacket = 0x1ee78;
constexpr u64 CullStart = 0x1eeb8;
constexpr u64 DrawStart = 0x1eec8;
// Of the visible emitters, whose number says as much, and of the threads' ends, which only
// FUN_00426690 waits for: a semaphore whose first word is 0 is neither signalled nor waited for.
constexpr std::array<u64, 3> NoSemaphores{0x1eee8, 0x1eef8, 0x1ef08};
constexpr std::array<u64, 2> JobEnds{0x1f0a8, 0x1f0b8};
constexpr s32 ThreadsEach = 3;
// The particles of the visible models' emitters, made as in FUN_0066d990.
constexpr u64 ResetParticles = 0x6a5ef0;
constexpr u64 BeginParticles = 0x6a5f30;
constexpr u64 EndParticles = 0x6a62c0;
constexpr u64 MakeEmitter = 0x66db40;
constexpr u64 Emitters = 0x2ab8;
constexpr u64 EmitterCount = 0x2ac8;
// The packet's frame, by number.
constexpr u64 PacketFrame = 0x2c00;
// What a model puts in place of its materials' parameters and textures while its items are made,
// two lists, goes into one of the four copies that each material keeps. The game's draw threads use
// the first three, Main the first; the last holds what the materials were made with.
constexpr u64 ModelParameters = 0x178;
constexpr u64 ModelTextures = 0x188;
constexpr u32 UntouchedCopy = 3;

// Main's walks before the job, where each step waits for the memory: the models of a scene
// (FUN_00679b30, one in r15), the tasks of a list (FUN_0054cf40, a node in rcx, which its object
// holds at +0x48), the boxes in a cell near a point (FUN_005ea300, one in rbx) and the free blocks
// of the physics (FUN_008ca3e0, one in rdx).
constexpr Hooks::Entry SceneWalk{
    0x679ba0, 10, {0x4d, 0x89, 0xfe, 0x4d, 0x8b, 0xbe, 0x48, 0x01, 0x00, 0x00}};
constexpr Hooks::Entry TaskWalk{
    0x54cfdd, 10, {0x48, 0x8b, 0x41, 0x10, 0x41, 0xbf, 0x00, 0x00, 0x00, 0x00}};
constexpr Hooks::Entry NearWalk{0x5ea67d, 5, {0xc5, 0xf9, 0x6f, 0x43, 0x10}};
constexpr Hooks::Entry FreeWalk{0x8ca4a0, 6, {0x48, 0x8b, 0x32, 0x48, 0x85, 0xf6}};
// FUN_0066d010 squares the multiplier of the level of detail distances at rcx for the model at rbx,
// whose byte at +0xe4 is set when it takes the characters' distances.
constexpr Hooks::Entry DetailMultiplier{
    0x66d2b0, 8, {0xc5, 0xfa, 0x10, 0x09, 0xc5, 0xf2, 0x59, 0xc9}};
constexpr u32 ModelIsCharacter = 0xe4;
// The game's own multiplier ("LODMultiplier" of its debug menu), and those of the world's models
// and the characters in place of it.
constexpr float OwnDetail = 2.0f;
float g_world_detail = OwnDetail;
float g_character_detail = OwnDetail;

// Where the crowd (MobSystem) reads how many people a street is to have, at +0x1a of its record:
// FUN_007395a0, which adds the missing ones, and FUN_00739cc0, which looks for them each second at
// the street nearest to the player, then at the others.
struct PedestrianCount {
    Hooks::Entry entry;
    Xbyak::Reg64 count;
};
const std::array PedestrianCounts{
    PedestrianCount{{0x7395e2, 5, {0x49, 0x0f, 0xbf, 0x5f, 0x1a}}, Xbyak::util::rbx},
    PedestrianCount{{0x73a517, 6, {0x43, 0x0f, 0xbf, 0x44, 0x3e, 0x1a}}, Xbyak::util::rax},
    PedestrianCount{{0x73a674, 6, {0x43, 0x0f, 0xbf, 0x44, 0x2e, 0x1a}}, Xbyak::util::rax}};

// mobProcTask of this script exchanges the districts' crowds. It waits for the sign that the old
// one is being removed, which it misses when the game stops to load just then, as no script runs
// meanwhile: it waited forever and no district had people. A removed crowd is no longer found.
constexpr std::string_view CrowdScript = "/event/city_outrange.lua";
constexpr std::string_view RemoveCrowd = "assert( sb and Sandbox:isRun(sb) )";
constexpr std::string_view RemoveNamedCrowd =
    "assert( sb and Sandbox:isRun(sb) ) local name = sb.g_sandboxName";
constexpr std::string_view AwaitRemoval = "while not Mob:IsSandboxFinalising() do";
constexpr std::string_view AwaitRemovalOrEnd =
    "while not Mob:IsSandboxFinalising() and findSandbox(name) do";

// FUN_004fe000 registers the box, at r14, in which the player sees a district's detailed models:
// its models' bounds, larger on each side by half their size and a metre.
constexpr Hooks::Entry DistrictBox{0x4fe70f, 8, {0x4a, 0x8d, 0xb4, 0x2b, 0xd0, 0x00, 0x00, 0x00}};

// Loading threads: moves the sides of a district's box out to the player's setting.
void PS4_SYSV_ABI OnDistrictBox(std::array<std::array<float, 4>, 2>* box) {
    const float more =
        static_cast<float>(Settings::LiveGraphics().far_environment_detail) / 100.0f - 1.0f;
    auto& [least, most] = *box;
    for (u32 axis = 0; axis < 3; axis++) {
        const float margin = (most[axis] - least[axis]) / 4.0f + 0.5f;
        least[axis] -= margin * more;
        most[axis] += margin * more;
    }
}

// Before the loops of FUN_00436a60 over a model's parts (r12) and of FUN_00423b10 over a
// skeleton's bones (r14, their number in ebx).
constexpr Hooks::Entry PartBoxes{0x437221, 5, {0x41, 0x8b, 0x44, 0x24, 0x18}};
constexpr Hooks::Entry BonePlaces{0x423b5a, 8, {0x49, 0x8b, 0x46, 0x38, 0x48, 0x8b, 0x49, 0x20}};
constexpr u64 DrawerBox = 0x30;

// The boxes of a model's bones in the world, in FUN_00436a60: the loop over a box's eight corners.
constexpr Hooks::Entry BoxCorners{0x4377e0, 6, {0xc5, 0x7a, 0x7e, 0x44, 0x18, 0x08}};
constexpr u64 BoxCornersEnd = 0x43797a;

// An item's matrices, in FUN_0066dd30 at a frame pointer: the part's world matrix from its own
// (rsi) and the one above it (-0x110), which it replaces, then by the packet's view and projection;
// the last to -0x160, the z and w of its place in the view to -0x120 and the place itself in xmm9.
constexpr Hooks::Entry PartMatrices{
    0x66e4c5, 10, {0xc5, 0xf9, 0x6f, 0x06, 0xc5, 0xfa, 0x7e, 0x4c, 0x08, 0x08}};
constexpr u64 PartMatricesEnd = 0x66ebda;
constexpr u64 FrameWorld = 0x110;
constexpr u64 FrameWorldViewProj = 0x160;
constexpr u64 FramePlace = 0x120;
constexpr u64 PacketView = 0x30;
constexpr u64 PacketProj = 0xb0;

// Whether the part's box (r13 + 0x30: centre, half size) is out of the packet's two near regions,
// each a box and a plane by FUN_0066efa0; the second is not looked at without the first. The two
// answers go to the bytes at -0x3e.
constexpr Hooks::Entry NearRegions{0x66ec6d, 8, {0x49, 0x8d, 0x75, 0x30, 0x4d, 0x8d, 0x7d, 0x40}};
constexpr u64 NearRegionsEnd = 0x66ecc8;
struct Region {
    std::array<float, 4> least;
    std::array<float, 4> most;
    std::array<float, 4> plane;
    u8 corner; // which corner of a box is the farthest behind the plane, a bit for each axis
};
constexpr std::array<u64, 2> Regions{0x4f60, 0x4fa0};

// Where a box is against planes, FUN_00668550(planes, result, failed, centre, half size, last): 0
// behind one, whose place goes to failed, which the caller passes as last for it to be the first
// looked at the next time; 1 across one; 2 before all.
constexpr Hooks::Entry BoxInPlanes{0x668550, 6, Hooks::FramePrologue};
constexpr Hooks::Entry PartInPlanes{0x668de0, 6, Hooks::FramePrologue};
struct Planes {
    u32 count;
    std::array<u32, 16> corners; // as Region's
    std::array<u32, 3> unused;
    std::array<std::array<float, 4>, 16> planes;
};
static_assert(offsetof(Planes, planes) == 0x50);
constexpr std::array<u64, 2> JobPlanes{0x4c80, 0x4dd0};

// The sine of the frame's time by a swaying material's rate (xmm0), which FUN_00445410 and
// FUN_00446280 have FUN_013bddf0 work out for each item: nearly always the last one's again.
constexpr std::array SwaySines{
    Hooks::Entry{0x4454f7, 5, {0xe8, 0xf4, 0x88, 0xf7, 0x00}},
    Hooks::Entry{0x44635e, 5, {0xe8, 0x8d, 0x7a, 0xf7, 0x00}},
};
constexpr u64 Sine = 0x13bddf0;

// Whether a box is in each of the shadow's cascades, FUN_00440600(shadow, centre, half size,
// cascades to look at): the shadow's mode (2 with cascades), its light's view-projection, and each
// cascade's least and greatest corners and its scale.
constexpr Hooks::Entry CascadesOfBox{0x440600, 7, {0x48, 0x83, 0xec, 0x18, 0x41, 0x89, 0xc8}};
constexpr u64 ShadowViewProj = 0xd0;
constexpr u64 ShadowCascades = 0x500;
constexpr u64 CascadeStride = 0x3a0;
constexpr u64 CascadeGreatest = 0x10;
constexpr u64 CascadeScale = 0x20;

// An item of the game's Z prepass, FUN_006544d0(result, item), which only that pass reads. Its
// result is the success code.
constexpr Hooks::Entry PrepassItem{0x6544d0, 6, Hooks::FramePrologue};
constexpr u64 Success = 0x22ee47c;

// A new item in the queue, FUN_0066a5c0(packet, key's place, item's place, category, size,
// constants' place, their size, variant, id). Every item took five counters that all draw threads
// write; here a thread takes room for many at a time, and gives its keys in many at a time.
constexpr Hooks::Entry MakeItem{0x66a5c0, 6, Hooks::FramePrologue};
constexpr u64 KeyCount = 0x2c0c;
constexpr u64 ItemsRoom = 0x2c14;
constexpr u64 ItemsUsed = 0x2c18;
constexpr u64 Items = 0x2c20;
constexpr u64 Keys = 0x2c28;
constexpr u64 ConstantBlock = 0x2c48;
constexpr u64 ConstantBase = 0x2c50;
constexpr u64 ConstantsRoom = 0x2c54;
constexpr u64 ConstantsUsed = 0x2c58;
constexpr u64 CategoryCounts = 0x4b58;
constexpr u32 ItemsChunk = 0x4000;
constexpr u32 ConstantsChunk = 0x10000;

// The makers of a wall's item, FUN_00447270(result, the material's data, context), which is the
// maker of several other categories too, and of a stand-in's, FUN_00442fe0(context, whether the
// back faces are culled, whether it may fade).
constexpr Hooks::Entry MakeWall{0x447270, 6, Hooks::FramePrologue};
constexpr Hooks::Entry MakeStandIn{0x442fe0, 6, Hooks::FramePrologue};
constexpr u32 WallCategory = 0x13;
constexpr u32 StandInCategory = 0x41;
constexpr u64 MakerResult = 0x22aff50;
constexpr u64 PacketShadow = 0x300;
constexpr u64 ModelLights = 0x268;
// What a maker is told of a part.
struct MakerContext {
    u64 packet;
    u64 model;
    u64 material;
    u64 world;
    u64 unused;
    const std::array<float, 16>* world_view_proj;
    std::array<u64, 4> unused2;
    u32 unused3;
    u32 bone_bytes;
    u64 unused4;
    float alpha;
    u32 fade;
    u64 unused5;
    u8 unused6[2];
    bool distant;
    bool fixed_shadow;
    u32 copy;
    u8 lights;
};
static_assert(offsetof(MakerContext, bone_bytes) == 0x54 && offsetof(MakerContext, alpha) == 0x60 &&
              offsetof(MakerContext, distant) == 0x72 && offsetof(MakerContext, lights) == 0x78);
struct WallMaterial {
    std::array<u64, 4> unused;
    u64 texture;
    u64 normal_map;
    u64 specular_map;
    std::array<float, 3> colour;
    std::array<float, 3> surface;
    u32 variant;
    float cut;
};
static_assert(offsetof(WallMaterial, colour) == 0x38 && offsetof(WallMaterial, variant) == 0x50);
// A material's item of the frame, which its further instances join while it has room: for as many
// as the last frame had.
struct SharedItem {
    u32 lock;
    s32 frame;
    u16 room;
    u16 count;
    u32 unused;
    u64 item;
};
constexpr u64 SharedWall = 0x48;
constexpr u64 SharedStandIn = 0x60;

// Where an item's constants are (+0x10 in 16-byte vectors of their block).
struct ConstantPlace {
    u64 block;
    s32 offset;
    u32 size;
    u32 first;
};

// A model under another, shown at some levels of detail or, from no negative distance, between two.
struct Under {
    u64 model;
    u32 unused;
    u8 first_detail;
    u8 last_detail;
    u16 unused2;
    float nearest;
    float farthest;
};
static_assert(sizeof(Under) == 0x18);

// How a model is shown: at once or fading in (Entering), or fading out. One comes with the one it
// is under; frame tells whether it was seen the frame before.
struct Fade {
    enum : u32 { None = 0, Shown = 1, Leaving = 2, Entering = 3 };
    u32 state;
    float amount;
    s32 frame;
};

struct Detail {
    u32 level;
    float distance;
};

struct Chunk {
    u32 next;
    u32 end;
};

// Visible models whose items are yet to be made.
constexpr u32 VisibleAhead = 5;

// What a cull thread holds while it makes a frame's items, packet 0 on other threads.
struct ItemMaker {
    u64 packet;
    Chunk items;
    Chunk constants;
    // Of the background's items: the stand-ins' heads, and what lies on lines of its own.
    Chunk heads;
    Chunk lines;
    u32 key_count;
    u32 number;
    u32 pushed;
    u32 made;
    std::array<u64, VisibleAhead> visible;
    std::array<u64, 512> keys;
};
thread_local ItemMaker t_maker;

// Read all the time by every thread, so apart from what they write.
alignas(64) u64 g_module_base = 0;
const void* g_make_item = nullptr;
const void* g_make_wall = nullptr;
const void* g_make_stand_in = nullptr;

// Code changed in place, in hexadecimal: each cut's places all hold the game's own or none changes.
struct Patch {
    u64 address;
    std::string_view stock;
    std::string_view bytes;
};
// FUN_005f94c0(counter, amount, before) adds without a lock to a counter on its caller's stack, as
// those of an item's room are.
constexpr std::array StackCounters{
    Patch{0x5f94c0, "8b06f00fc1078902c30f1f800000000031c02b06f00fc107",
          "8b064889f94829e14881f9000200007201f00fc1078902c3"},
};
// The locks of the materials' instance records: FUN_005f9510 pauses after a failed try, and a store
// unlocks, marked XRELEASE for the recompiled code to keep it behind those before it on ARM.
constexpr std::string_view Unlock = "8b06f38907";
constexpr std::array RecordLocks{
    Patch{0x5f9510, "8b028b16f00fb1178901c30f1f4400", "8b028b16f00fb1177402f3908901c3"},
    Patch{0x461fa8, "e853751900", Unlock},
    Patch{0x4621df, "e81c731900", Unlock},
    Patch{0x12449f7, "e8044b3bff", Unlock},
    Patch{0x1245100, "e8fb433bff", Unlock},
    Patch{0x1246175, "e886333bff", Unlock},
    Patch{0x1246325, "e8d6313bff", Unlock},
    Patch{0x1247e85, "e876163bff", Unlock},
    Patch{0x1258b7b, "e880093aff", Unlock},
    Patch{0x1259129, "e8d2033aff", Unlock},
};
// Items of category 0x3e, which no pass draws, are not made.
constexpr std::array UndrawnItems{
    Patch{0x462010, "48c745a000000000", "e9a9020000909090"},
};
// World in the background instances' records, of which only World * ViewProj is read.
constexpr std::array InstanceWorlds{
    Patch{0x4473c1, "c5fa110401", "e988000000"},
    Patch{0x443055, "c5fa110416", "e988000000"},
};
// The animation is read where it is, not from the copy that the PS3's SPUs needed.
constexpr std::array AnimationCopies{
    Patch{0x11cd551, "4883e77f49037cdd08", "660f1f840000000000"},
    Patch{0x11cd56a, "e821021f00", "0f1f440000"},
    Patch{0x11cd73e, "e84d001f00", "4a8974f580"},
};
// The particles' vertices are written into their buffer, not into one of 128 KB copied there.
constexpr std::array ParticleCopy{
    Patch{0x6a5f78,
          "488d0de161c501488b3cc14889bbc00000004869c018010000488d0d685ec5014801c148898bc8000000",
          "4869c018010000488d0d7a5ec5014801c148898bc8000000488b39488b3f4889bbc00000000f1f440000"},
    Patch{0x6a6329, "e832afd6ff", "0f1f440000"},
};
// Main's sort of the keys, which OnSortKeys does over.
constexpr std::array FirstSort{
    Patch{0x66b838, "e8b3", "eb2c"},
};
// Commands for the PS4's GPU: the exposure's dispatches, the profiler's markers, and those of the
// start of the device's frame and of the 2D pass.
constexpr std::array Commands{
    Patch{0x6734cb, "488d05063e", "e9a6000000"},
    Patch{0x412520, "55", "c3"},
    Patch{0x412570, "55", "c3"},
    Patch{0x4118e3, "4c89", "eb1d"},
    Patch{0x41190a, "e881154600", "0f1f440000"},
    Patch{0x411a47, "c744241000", "e989000000"},
    Patch{0x411d2d, "4c89", "eb58"},
    Patch{0x412280, "e89b170000", "0f1f440000"},
    Patch{0x4123f3, "e8b8130000", "0f1f440000"},
    Patch{0x4123f8, "498d", "eb76"},
};
// The first colour of the three back buffers, which are not shown.
constexpr std::array BackBuffers{
    Patch{0x414d76, "7417", "eb17"},
    Patch{0x414e0b, "7422", "eb22"},
    Patch{0x414eab, "7422", "eb22"},
};
// A frame packet's room (FUN_00669f50) for the queue's items, 24 MB for 4, for their constants,
// 16 MB for 6, and for its keys, 0x20000 for 0x8000, with the two checks of these (FUN_0066a5c0 and
// FUN_006705a0). A wide field of view with the draw distances of the Max preset takes more than the
// game's own, and without room the threads share a spare item, which crashes them.
constexpr std::array FrameRoom{
    Patch{0x66a03d, "ba00006000", "ba00000001"},
    Patch{0x66a0dc, "c783102c000000004000", "c783102c000000008001"},
    Patch{0x66a0f3, "be00004000", "be00008001"},
    Patch{0x66a119, "be00000400", "be00001000"},
    Patch{0x66a669, "483dff7f0000", "483dffff0100"},
    Patch{0x6705dc, "4881f9ff7f0000", "4881f9ffff0100"},
};
constexpr std::array<std::span<const Patch>, 10> Cuts{
    StackCounters, RecordLocks, UndrawnItems, InstanceWorlds, AnimationCopies,
    ParticleCopy,  FirstSort,   Commands,     BackBuffers,    FrameRoom,
};

template <typename T>
T& At(u64 address) {
    return *reinterpret_cast<T*>(address);
}

u64 Image(u64 address) {
    return g_module_base + address - ImageBase;
}

// The distances the game shows objects within, each read by the code of its kind alone.
struct Distance {
    u64 address;
    float metres;
    bool squared = false;
    // Never less than the game's: gems, which the player looks for from afar, and the people, whose
    // streets would stand empty; pedestrian_density thins them out.
    bool only_farther = false;
};
constexpr std::array Distances{
    // FUN_00739cc0 and FUN_0073b940: the places people stand in, from the player and, the plane
    // that ends the view, from the camera.
    Distance{0x1458304, 50.0f, true, true},
    Distance{0x1458410, -50.0f, false, true},
    Distance{0x1458414, -50.0f, false, true},
    Distance{0x14583e8, -50.0f, false, true},
    // FUN_0054e8e0 and FUN_00554310: the boxes around props and around effects, x and y, then z.
    Distance{0x14377f0, -80.0f},
    Distance{0x14377f4, -80.0f},
    Distance{0x14377d0, -80.0f},
    Distance{0x1437800, 80.0f},
    Distance{0x1437804, 80.0f},
    Distance{0x14377d4, 80.0f},
    Distance{0x1437c30, -80.0f},
    Distance{0x1437c34, -80.0f},
    Distance{0x1437c18, -80.0f},
    Distance{0x1437c40, 80.0f},
    Distance{0x1437c44, 80.0f},
    Distance{0x1437c1c, 80.0f},
    // FUN_00713020 and FUN_00712c10: elevators.
    Distance{0x14566ac, 100.0f, true},
    Distance{0x1456698, 100.0f, true},
    // FUN_00553050: gems, in its instructions.
    Distance{0x553321, 100.0f, false, true},
    Distance{0x55332b, 100.0f, false, true},
    Distance{0x553335, 100.0f, false, true},
};

// shortcut: objects that scripts create keep their 100 m, past which the game also stops their
// work; scale those of FUN_005184e0 too once missions are known to stand it.
void ScaleDistances(u32 percent) {
    const auto stock = [](const Distance& distance) {
        return distance.squared ? distance.metres * distance.metres : distance.metres;
    };
    if (std::ranges::any_of(Distances, [&](const Distance& distance) {
            return At<float>(Image(distance.address)) != stock(distance);
        })) {
        LOG_ERROR(Render_Vulkan, "GRRport: the game's distances are not the expected ones");
        return;
    }
    for (const Distance& distance : Distances) {
        const float scale =
            static_cast<float>(distance.only_farther ? std::max(percent, 100u) : percent) / 100.0f;
        At<float>(Image(distance.address)) *= distance.squared ? scale * scale : scale;
        Core::Recompiled::Rewritten(Image(distance.address), sizeof(float));
    }
}

template <typename... Args>
void Call(u64 address, Args... args) {
    Core::Recompiled::Call(reinterpret_cast<void PS4_SYSV_ABI (*)(Args...)>(Image(address)),
                           args...);
}

// The last frame whose particles the draw thread has sorted: by where their effects are at that
// moment (FUN_00889a40), so the next frame's job may not move them before.
std::atomic<u32> g_particles_sorted{};

void PS4_SYSV_ABI OnDrawFrame(u32* result, u64 renderer, u64 packet) {
    u32 ignored;
    Call(Exposure, &ignored, renderer + RendererExposure, packet);
    const u64 system = packet + ParticleSystem;
    Call(Particles, system, packet);
    const bool copies =
        At<u8>(Image(MotionBlur)) != 0 ||
        std::ranges::any_of(CopyCounts, [&](u64 at) { return At<u32>(packet + at) != 0; }) ||
        std::ranges::any_of(
            CopySpans, [&](u64 at) { return At<u64>(packet + at) != At<u64>(packet + at + 8); });
    u8& copied = At<u8>(renderer + SceneCopied);
    if (copies) {
        if (copied != 0) {
            Call(Distortion, system, packet, system + DistortionBefore);
        }
        Call(Distortion, system, packet, system + DistortionAfter);
    }
    copied = copies ? 1 : 0;
    g_particles_sorted = At<u32>(packet + PacketFrame);
    *result = Drawn;
}

void PS4_SYSV_ABI OnDraw() {}

void PS4_SYSV_ABI OnEndDevice(u64 device) {
    At<u32>(At<u64>(device + DeviceLabel)) = At<u32>(device + DeviceFrame);
    At<u64>(Image(OpenDevice)) = 0;
    At<u64>(device + DeviceThread) = 0;
}

// The keys a thread holds go into the packet's queue, which is sorted later.
void GiveKeys(ItemMaker& maker) {
    std::atomic_ref count{At<u32>(maker.packet + KeyCount)};
    u32 first = count.load(std::memory_order_relaxed);
    u32 given = 0;
    do {
        given = std::min(maker.key_count, MaxKeys - std::min(first, MaxKeys));
    } while (!count.compare_exchange_weak(first, first + given, std::memory_order_relaxed));
    std::copy_n(maker.keys.begin(), given, At<u64*>(maker.packet + Keys) + first);
    maker.key_count = 0;
}

// Takes size bytes for a thread from its chunk, or from a new one of the shared room.
bool Take(Chunk& chunk, u32 size, u32 chunk_size, u32& shared, u32 room, u32& offset) {
    // The copies in a shared item are of different threads: whole cache lines for each.
    if (size >= 0x100) {
        chunk.next = std::min((chunk.next + 63) & ~63u, chunk.end);
    }
    if (chunk.end - chunk.next < size) {
        std::atomic_ref used{shared};
        u32 first = used.load(std::memory_order_relaxed);
        u32 taken = 0;
        do {
            if (first > room || room - first < size) {
                return false;
            }
            taken = std::min(std::max(size, chunk_size), room - first);
        } while (!used.compare_exchange_weak(first, first + taken, std::memory_order_relaxed));
        chunk = {first, first + taken};
    }
    offset = chunk.next;
    chunk.next += size;
    return true;
}

// Gives the queue an item of a thread's; its key.
u64 AddKey(ItemMaker& maker, u32 item_at, u32 category, u32 variant, u32 id) {
    if (maker.key_count == maker.keys.size()) {
        GiveKeys(maker);
    }
    return maker.keys[maker.key_count++] =
               u64{item_at >> 4} << 32 | category << 24 | (variant & 0xff) << 16 | (id & 0xffff);
}

u64 PS4_SYSV_ABI OnMakeItem(u64 packet, u64* key, u64* item, u32 category, u32 size,
                            ConstantPlace* constants, u32 constants_size, u32 variant, u32 id) {
    ItemMaker& maker = t_maker;
    u32 constants_at = 0;
    u32 item_at = 0;
    if (maker.packet != packet ||
        !Take(maker.constants, (constants_size + 15) & ~15u, ConstantsChunk,
              At<u32>(packet + ConstantsUsed), At<u32>(packet + ConstantsRoom), constants_at) ||
        !Take(maker.items, (size + 15) & ~15u, ItemsChunk, At<u32>(packet + ItemsUsed),
              At<u32>(packet + ItemsRoom), item_at)) {
        // Another thread's item, or no room, for which the game has its own ways.
        return Core::Recompiled::Call(
            reinterpret_cast<decltype(&OnMakeItem)>(const_cast<void*>(g_make_item)), packet, key,
            item, category, size, constants, constants_size, variant, id);
    }
    *constants = {At<u64>(packet + ConstantBlock),
                  static_cast<s32>(At<u32>(packet + ConstantBase) + constants_at), constants_size,
                  0};
    *item = At<u64>(packet + Items) + item_at;
    *key = AddKey(maker, item_at, category, variant, id);
    return 1;
}

// Whole cache lines among the packet's items for a thread; their offset.
bool TakeLines(ItemMaker& maker, u32 size, u32& offset) {
    const u64 items = At<u64>(maker.packet + Items);
    const auto align = [items](u32 at) {
        return static_cast<u32>(((items + at + 63) & ~63ull) - items);
    };
    offset = align(maker.lines.next);
    if (maker.lines.end < offset + size) {
        maker.lines.next = maker.lines.end;
        u32 first;
        if (!Take(maker.lines, size + 64, ItemsChunk, At<u32>(maker.packet + ItemsUsed),
                  At<u32>(maker.packet + ItemsRoom), first)) {
            return false;
        }
        offset = align(first);
    }
    maker.lines.next = offset + size;
    return true;
}

// Makes a background item with room for instances, of which it has one; null without memory for
// it. id: the last part of its key.
BackgroundItem* MakeBackground(ItemMaker& maker, u16 kind, const MakerContext& context, u32 variant,
                               u32 instances, u32 id) {
    const bool wall = kind == BackgroundItem::Wall;
    const u32 category = wall ? WallCategory : StandInCategory;
    const u32 head = wall ? sizeof(WallItem) : 0;
    const u32 bytes = head + instances * 64;
    const u64 items = At<u64>(context.packet + Items);
    if (maker.packet != context.packet) {
        // Main's own few, in memory that is not of whole lines.
        ConstantPlace unused;
        u64 key;
        u64 item;
        const u32 own_head = wall ? sizeof(WallItem) : sizeof(BackgroundItem);
        if ((OnMakeItem(context.packet, &key, &item, category, own_head + 64 + instances * 64,
                        &unused, 0, variant, id) &
             0xff) == 0) {
            return nullptr;
        }
        const u64 matrices = (item + own_head + 63) & ~63ull;
        At<BackgroundItem>(item) = {kind, 1, static_cast<u32>((matrices - items) / 16),
                                    context.material};
        return &At<BackgroundItem>(item);
    }
    u32 lines;
    if (!TakeLines(maker, bytes, lines)) {
        return nullptr;
    }
    u32 at = lines;
    if (!wall && !Take(maker.heads, sizeof(BackgroundItem), ItemsChunk,
                       At<u32>(maker.packet + ItemsUsed), At<u32>(maker.packet + ItemsRoom), at)) {
        return nullptr;
    }
    auto& item = At<BackgroundItem>(items + at);
    item = {kind, 1, (lines + head) / 16, context.material};
    AddKey(maker, at, category, variant, id);
    return &item;
}

// Adds an instance to the material's item of this frame, or to a new one, which made is called for.
// As in FUN_01247d10 and FUN_01244890.
template <typename Made>
void AddInstance(ItemMaker& maker, u16 kind, const MakerContext& context, u32 variant, bool alone,
                 u64 shared_at, Made&& made) {
    const u32 own_id = At<u32>(context.material);
    const auto place = [&](const BackgroundItem& item, u32 instance) {
        std::memcpy(
            &At<u8>(At<u64>(context.packet + Items) + item.matrices * 16ull + instance * 64),
            context.world_view_proj, 64);
    };
    if (alone) {
        if (BackgroundItem* const item = MakeBackground(maker, kind, context, variant, 1, own_id)) {
            made(*item);
            place(*item, 0);
        }
        return;
    }
    auto& shared = At<SharedItem>(context.material + shared_at);
    std::atomic_ref lock{shared.lock};
    while (lock.exchange(1, std::memory_order_acquire) != 0) {
        _mm_pause();
    }
    const s32 frame = At<s32>(context.packet + PacketFrame);
    BackgroundItem* item = nullptr;
    u32 instance = 0;
    if (shared.frame == frame) {
        shared.count++;
        item = reinterpret_cast<BackgroundItem*>(shared.item);
        if (item != nullptr && item->instances < shared.room) {
            instance = item->instances++;
        } else {
            item = nullptr;
            shared.room = 1;
        }
    } else {
        shared.frame = frame;
        shared.room = std::max<u16>(shared.count, 1);
        shared.count = 1;
    }
    if (item == nullptr) {
        item = MakeBackground(maker, kind, context, variant, shared.room,
                              shared.room > 1 ? shared.room : own_id);
        shared.item = reinterpret_cast<u64>(item);
        if (item != nullptr) {
            made(*item);
        }
    }
    lock.store(0, std::memory_order_release);
    if (item != nullptr) {
        place(*item, instance);
    }
}

void PS4_SYSV_ABI OnMakeStandIn(const MakerContext& context, u8 culled, bool fades) {
    const u32 variant = (context.bone_bytes != 0 ? 1u : 0u) | static_cast<u32>(culled) << 2 |
                        (fades ? context.fade & 2 : 0u);
    if ((variant & 3) != 0) {
        Core::Recompiled::Call(
            reinterpret_cast<decltype(&OnMakeStandIn)>(const_cast<void*>(g_make_stand_in)), context,
            culled, fades);
        return;
    }
    AddInstance(t_maker, BackgroundItem::StandIn, context, variant, false, SharedStandIn,
                [](BackgroundItem&) {});
}

// The descriptor of a texture in the copy of the material that is drawn, 0 without.
u64 TextureOf(u64 texture, u32 copy) {
    const u64 own = At<u64>(texture + 0x38 + copy * 0x20ull);
    const u64 found = own != 0 ? own : At<u64>(texture + 0x20);
    return found != 0 ? found + 8 : 0;
}

// As TextureOf for a map, which may be turned off.
u64 MapOf(u64 texture, u32 copy) {
    return At<u8>(texture + 0x18) == 0 ? TextureOf(texture, copy) : 0;
}

u32* PS4_SYSV_ABI OnMakeWall(u32* result, const WallMaterial& material,
                             const MakerContext& context) {
    constexpr u32 Skinned = 1;
    constexpr u32 Normal = 2;
    constexpr u32 Specular = 4;
    constexpr u32 PointLit = 8;
    constexpr u32 Dither = 0x10;
    const u32 variant =
        material.variant | (context.bone_bytes != 0 ? Skinned : 0u) | (context.fade & 2) << 3 |
        (At<u8>(context.packet + PacketShadow) == 0 || context.lights != 0 ? PointLit : 0u);
    const bool plain = !(context.alpha < 1.0f) && !(material.cut > 1e-5f);
    if (!plain || (!context.distant && (variant & (Skinned | PointLit | Dither)) != 0)) {
        return Core::Recompiled::Call(
            reinterpret_cast<decltype(&OnMakeWall)>(const_cast<void*>(g_make_wall)), result,
            material, context);
    }
    *result = At<u32>(Image(MakerResult));
    if (context.distant) {
        OnMakeStandIn(context, material.variant >> 6 & 1, true);
        return result;
    }
    const u32 drawn = context.fixed_shadow ? (variant & ~(Normal | PointLit)) | PointLit : variant;
    const bool alone = context.fixed_shadow || At<u32>(context.model + ModelLights) != 0;
    AddInstance(t_maker, BackgroundItem::Wall, context, drawn, alone, SharedWall,
                [&](BackgroundItem& item) {
                    auto& wall = reinterpret_cast<WallItem&>(item);
                    wall.texture = TextureOf(material.texture, context.copy);
                    wall.specular_map =
                        (drawn & Specular) != 0 ? MapOf(material.specular_map, context.copy) : 0;
                    wall.normal_map =
                        (drawn & Normal) != 0 ? MapOf(material.normal_map, context.copy) : 0;
                    wall.colour = material.colour;
                    wall.surface = material.surface;
                });
    return result;
}

// The copies of the materials' values that models may change, each a thread's at a time.
alignas(64) std::array<std::atomic<bool>, UntouchedCopy> g_copies{};
// The models' numbers, which order the effects of one from those of the others.
alignas(64) std::atomic<u32> g_numbers{};
constexpr u32 NumbersEach = 32;
// A model of the first list, or some of those under one.
struct Models {
    u64 above;
    u32 next;
    u32 end;
};

// Those handed on to threads without work: each one's place is taken once, those before given and
// from taken on wait. The threads that have yet to end the frame's job, and those of them that may
// hand some on.
alignas(64) std::array<Models, 4096> g_shared{};
std::array<std::atomic<bool>, 4096> g_shared_ready{};
alignas(64) std::atomic<u32> g_given{};
std::atomic<u32> g_taken{};
std::atomic<s32> g_running{};
std::atomic<s32> g_busy{};
// Whether a thread makes particles now, whether any has this frame, and the emitters whose
// particles are made.
std::atomic<bool> g_in_particles{};
bool g_particles_begun = false;
std::atomic<u32> g_emitters_made{};

u32 GivenModels() {
    return std::min<u32>(g_given.load(), g_shared.size());
}

bool TakeModels(Models& models) {
    u32 place = g_taken.load();
    while (place < GivenModels()) {
        if (g_taken.compare_exchange_weak(place, place + 1)) {
            while (!g_shared_ready[place].exchange(false, std::memory_order_acquire)) {
                _mm_pause();
            }
            models = g_shared[place];
            return true;
        }
    }
    return false;
}

// The loops this thread is in, the outermost first.
thread_local std::array<Models*, 32> t_loops;
thread_local u32 t_depth = 0;

// Hands half of what the outermost loop with models left has yet to begin on, while more threads
// wait for some than there are.
void HandOn() {
    const s32 idle =
        g_running.load(std::memory_order_relaxed) - g_busy.load(std::memory_order_relaxed);
    if (idle <= 0 || idle <= static_cast<s32>(g_given.load(std::memory_order_relaxed) -
                                              g_taken.load(std::memory_order_relaxed))) {
        return;
    }
    const auto loops = std::span{t_loops}.first(t_depth);
    const auto loop = std::ranges::find_if(loops, [](const Models* l) { return l->next < l->end; });
    if (loop == loops.end()) {
        return;
    }
    if (const u32 place = g_given.fetch_add(1); place < g_shared.size()) {
        Models& left = **loop;
        const u32 middle = left.next + (left.end - left.next) / 2;
        g_shared[place] = {left.above, middle, left.end};
        left.end = middle;
        g_shared_ready[place].store(true, std::memory_order_release);
    }
}

// Some planes by their numbers: 1 or -1 by axis for the corner of a box that is behind one last,
// and their values.
struct PlaneColumns {
    alignas(32) std::array<std::array<float, 16>, 3> sides;
    std::array<std::array<float, 16>, 4> values;
    const Planes* of;
};
// Those that the job's threads test every box against, while it runs.
std::array<PlaneColumns, 2> g_job_planes{};

void ToColumns(const Planes& planes, PlaneColumns& columns) {
    columns = {};
    for (u32 plane = 0; plane < std::min<u32>(planes.count, planes.planes.size()); plane++) {
        for (u32 axis = 0; axis < 3; axis++) {
            columns.sides[axis][plane] = (planes.corners[plane] >> axis & 1) != 0 ? -1.0f : 1.0f;
        }
        for (u32 value = 0; value < 4; value++) {
            columns.values[value][plane] = planes.planes[plane][value];
        }
    }
    columns.of = &planes;
}

// Other threads wrote the models and what they point to, so each line of them is a wait for the
// memory unless it is asked for some models ahead.
void Fetch(u64 address) {
    // Not _mm_prefetch, whose hints mean others with the Windows headers.
    __builtin_prefetch(reinterpret_cast<const void*>(address));
}

// The addresses a walk of Main's came by, this frame's over the last one's. They are only asked
// for, never read: what was there may be gone.
constexpr u32 WalkKept = 16384;
constexpr u32 WalkAhead = 8;
struct Walk {
    u64 place;
    std::array<u64, WalkKept + WalkAhead> seen;
};
alignas(64) std::array<Walk, 4> g_walks{};

// Notes where the walk is and asks for the lines of what came some steps later the last time.
// Changes r8 to r10 and the flags.
void WriteWalk(Xbyak::CodeGenerator& c, Walk& walk, const Xbyak::Reg64& one,
               std::initializer_list<int> lines) {
    using namespace Xbyak::util;
    constexpr int Seen = offsetof(Walk, seen);
    c.mov(r8, reinterpret_cast<u64>(&walk));
    c.mov(r9, ptr[r8]);
    c.mov(r10, ptr[r8 + r9 * 8 + Seen + WalkAhead * 8]);
    c.mov(ptr[r8 + r9 * 8 + Seen], one);
    c.inc(r9d);
    c.and_(r9d, WalkKept - 1);
    c.mov(ptr[r8], r9);
    for (const int line : lines) {
        c.prefetcht0(ptr[r10 + line]);
    }
}

// The boxes of a model's drawers, which FUN_00436a60 reads one by one with much work between.
void PS4_SYSV_ABI OnPartBoxes(u64 model) {
    const u64 parts = At<u64>(model + ModelTables) + At<s32>(model + ModelParts);
    const u32 count = std::min(At<u32>(model + ModelPartCount), 64u);
    for (u32 i = 0; i < count; i++) {
        const u64 drawer = At<u64>(parts + i * PartStride);
        Fetch(drawer + DrawerBox);
        Fetch(drawer + DrawerBox + 0x1f);
    }
}

// Whether what is shown at some levels of detail, or from no negative distance between two, is of
// the one that is drawn.
bool InReach(const Detail& detail, u8 first, u8 last, float nearest, float farthest) {
    return nearest >= 0.0f ? nearest <= detail.distance && detail.distance < farthest
                           : first <= detail.level && detail.level <= last;
}

// Whether a model under one is in reach.
bool InReach(u64 above, const Under& under) {
    return InReach(At<Detail>(above + ModelDetail), under.first_detail, under.last_detail,
                   under.nearest, under.farthest);
}

// What FUN_0066dd30 reads of a visible model's first parts, a step further along their pointers
// each time: what FetchModel left of the model; the parts; of those in reach, their drawers and
// nodes; the drawers' first materials and where the nodes' matrices are; those.
constexpr u32 PartSteps = 5;
void FetchParts(u64 model, u32 step) {
    constexpr u32 Most = 4;
    if (step == 0) {
        for (const u64 field : {0x18, 0x40, 0x78, 0x90, 0x178, 0x1d0, 0x20f}) {
            Fetch(model + field);
        }
        return;
    }
    const u64 tables = At<u64>(model + ModelTables);
    const u64 parts = tables + At<s32>(model + ModelParts);
    const u64 nodes = tables + At<s32>(model + ModelNodes);
    const u32 count = std::min(At<u32>(model + ModelPartCount), Most);
    for (u32 i = 0; i < count; i++) {
        const u64 part = parts + i * PartStride;
        if (step == 1) {
            Fetch(part);
            Fetch(part + PartStride - 1);
            continue;
        }
        if (!InReach(At<Detail>(model + ModelDetail), At<u8>(part + PartFirstDetail),
                     At<u8>(part + PartLastDetail), At<float>(part + PartNearest),
                     At<float>(part + PartFarthest))) {
            continue;
        }
        const u64 drawer = At<u64>(part);
        const u64 node_place = nodes + At<u16>(part + PartNode) * 8ull;
        if (step == 2) {
            Fetch(drawer + DrawerMaterialCount);
            Fetch(drawer + DrawerParameters);
            Fetch(drawer + DrawerMaterials);
            Fetch(node_place);
            continue;
        }
        const u64 node = At<u64>(node_place);
        if (step == 3) {
            Fetch(node + NodeMatrices);
            if (drawer != 0) {
                Fetch(At<u64>(drawer + DrawerMaterials) + MaterialFlags);
            }
        } else if (node != 0) {
            const u64 matrix = At<u64>(node + NodeMatrices) + At<u16>(part + PartMatrix) * 64ull;
            Fetch(matrix);
            Fetch(matrix + 63);
        }
    }
}

void MakeItems(u64 packet, u64 model) {
    ItemMaker& maker = t_maker;
    const bool changes = (At<u64>(model + ModelParameters) | At<u64>(model + ModelTextures)) != 0;
    u32 copy = UntouchedCopy;
    while (changes && copy == UntouchedCopy) {
        const auto free = std::ranges::find_if(
            g_copies, [](auto& taken) { return !taken.exchange(true, std::memory_order_acquire); });
        copy = static_cast<u32>(free - g_copies.begin());
    }
    if (maker.number % NumbersEach == 0) {
        maker.number = g_numbers.fetch_add(NumbersEach, std::memory_order_relaxed);
    }
    u32 ignored;
    Call(DrawModel, &ignored, packet, model, copy, ++maker.number);
    if (changes) {
        g_copies[copy].store(false, std::memory_order_release);
    }
}

void MakeNext(ItemMaker& maker) {
    MakeItems(maker.packet, maker.visible[maker.made++ % VisibleAhead]);
}

// Makes a visible model's items, some models later.
void PS4_SYSV_ABI OnPushVisible(u64 packet, u64 model) {
    ItemMaker& maker = t_maker;
    if (maker.packet != packet) {
        MakeItems(packet, model);
        return;
    }
    if (maker.pushed - maker.made == VisibleAhead) {
        MakeNext(maker);
    }
    maker.visible[maker.pushed++ % VisibleAhead] = model;
    for (u32 step = 0; step < PartSteps && maker.pushed - maker.made > step; step++) {
        FetchParts(maker.visible[(maker.pushed - 1 - step) % VisibleAhead], step);
    }
}

// Whether a model under one is shown this frame, and how. As the game's loop has it, but for a
// count of those not shown, which nothing reads.
bool IsShown(u64 above, const Under& under) {
    const Fade& from = At<Fade>(above + ModelFade);
    Fade& fade = At<Fade>(under.model + ModelFade);
    const bool shown = At<u32>(under.model + ModelHidden) == 0 && InReach(above, under);
    if (fade.frame + 1 != from.frame) {
        fade = shown ? Fade{Fade::Shown, 1.0f} : Fade{};
    }
    fade.frame = from.frame;
    const float step = At<float>(Image(FrameSeconds));
    if (shown && (from.state & Fade::Shown) != 0) {
        const float amount =
            (from.state & Fade::Leaving) == 0 ? fade.amount + (step + step) : from.amount;
        fade.state = amount >= 1.0f ? Fade::Shown : Fade::Entering;
        fade.amount = amount >= 1.0f ? 1.0f : amount;
        return true;
    }
    if (fade.state == Fade::None) {
        return false;
    }
    const float amount = fade.amount + step * -2.0f;
    fade.state = amount > 0.0f ? Fade::Leaving : Fade::None;
    fade.amount = amount > 0.0f ? amount : 0.0f;
    return amount > 0.0f;
}

// What the culling reads of a model itself, or, out of reach, IsShown.
void FetchModel(u64 above, const Under& under) {
    if (!InReach(above, under)) {
        Fetch(under.model + ModelInUse);
        Fetch(under.model + ModelFade);
        return;
    }
    for (const u64 field : {0xa0, 0xbf, 0xe3, 0x158, 0x190, 0x1b7, 0x220, 0x254, 0x277}) {
        Fetch(under.model + field);
    }
}

void CullUnder(u64 packet, Models models) {
    const Under* const under =
        &At<Under>(At<u64>(models.above + ModelTables) + At<s32>(models.above + UnderOffset));
    const bool listed = t_depth < t_loops.size();
    if (listed) {
        t_loops[t_depth++] = &models;
    }
    u32 fetched = models.next;
    while (models.next < models.end) {
        for (; fetched < std::min(models.next + ModelsAhead, models.end); fetched++) {
            FetchModel(models.above, under[fetched]);
        }
        const Under& one = under[models.next++];
        if (At<u8>(one.model + ModelInUse) != 0 && IsShown(models.above, one)) {
            HandOn();
            u32 ignored;
            Call(CullModel, &ignored, packet, one.model);
        }
    }
    t_depth -= listed ? 1 : 0;
}

void PS4_SYSV_ABI OnModelsUnder(u64 packet, u64 model) {
    CullUnder(packet, {model, 0, At<u32>(model + UnderCount)});
}

// The next model of the first list, 0 without one now. A thread is busy before it takes one.
u64 NextModel(ModelList& list) {
    const std::atomic_ref claimed{list.claimed};
    u32 index = claimed.load();
    while (index < std::atomic_ref{list.written}.load(std::memory_order_acquire)) {
        if (!claimed.compare_exchange_weak(index, index + 1)) {
            continue;
        }
        if (const u64 model = list.models[index]; model != 0) {
            return model;
        }
        index++;
    }
    return 0;
}

bool HasModel(ModelList& list) {
    return std::atomic_ref{list.claimed}.load() < std::atomic_ref{list.written}.load() ||
           g_taken.load() < GivenModels();
}

bool HasEmitter(u64 packet) {
    return g_emitters_made.load(std::memory_order_relaxed) <
           std::atomic_ref{At<u32>(packet + EmitterCount)}.load(std::memory_order_acquire);
}

// Makes the particles of the emitters found so far, unless another thread does.
bool MakeParticles(u64 packet) {
    if (g_in_particles.load(std::memory_order_relaxed) ||
        g_in_particles.exchange(true, std::memory_order_acquire)) {
        return false;
    }
    if (!g_particles_begun) {
        g_particles_begun = true;
        Call(ResetParticles, packet + ParticleSystem);
        Call(BeginParticles, packet + ParticleSystem);
    }
    while (HasEmitter(packet)) {
        u32 ignored;
        Call(MakeEmitter, &ignored, packet, At<u64*>(packet + Emitters)[g_emitters_made]);
        g_emitters_made++;
    }
    g_in_particles.store(false, std::memory_order_release);
    return true;
}

void PS4_SYSV_ABI OnModels(u64 packet) {
    ModelList& list = At<ModelList>(packet + CullList);
    ItemMaker& maker = t_maker;
    maker.packet = packet;
    while (true) {
        while (const u64 model = NextModel(list)) {
            u32 ignored;
            Call(CullModel, &ignored, packet, model);
        }
        for (Models models; TakeModels(models);) {
            CullUnder(packet, models);
        }
        while (maker.made != maker.pushed) {
            MakeNext(maker);
        }
        g_busy--;
        // Main adds to the list until it has its end, and a busy thread may hand models on: those
        // that none takes it takes itself before it stops being busy.
        bool ended = false;
        for (u32 waits = 1; !HasModel(list) && !ended; waits++) {
            const bool listed =
                std::atomic_ref{list.claimed}.load() >= std::atomic_ref{list.end}.load();
            ended = listed && g_busy.load() == 0;
            // Without them sorted yet the last thread makes all of this frame's.
            if (listed && g_particles_sorted.load() + 1 == At<u32>(packet + PacketFrame) &&
                HasEmitter(packet) && MakeParticles(packet)) {
                continue;
            }
            for (u32 i = 0; i < std::min(waits, 8u); i++) {
                _mm_pause();
            }
            if (waits > 4000) {
                std::this_thread::yield();
            }
        }
        if (ended) {
            break;
        }
        g_busy++;
    }
    GiveKeys(maker);
    maker.packet = 0;
    maker.number = 0;
    maker.pushed = 0;
    maker.made = 0;
    maker.items = {};
    maker.constants = {};
    maker.heads = {};
    maker.lines = {};
    // The next job can begin as soon as the last has woken Main.
    if (g_running.fetch_sub(1) != 1) {
        return;
    }
    for (PlaneColumns& columns : g_job_planes) {
        columns.of = nullptr;
    }
    MakeParticles(packet);
    Call(EndParticles, packet + ParticleSystem);
    for (const u64 semaphore : JobEnds) {
        Call(Signal, At<u64>(Image(Renderer)) + semaphore, 1);
    }
}

void PS4_SYSV_ABI OnStartJob(u64 renderer) {
    for (const u64 semaphore : NoSemaphores) {
        At<u32>(renderer + semaphore) = 0;
    }
    g_running = 2 * ThreadsEach;
    g_busy = 2 * ThreadsEach;
    g_given = 0;
    g_taken = 0;
    g_numbers = 0;
    for (Walk& walk : g_walks) {
        walk.place = 0;
    }
    g_particles_begun = false;
    g_emitters_made = 0;
    const u64 packet = At<u64>(renderer + RendererPacket);
    FieldOfView::KeepShare(At<u32>(packet + PacketFrame));
    for (u32 i = 0; i < JobPlanes.size(); i++) {
        ToColumns(At<Planes>(packet + JobPlanes[i]), g_job_planes[i]);
    }
    Call(Signal, renderer + CullStart, ThreadsEach);
    Call(Signal, renderer + DrawStart, ThreadsEach);
}

// Four passes over the keys, by a byte each, which end where they began.
void PS4_SYSV_ABI OnSortKeys(u64 packet) {
    static std::array<u64, MaxKeys> other;
    const u32 count = std::min(At<u32>(packet + KeyCount), MaxKeys);
    u64* from = At<u64*>(packet + Keys);
    u64* to = other.data();
    std::array<std::array<u32, 256>, 4> places{};
    for (u32 i = 0; i < count; i++) {
        for (u32 byte = 0; byte < places.size(); byte++) {
            places[byte][(from[i] >> (byte * 8)) & 0xff]++;
        }
    }
    // The keys' highest byte is their category.
    u32* const counts = &At<u32>(packet + CategoryCounts);
    std::copy_n(places[3].begin(), QueueCategories, counts);
    for (u32 byte = 0; byte < places.size(); byte++) {
        std::exclusive_scan(places[byte].begin(), places[byte].end(), places[byte].begin(), 0u);
        for (u32 i = 0; i < count; i++) {
            to[places[byte][(from[i] >> (byte * 8)) & 0xff]++] = from[i];
        }
        std::swap(from, to);
    }
    std::exclusive_scan(counts, counts + QueueCategories, &At<u32>(packet + CategoryFirsts), 0u);
}

u32* PS4_SYSV_ABI OnPrepassItem(u32* result) {
    *result = At<u32>(Image(Success));
    return result;
}

u32 PS4_SYSV_ABI OnCascadesOfBox(u64 shadow, const float* centre, const float* half, u32 asked) {
    if (At<u32>(shadow) != 2) {
        return ~0u;
    }
    if (asked == 0) {
        return 0;
    }
    // The least and the most of the eight corners' places, each the row sum of a product by axis.
    __m128 least = _mm_setzero_ps();
    __m128 most = _mm_setzero_ps();
    for (u32 axis = 0; axis < 3; axis++) {
        const __m128 row = _mm_loadu_ps(&At<float>(shadow + ShadowViewProj + axis * 16));
        const __m128 a = _mm_mul_ps(_mm_set1_ps(centre[axis] + half[axis]), row);
        const __m128 b = _mm_mul_ps(_mm_set1_ps(centre[axis] - half[axis]), row);
        least = _mm_add_ps(least, _mm_min_ps(a, b));
        most = _mm_add_ps(most, _mm_max_ps(a, b));
    }
    const __m128 translation = _mm_loadu_ps(&At<float>(shadow + ShadowViewProj + 3 * 16));
    least = _mm_add_ps(least, translation);
    most = _mm_add_ps(most, translation);
    const auto sum = [](__m128 v, bool with_z) {
        const __m128 squares = _mm_mul_ps(v, v);
        const __m128 xy = _mm_add_ss(squares, _mm_shuffle_ps(squares, squares, 1));
        return _mm_cvtss_f32(with_z ? _mm_add_ss(_mm_shuffle_ps(squares, squares, 2), xy) : xy);
    };
    const __m128 zero = _mm_setzero_ps();
    u32 found = 0;
    for (u32 i = 0; i < 4; i++) {
        if (((asked >> i) & 1) == 0) {
            continue;
        }
        const u64 cascade = shadow + ShadowCascades + i * CascadeStride;
        const __m128 from = _mm_loadu_ps(&At<float>(cascade));
        const __m128 to = _mm_loadu_ps(&At<float>(cascade + CascadeGreatest));
        const __m128 outside = _mm_max_ps(_mm_max_ps(_mm_sub_ps(least, to), zero),
                                          _mm_max_ps(_mm_sub_ps(from, most), zero));
        const __m128 scale = _mm_loadl_pi(zero, &At<__m64>(cascade + CascadeScale));
        // A box too small to matter in a cascade is out of it.
        if (sum(outside, true) == 0.0f &&
            sum(_mm_mul_ps(_mm_sub_ps(most, least), scale), false) >= 0x1.a36e2ep-16f) {
            found |= 1u << i;
        }
    }
    return found;
}

// Two rows of a by b, whose rows are in both halves, summed in the game's order.
__m256 Multiply(__m256 a, const std::array<__m256, 4>& b) {
    __m256 sum = _mm256_add_ps(_mm256_mul_ps(_mm256_permute_ps(a, 0x00), b[0]),
                               _mm256_mul_ps(_mm256_permute_ps(a, 0x55), b[1]));
    sum = _mm256_add_ps(sum, _mm256_mul_ps(_mm256_permute_ps(a, 0xaa), b[2]));
    return _mm256_add_ps(sum, _mm256_mul_ps(_mm256_permute_ps(a, 0xff), b[3]));
}

std::array<__m256, 4> Rows(u64 matrix) {
    std::array<__m256, 4> rows;
    for (u32 i = 0; i < 4; i++) {
        rows[i] = _mm256_broadcast_ps(&At<__m128>(matrix + i * 16));
    }
    return rows;
}

__m128 PS4_SYSV_ABI OnPartMatrices(u64 frame, const float* part, u64 packet) {
    const auto above = Rows(frame - FrameWorld);
    const auto view = Rows(packet + PacketView);
    const auto proj = Rows(packet + PacketProj);
    __m256 in_view;
    for (u32 half = 0; half < 2; half++) {
        const __m256 world = Multiply(_mm256_loadu_ps(part + half * 8), above);
        _mm256_storeu_ps(&At<float>(frame - FrameWorld + half * 32), world);
        in_view = Multiply(world, view);
        _mm256_storeu_ps(&At<float>(frame - FrameWorldViewProj + half * 32),
                         Multiply(in_view, proj));
    }
    const __m128 place = _mm256_extractf128_ps(in_view, 1);
    _mm_storeh_pi(&At<__m64>(frame - FramePlace), place);
    return place;
}

// The box's corner that has centre - half size on the axes whose bits are set.
__m128 Corner(__m128 centre, __m128 half, u32 bits) {
    const __m128i lanes = _mm_set_epi32(0, 4, 2, 1);
    const __m128i set = _mm_and_si128(_mm_set1_epi32(static_cast<int>(bits)), lanes);
    const __m128 less = _mm_castsi128_ps(_mm_cmpeq_epi32(set, lanes));
    return _mm_blendv_ps(_mm_add_ps(centre, half), _mm_sub_ps(centre, half), less);
}

// A corner's distance to a plane, summed in the game's order.
float Distance(__m128 corner, const std::array<float, 4>& plane, float w) {
    const __m128 products = _mm_mul_ps(corner, _mm_loadu_ps(plane.data()));
    const __m128 xy = _mm_add_ss(products, _mm_shuffle_ps(products, products, 1));
    return _mm_cvtss_f32(_mm_add_ss(xy, _mm_shuffle_ps(products, products, 2))) + w * plane[3];
}

u16 PS4_SYSV_ABI OnNearRegions(u64 packet, const float* box) {
    const __m128 centre = _mm_loadu_ps(box);
    const __m128 half = _mm_loadu_ps(box + 4);
    const __m128 least = _mm_sub_ps(centre, half);
    const __m128 most = _mm_add_ps(centre, half);
    u16 out = 0x101;
    for (u32 i = 0; i < Regions.size(); i++) {
        const Region& region = At<Region>(packet + Regions[i]);
        const __m128 over = _mm_and_ps(_mm_cmple_ps(least, _mm_loadu_ps(region.most.data())),
                                       _mm_cmple_ps(_mm_loadu_ps(region.least.data()), most));
        if ((_mm_movemask_ps(over) & 7) != 7 ||
            !(Distance(Corner(centre, half, region.corner), region.plane, 1.0f) <= 0.0f)) {
            break;
        }
        out &= static_cast<u16>(~(1u << (8 * i)));
    }
    return out;
}

// The planes, a bit each, that a box's corner is behind: the last one to be (way 1), or the first
// (way -1). Summed in the game's order.
u32 Behind(const PlaneColumns& columns, const float* centre, const float* half, float way) {
    const float w = centre[3] + 0.0f * half[3];
    u32 behind = 0;
    for (u32 i = 0; i < 16; i += 8) {
        const auto product = [&](u32 axis) {
            const __m256 corner =
                _mm256_add_ps(_mm256_mul_ps(_mm256_load_ps(&columns.sides[axis][i]),
                                            _mm256_set1_ps(half[axis] * way)),
                              _mm256_set1_ps(centre[axis]));
            return _mm256_mul_ps(corner, _mm256_load_ps(&columns.values[axis][i]));
        };
        const __m256 xyz = _mm256_add_ps(_mm256_add_ps(product(0), product(1)), product(2));
        const __m256 distance = _mm256_add_ps(
            xyz, _mm256_mul_ps(_mm256_set1_ps(w), _mm256_load_ps(&columns.values[3][i])));
        behind |= static_cast<u32>(
                      _mm256_movemask_ps(_mm256_cmp_ps(distance, _mm256_setzero_ps(), _CMP_GT_OQ)))
                  << i;
    }
    return behind;
}

// Whether a box is behind any of the planes, and which: the one that the last box was behind, else
// the first.
bool IsBehind(const PlaneColumns& columns, u32& failed, const float* centre, const float* half,
              u32 last) {
    const u32 behind = Behind(columns, centre, half, 1.0f);
    if (behind == 0) {
        failed = 0;
        return false;
    }
    const bool again = last < 16 && (behind >> last & 1) != 0;
    failed = again ? last : static_cast<u32>(std::countr_zero(behind));
    return true;
}

const PlaneColumns& ColumnsOf(const Planes& planes, PlaneColumns& own) {
    for (const PlaneColumns& columns : g_job_planes) {
        if (columns.of == &planes) {
            return columns;
        }
    }
    ToColumns(planes, own);
    return own;
}

void PS4_SYSV_ABI OnBoxInPlanes(const Planes& planes, u32& result, u32& failed, const float* centre,
                                const float* half, u32 last) {
    PlaneColumns own;
    const PlaneColumns& columns = ColumnsOf(planes, own);
    if (IsBehind(columns, failed, centre, half, last)) {
        result = 0;
        return;
    }
    result = Behind(columns, centre, half, -1.0f) != 0 ? 1 : 2;
}

u64 PS4_SYSV_ABI OnPartInPlanes(const Planes& planes, u32& failed, const float* centre,
                                const float* half, u32 last) {
    PlaneColumns own;
    return IsBehind(ColumnsOf(planes, own), failed, centre, half, last);
}

// The least and the most of the corners' places (xmm7 and xmm15: x and y, xmm4 and xmm14: z and w)
// and of what these hold: centre (xmm12, xmm13) +- half size (xmm10, xmm11) by the bone's matrix,
// whose rows are halved alike from rbp - 0x90 down. Each is the row sum of a product by axis, as
// the corners' places are.
void WriteBoxCorners(Xbyak::CodeGenerator& c) {
    using namespace Xbyak::util;
    const std::array sides{xmm0, xmm1};
    const std::array depths{xmm2, xmm3};
    c.vaddps(xmm0, xmm12, xmm10);
    c.vsubps(xmm1, xmm12, xmm10);
    c.vaddps(xmm2, xmm13, xmm11);
    c.vsubps(xmm3, xmm13, xmm11);
    for (int half = 0; half < 2; half++) {
        const auto row = [half](int axis) { return ptr[rbp - 0x90 - 0x20 * axis - 0x10 * half]; };
        for (int axis = 0; axis < 3; axis++) {
            const auto& ends = axis == 2 ? depths : sides;
            const u8 lane = axis == 1 ? 0x55 : 0;
            c.vshufps(xmm5, ends[0], ends[0], lane);
            c.vshufps(xmm6, ends[1], ends[1], lane);
            c.vmulps(xmm5, xmm5, row(axis));
            c.vmulps(xmm6, xmm6, row(axis));
            c.vminps(xmm10, xmm5, xmm6);
            c.vmaxps(xmm11, xmm5, xmm6);
            if (axis == 0) {
                c.vmovaps(xmm8, xmm10);
                c.vmovaps(xmm9, xmm11);
            } else {
                c.vaddps(xmm8, xmm8, xmm10);
                c.vaddps(xmm9, xmm9, xmm11);
            }
        }
        c.vshufps(xmm5, xmm13, xmm13, 0x55);
        c.vmulps(xmm5, xmm5, row(3));
        c.vaddps(xmm8, xmm8, xmm5);
        c.vaddps(xmm9, xmm9, xmm5);
        const Xbyak::Xmm least = half == 0 ? xmm7 : xmm4;
        const Xbyak::Xmm most = half == 0 ? xmm15 : xmm14;
        c.vminps(least, xmm8, least);
        c.vmaxps(most, xmm9, most);
    }
}

// The last arguments' sines, each thread's own.
float PS4_SYSV_ABI OnSwaySine(float argument) {
    struct Known {
        u32 argument;
        float sine;
    };
    // The sine of 0 is 0, as all are at first.
    thread_local std::array<Known, 16> t_known{};
    const u32 bits = std::bit_cast<u32>(argument);
    Known& known = t_known[(bits ^ bits >> 8 ^ bits >> 16) % t_known.size()];
    if (known.argument != bits) {
        const auto sine = reinterpret_cast<float PS4_SYSV_ABI (*)(float, u32, u32)>(Image(Sine));
        known = {bits, Core::Recompiled::Call(sine, argument, 0, 0)};
    }
    return known.sine;
}

void Apply(std::span<const Patch> cut) {
    const auto byte = [](std::string_view hex, size_t i) {
        u8 value = 0;
        std::from_chars(hex.data() + i * 2, hex.data() + i * 2 + 2, value, 16);
        return value;
    };
    for (const Patch& patch : cut) {
        for (size_t i = 0; i < patch.stock.size() / 2; i++) {
            if (At<u8>(Image(patch.address) + i) != byte(patch.stock, i)) {
                LOG_ERROR(Render_Vulkan,
                          "GRRport: the game's code at {:#x} is not the expected one",
                          patch.address);
                return;
            }
        }
    }
    for (const Patch& patch : cut) {
        for (size_t i = 0; i < patch.bytes.size() / 2; i++) {
            At<u8>(Image(patch.address) + i) = byte(patch.bytes, i);
        }
    }
}

} // namespace

void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    using namespace Xbyak::util;
    g_module_base = module_base;
    using Core::Recompiled::Host;
    const auto replace = [&](const Hooks::Entry& entry, const Core::Recompiled::Replacement& target,
                             const void** original = nullptr) {
        if (Hooks::Replace(module_base, entry, c, capacity, target, original) !=
            Hooks::Result::Hooked) {
            LOG_ERROR(Render_Vulkan,
                      "GRRport: the game's drawing at {:#x} is not the expected code",
                      entry.address);
        }
    };
    replace(DrawFrame, Host<&OnDrawFrame>);
    replace(Draw, Host<&OnDraw>);
    replace(DrawIndexed, Host<&OnDraw>);
    replace(EndDevice, Host<&OnEndDevice>);
    replace(StartJob, Host<&OnStartJob>);
    replace(CullModels, Host<&OnModels>);
    replace(DrawModels, Host<&OnModels>);
    replace(MakeItem, Host<&OnMakeItem>, &g_make_item);
    replace(MakeWall, Host<&OnMakeWall>, &g_make_wall);
    replace(MakeStandIn, Host<&OnMakeStandIn>, &g_make_stand_in);
    replace(PrepassItem, Host<&OnPrepassItem>);
    replace(SortKeys, Host<&OnSortKeys>);
    replace(CascadesOfBox, Host<&OnCascadesOfBox>);
    replace(BoxInPlanes, Host<&OnBoxInPlanes>);
    replace(PartInPlanes, Host<&OnPartInPlanes>);
    std::ranges::for_each(Cuts, &Apply);
    for (const Patch& patch : Cuts | std::views::join) {
        Core::Recompiled::Rewritten(Image(patch.address), patch.bytes.size() / 2);
    }
    ScaleDistances(Settings::Get().graphics.object_distance);
    Scripts::Change(CrowdScript,
                    {{RemoveCrowd, RemoveNamedCrowd}, {AwaitRemoval, AwaitRemovalOrEnd}});
    if (capacity - c.getSize() < 2048) {
        LOG_ERROR(Render_Vulkan, "GRRport: no room for the game's drawing");
        return;
    }
    const u8* const push = c.getCurr();
    c.mov(rdi, ptr[rbp - 0x78]);
    c.mov(rsi, ptr[rbp - 0x80]);
    Hooks::Call(c, Host<&OnPushVisible>);
    c.jmp(reinterpret_cast<const void*>(Image(VisiblePushed)), Xbyak::CodeGenerator::T_NEAR);
    replace(PushVisible, push);
    const u8* const under = c.getCurr();
    c.mov(rdi, ptr[rbp - 0x78]);
    c.mov(rsi, r13);
    Hooks::Call(c, Host<&OnModelsUnder>);
    c.jmp(reinterpret_cast<const void*>(Image(ModelsUnderEnd)), Xbyak::CodeGenerator::T_NEAR);
    replace(ModelsUnder, under);
    const u8* const corners = c.getCurr();
    WriteBoxCorners(c);
    c.jmp(reinterpret_cast<const void*>(Image(BoxCornersEnd)), Xbyak::CodeGenerator::T_NEAR);
    replace(BoxCorners, corners);
    const u8* const matrices = c.getCurr();
    c.push(rsi);
    c.sub(rsp, 8);
    c.mov(rdi, rbp);
    c.mov(rdx, ptr[rbp - 0x190]);
    Hooks::Call(c, Host<&OnPartMatrices>);
    c.vmovaps(xmm9, xmm0);
    c.add(rsp, 8);
    c.pop(rsi);
    c.jmp(reinterpret_cast<const void*>(Image(PartMatricesEnd)), Xbyak::CodeGenerator::T_NEAR);
    replace(PartMatrices, matrices);
    const u8* const regions = c.getCurr();
    c.mov(rdi, ptr[rbp - 0x190]);
    c.lea(rsi, ptr[r13 + 0x30]);
    Hooks::Call(c, Host<&OnNearRegions>);
    c.mov(word[rbp - 0x3e], ax);
    c.mov(rsi, ptr[rbp - 0x198]);
    c.jmp(reinterpret_cast<const void*>(Image(NearRegionsEnd)), Xbyak::CodeGenerator::T_NEAR);
    replace(NearRegions, regions);
    for (const Hooks::Entry& sine : SwaySines) {
        const u8* const code = c.getCurr();
        Hooks::Call(c, Host<&OnSwaySine>);
        c.jmp(reinterpret_cast<const void*>(Image(sine.address + sine.size)),
              Xbyak::CodeGenerator::T_NEAR);
        replace(sine, code);
    }
    // Runs code before the instructions at an entry, which follow it unchanged.
    const auto before = [&](const Hooks::Entry& entry, auto&& write) {
        const u8* const code = c.getCurr();
        write();
        for (u32 i = 0; i < entry.size; i++) {
            c.db(entry.bytes[i]);
        }
        c.jmp(reinterpret_cast<const void*>(Image(entry.address + entry.size)),
              Xbyak::CodeGenerator::T_NEAR);
        replace(entry, code);
    };
    before(PartBoxes, [&] {
        c.mov(rdi, r12);
        Hooks::Call(c, Host<&OnPartBoxes>);
    });
    before(DetailMultiplier, [&] {
        Xbyak::Label world;
        c.mov(rcx, reinterpret_cast<u64>(&g_world_detail));
        c.cmp(byte[rbx + ModelIsCharacter], 0);
        c.je(world);
        c.mov(rcx, reinterpret_cast<u64>(&g_character_detail));
        c.L(world);
    });
    const Settings::Quality density = Settings::Get().graphics.pedestrian_density;
    for (const auto& [entry, count] : PedestrianCounts) {
        if (density == Settings::Quality::Original) {
            break;
        }
        const u8* const code = c.getCurr();
        for (u32 i = 0; i < entry.size; i++) {
            c.db(entry.bytes[i]);
        }
        // Half or a quarter, rounded up, which keeps the people who stand alone.
        c.neg(count.cvt32());
        c.sar(count.cvt32(), density == Settings::Quality::Lowest ? 2 : 1);
        c.neg(count.cvt32());
        c.jmp(reinterpret_cast<const void*>(Image(entry.address + entry.size)),
              Xbyak::CodeGenerator::T_NEAR);
        replace(entry, code);
    }
    before(DistrictBox, [&] {
        c.mov(rdi, r14);
        Hooks::Call(c, Host<&OnDistrictBox>);
    });
    before(SceneWalk, [&] { WriteWalk(c, g_walks[0], r15, {0x148, 0x190, 0x1c0}); });
    before(TaskWalk, [&] { WriteWalk(c, g_walks[1], rcx, {-0x48, -0x2c, 0x10, 0x20}); });
    before(NearWalk, [&] { WriteWalk(c, g_walks[2], rbx, {0x10, 0x30}); });
    before(FreeWalk, [&] { WriteWalk(c, g_walks[3], rdx, {0}); });
    before(BonePlaces, [&] {
        Xbyak::Label next;
        c.mov(r8, ptr[r14 + 0x38]);
        c.xor_(r9d, r9d);
        c.L(next);
        c.mov(r10, ptr[r8 + r9 * 8]);
        c.prefetcht0(ptr[r10 + 0x28]);
        c.inc(r9d);
        c.cmp(r9d, ebx);
        c.jb(next);
    });
}

void SetDetail(u32 world, u32 characters) {
    g_world_detail = OwnDetail * static_cast<float>(world) / 100.0f;
    g_character_detail = OwnDetail * static_cast<float>(characters) / 100.0f;
}

} // namespace GrrPort::Grr::GameWork
