// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <numeric>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_messagebox.h>
#include <fmt/format.h>
#include "common/logging/log.h"
#include "common/thread.h"
#include "core/debug_state.h"
#include "core/language/language.h"
#include "graphics/grrport/crash_catcher.h"
#include "graphics/grrport/frame_stats.h"
#include "graphics/grrport/grr/casters.h"
#include "graphics/grrport/grr/cull.h"
#include "graphics/grrport/grr/device.h"
#include "graphics/grrport/grr/dof.h"
#include "graphics/grrport/grr/exposure.h"
#include "graphics/grrport/grr/frame_generation.h"
#include "graphics/grrport/grr/low_latency.h"
#include "graphics/grrport/grr/meshes.h"
#include "graphics/grrport/grr/motion.h"
#include "graphics/grrport/grr/particles.h"
#include "graphics/grrport/grr/renderer.h"
#include "graphics/grrport/grr/scene.h"
#include "graphics/grrport/grr/scene_ring.h"
#include "graphics/grrport/grr/screen.h"
#include "graphics/grrport/grr/shaders/grr_bloom_across_frag.h"
#include "graphics/grrport/grr/shaders/grr_bloom_blur_frag.h"
#include "graphics/grrport/grr/shaders/grr_bloom_blur_twice_frag.h"
#include "graphics/grrport/grr/shaders/grr_bloom_down_frag.h"
#include "graphics/grrport/grr/shaders/grr_bloom_down_once_frag.h"
#include "graphics/grrport/grr/shaders/grr_composite_frag.h"
#include "graphics/grrport/grr/shaders/grr_composite_post_frag.h"
#include "graphics/grrport/grr/shaders/grr_composite_post_tall_frag.h"
#include "graphics/grrport/grr/shaders/grr_composite_tall_frag.h"
#include "graphics/grrport/grr/shaders/grr_composite_vert.h"
#include "graphics/grrport/grr/shaders/grr_contour_geom.h"
#include "graphics/grrport/grr/shaders/grr_cut_frag.h"
#include "graphics/grrport/grr/shaders/grr_debug_frag.h"
#include "graphics/grrport/grr/shaders/grr_debug_vert.h"
#include "graphics/grrport/grr/shaders/grr_delay_comp.h"
#include "graphics/grrport/grr/shaders/grr_effect_frag.h"
#include "graphics/grrport/grr/shaders/grr_effect_half_frag.h"
#include "graphics/grrport/grr/shaders/grr_effect_vert.h"
#include "graphics/grrport/grr/shaders/grr_enemy_fogged_frag.h"
#include "graphics/grrport/grr/shaders/grr_enemy_frag.h"
#include "graphics/grrport/grr/shaders/grr_enemy_geom.h"
#include "graphics/grrport/grr/shaders/grr_enemy_split_vert.h"
#include "graphics/grrport/grr/shaders/grr_enemy_vert.h"
#include "graphics/grrport/grr/shaders/grr_fxaa_frag.h"
#include "graphics/grrport/grr/shaders/grr_fxaa_quad_frag.h"
#include "graphics/grrport/grr/shaders/grr_gain_frag.h"
#include "graphics/grrport/grr/shaders/grr_half_apply_frag.h"
#include "graphics/grrport/grr/shaders/grr_half_depth_frag.h"
#include "graphics/grrport/grr/shaders/grr_half_ink_frag.h"
#include "graphics/grrport/grr/shaders/grr_mesh_fogged_frag.h"
#include "graphics/grrport/grr/shaders/grr_mesh_frag.h"
#include "graphics/grrport/grr/shaders/grr_mesh_leaf_frag.h"
#include "graphics/grrport/grr/shaders/grr_mesh_leaf_vert.h"
#include "graphics/grrport/grr/shaders/grr_mesh_main_frag.h"
#include "graphics/grrport/grr/shaders/grr_mesh_main_lit_frag.h"
#include "graphics/grrport/grr/shaders/grr_mesh_main_vert.h"
#include "graphics/grrport/grr/shaders/grr_mesh_split_vert.h"
#include "graphics/grrport/grr/shaders/grr_mesh_stone_frag.h"
#include "graphics/grrport/grr/shaders/grr_mesh_toon_frag.h"
#include "graphics/grrport/grr/shaders/grr_mesh_vert.h"
#include "graphics/grrport/grr/shaders/grr_picture_vert.h"
#include "graphics/grrport/grr/shaders/grr_placed_vert.h"
#include "graphics/grrport/grr/shaders/grr_present_frag.h"
#include "graphics/grrport/grr/shaders/grr_present_hdr_frag.h"
#include "graphics/grrport/grr/shaders/grr_scale_frag.h"
#include "graphics/grrport/grr/shaders/grr_shadow_frag.h"
#include "graphics/grrport/grr/shaders/grr_shadow_vert.h"
#include "graphics/grrport/grr/shaders/grr_shell_cut_fogged_frag.h"
#include "graphics/grrport/grr/shaders/grr_shell_cut_frag.h"
#include "graphics/grrport/grr/shaders/grr_shell_cut_geom.h"
#include "graphics/grrport/grr/shaders/grr_shell_fogged_frag.h"
#include "graphics/grrport/grr/shaders/grr_shell_geom.h"
#include "graphics/grrport/grr/shaders/grr_shell_shaded_frag.h"
#include "graphics/grrport/grr/shaders/grr_shell_vert.h"
#include "graphics/grrport/grr/shaders/grr_sky_far_frag.h"
#include "graphics/grrport/grr/shaders/grr_sky_frag.h"
#include "graphics/grrport/grr/shaders/grr_sky_half_occlusion_frag.h"
#include "graphics/grrport/grr/shaders/grr_sky_occlusion_frag.h"
#include "graphics/grrport/grr/shaders/grr_sky_vert.h"
#include "graphics/grrport/grr/shaders/grr_solid_shadow_vert.h"
#include "graphics/grrport/grr/shaders/grr_solid_vert.h"
#include "graphics/grrport/grr/shaders/grr_split_enemy_vert.h"
#include "graphics/grrport/grr/shaders/grr_split_listed_vert.h"
#include "graphics/grrport/grr/shaders/grr_split_shell_cut_vert.h"
#include "graphics/grrport/grr/shaders/grr_split_shell_vert.h"
#include "graphics/grrport/grr/shaders/grr_split_vert.h"
#include "graphics/grrport/grr/shaders/grr_standin_frag.h"
#include "graphics/grrport/grr/shaders/grr_standin_vert.h"
#include "graphics/grrport/grr/shaders/grr_upscale_easu_frag.h"
#include "graphics/grrport/grr/shaders/grr_upscale_sharpen_frag.h"
#include "graphics/grrport/grr/ssao.h"
#include "graphics/grrport/grr/textures.h"
#include "graphics/grrport/grr/upscaler.h"
#include "graphics/grrport/imgui_relay.h"
#include "graphics/grrport/memory.h"
#include "graphics/grrport/overlays.h"
#include "graphics/grrport/pipelines.h"
#include "graphics/grrport/screenshot.h"
#include "graphics/grrport/settings.h"
#include "graphics/grrport/splash.h"
#include "graphics/grrport/start_error.h"
#include "graphics/grrport/swapchain.h"
#include "graphics/grrport/vblank.h"
#include "graphics/grrport/window.h"

namespace GrrPort::Grr::Renderer {

namespace {

// From Start until Init has returned.
std::atomic<bool> g_starting{false};

// Frames between two reports, about 10 s at the game's 60 frames per second.
constexpr u32 ReportFrames = 600;
// Frames recorded while the GPU still draws earlier ones: 2, or GRRPORT_FRAMES_IN_FLIGHT from 1 to
// MaxSlots, which the timing tests run at both ends. Each holds a scene ring slot until its fence;
// one more is written and one more waits, so the capture skips no frame for want of a slot.
constexpr u32 DefaultSlots = 2;
constexpr u32 MaxSlots = 3;
static_assert(SceneRing::Slots >= MaxSlots + 2);
// GRRPORT_GPU_DELAY_US: at most half a second of spinning per frame, under Windows' 2 s GPU
// timeout.
constexpr u32 MaxDelayMicroseconds = 500'000;
// Small shadow maps' texels: half as much memory to pass, and a step of them (the light's depth
// over 65535) moves the casters far enough that the ground shades itself less than with 32 bits.
constexpr vk::Format HalfDepthFormat = vk::Format::eD16Unorm;
// The others' on a discrete GPU that has it: NVIDIA's fill it faster than DepthFormat, whose steps
// over most of the light's depth are no finer.
constexpr vk::Format FastDepthFormat = vk::Format::eX8D24UnormPack32;
// Timestamps per frame: one where each of its parts begins, the last at its end. Only every
// PartsEvery-th frame has them all: writing one takes GPU time too. An odd one, to time the far
// cascades' turns (Thread::KeepCascade) alike.
constexpr u32 Timestamps = static_cast<u32>(CrashCatcher::Part::Count);
constexpr u32 PartsEvery = 31;
// What the parts of such a frame split into, timed from where each begins to the next stamp. Count
// ends the last.
enum class Step : u32 {
    Occluders,
    SolidDepths,
    DepthHandover,
    FirstCascade,
    Walls = FirstCascade + Scene::MaxCascades,
    Solids,
    StandIns,
    Others,
    Leaves,
    Characters,
    Shells,
    OcclusionLevels,
    OcclusionSamples = OcclusionLevels + static_cast<u32>(Ssao::Stage::Samples),
    OcclusionBlurs = OcclusionLevels + static_cast<u32>(Ssao::Stage::Blurs),
    OcclusionBlend,
    Clouds,
    HalfDepth,
    HalfEffects,
    HalfBlend,
    Effects,
    SkyTarget,
    BloomDown,
    Exposure,
    BloomBlurs,
    Count,
};
constexpr std::array<std::string_view, static_cast<u32>(Step::Count)> StepNames{
    "the occluders' depth",
    "the solids' depth",
    "the depths' handover",
    "cascade 0",
    "cascade 1",
    "cascade 2",
    "cascade 3",
    "the walls",
    "the other solids",
    "the stand-ins",
    "the rest",
    "the leaves",
    "the characters",
    "the shells",
    "the occlusion's levels",
    "its samples",
    "its blurs",
    "its blend",
    "the stones and clouds",
    "the half-size depth",
    "the half-size effects",
    "their blend",
    "the other effects",
    "the sky's target",
    "the bloom's down-sample",
    "the exposure's measure",
    "the bloom's blurs"};
constexpr u32 StepStamps = 96;
constexpr u32 SlotStamps = Timestamps + StepStamps;
// The grid's 101 lines in both directions and the three axes, two vertices each (debug.vert).
constexpr u32 GridVertices = 2 * 2 * 101 + 2 * 3;
constexpr u32 CrossVertices = 2 * 3;
using Scene::ShadowSize;
// The scene in high range, as the game's (RGBA16F, renderer +0xf850), its alpha the ink contours'
// signal; the characters' mask, which stands for the game's stencil value 0x80.
constexpr vk::Format SceneFormat = vk::Format::eR16G16B16A16Sfloat;
constexpr vk::Format MaskFormat = vk::Format::eR8Unorm;
// What the effects at half the scene's size take from that signal, in alpha: both of their targets
// blend by it (Particles::HalfAttachment).
constexpr vk::Format HalfInkFormat = vk::Format::eR8G8B8A8Unorm;
// The anti-aliasing's source, as the game's (format 2 of `0x22a9c90`, 8_8_8_8 sRGB,
// `FUN_00650a40`): the composite's colour, stored in sRGB, read in linear light, and its luma.
constexpr vk::Format PostFormat = vk::Format::eR8G8B8A8Srgb;
// The bloom's and the sky's targets, as the game's (format 5 of `0x22a9c90`, 2_10_10_10 unorm,
// FUN_006709b0): they hold 0 to 1, so a scene brighter than white blooms no further.
constexpr vk::Format BloomFormat = vk::Format::eA2B10G10R10UnormPack32;
// The sky's own target, of the game's size and the bloom's format (FUN_006709b0).
constexpr vk::Extent2D SkySize{256, 128};
// The scene's size until a frame names the game's: the game's own.
constexpr vk::Extent2D DefaultSceneExtent{1920, 1080};

// Where a pipeline draws: the scene with its mask and depth, a
// shadow cascade, a bloom target, the window, or the sky's target without depth; then over the
// scene after its opaque draws: the sky behind its depth, the occlusion blended without depth, the
// scene's alpha faded by the source's alpha, or colour blended over with depth tested, not
// written; the finished scene after the anti-aliasing, the scene's depth tested; the
// anti-aliasing's source or the finished scene (both post_pass's format), from the composite; the
// finished scene from the anti-aliasing, or the screen's target from the finished scene; the window
// from the screen's target, from the finished scene, or from the composite; the HDR window's gain
// image.
enum class Pass {
    Depth,
    Scene,
    // The scene's, for the characters that split.vert splits.
    Split,
    Shadow,
    // Into maps of HalfDepthFormat.
    HalfShadow,
    Bloom,
    Composite,
    SkyTarget,
    SkyBehind,
    // Where nothing is drawn, in the scene's pass.
    SkyFar,
    SkyOcclusion,
    Over,
    // The effects' targets at half the scene's size: the effects, their depth, and the targets over
    // the scene.
    Half,
    HalfDepth,
    HalfApply,
    Late,
    Post,
    AntiAliasing,
    Present,
    Window,
    WindowComposite,
    Gain,
    // The generated picture into an HDR window, and the picture as that window shows it.
    Generated,
    Encoded,
};

// present_hdr.frag's push constants.
struct PresentConstants {
    float white;
    u32 has_world;
};

// The effect material's blend modes (FUN_006707e0, its tables at 0x13c64c0 and 0x13c6480): the
// colour's factors, the alpha's, and their operations; Blend0 programs premultiply their colour.
struct EffectBlend {
    vk::BlendFactor colour_source;
    vk::BlendFactor colour_target;
    vk::BlendFactor alpha_source;
    vk::BlendFactor alpha_target;
    vk::BlendOp colour;
    vk::BlendOp alpha;
};
using Factor = vk::BlendFactor;
using Op = vk::BlendOp;
constexpr std::array<EffectBlend, Scene::EffectBlendModes> EffectBlends{{
    {Factor::eOne, Factor::eOneMinusSrcAlpha, Factor::eZero, Factor::eOneMinusSrcAlpha, Op::eAdd,
     Op::eAdd},
    {Factor::eDstColor, Factor::eOne, Factor::eZero, Factor::eOne, Op::eAdd, Op::eAdd},
    {Factor::eOne, Factor::eOne, Factor::eZero, Factor::eOne, Op::eReverseSubtract, Op::eAdd},
    {Factor::eOne, Factor::eOne, Factor::eZero, Factor::eOne, Op::eAdd, Op::eAdd},
    {Factor::eOne, Factor::eOneMinusSrcAlpha, Factor::eOne, Factor::eOneMinusSrcAlpha, Op::eAdd,
     Op::eReverseSubtract},
    {Factor::eDstColor, Factor::eOne, Factor::eOne, Factor::eOneMinusSrcAlpha, Op::eAdd,
     Op::eReverseSubtract},
    {Factor::eOne, Factor::eOne, Factor::eOne, Factor::eOneMinusSrcAlpha, Op::eReverseSubtract,
     Op::eReverseSubtract},
}};
// The effect material's depth modes (FUN_01252a50) as three tests: back faces culled (bit 0, the
// game's cull value 2); the depth tested, not written (2 and 3); tested and written (6 and 7). The
// others draw untested. Each blend mode has a pipeline for each culling and test.
constexpr u32 EffectTests = 3;
constexpr u32 EffectPipelines = Scene::EffectBlendModes * 2 * EffectTests;
// With the pipelines of the mesh items the lists hold (Scene::ListCharacterState on).
constexpr u32 ListPipelines = EffectPipelines + Scene::ListStates;

// The scene ring's uses: per-instance draws, indirect commands, the frame's constants, the bones,
// materials, 2D and particle data.
constexpr vk::BufferUsageFlags RingUsage =
    vk::BufferUsageFlagBits::eVertexBuffer | vk::BufferUsageFlagBits::eIndirectBuffer |
    vk::BufferUsageFlagBits::eUniformBuffer | vk::BufferUsageFlagBits::eStorageBuffer |
    vk::BufferUsageFlagBits::eTransferSrc;

// Intel's Windows driver queues a command buffer's indirect draws and dispatches. It writes the
// queue to a block of 64 KiB before a call that would take it to the limit, but more than 1360
// overrun the block. DrawIndirect leaves at most the safe number queued, which keeps room for 64
// indirect dispatches of an upscaler and the 6 calls of Casters.
constexpr u32 IntelQueueLimit = 1364;
constexpr u32 IntelQueueSafe = 1360 - 64 - 6;
constexpr u32 IntelEmptyDraws = IntelQueueLimit - IntelQueueSafe;

// shortcut: past this many turns to the half target in a frame, between draws only the full size
// takes, the rest draws at full size; raise it if a scene's effects alternate more.
constexpr u32 MaxHalfTimes = 4;

// How many times over the effects cover the screen (Scene::Header::effect_screens) from where on
// they draw at half the size, and below which no longer.
constexpr float HalfScreens = 4.0f;
constexpr float HalfScreensEnd = 3.0f;

// Whether an effect of the state writes the depth.
bool WritesDepth(u32 state) {
    state &= ~u32{Scene::EffectReadsScene};
    return state >= Scene::ListCharacterState || state % Scene::EffectDepthModes >= 6;
}

// EffectBlends' at half the scene's size, none for those that multiply the scene's colour; the ink
// contours' source as particles.cpp's HalfBlends take it.
constexpr std::array<std::optional<Particles::HalfBlend>, Scene::EffectBlendModes> HalfEffects{
    Particles::HalfBlend{Op::eAdd, 1.0f, 0.0f},
    std::nullopt,
    Particles::HalfBlend{Op::eReverseSubtract, 0.0f, 0.0f},
    Particles::HalfBlend{Op::eAdd, 0.0f, 0.0f},
    Particles::HalfBlend{Op::eAdd, 1.0f, 1.0f},
    std::nullopt,
    Particles::HalfBlend{Op::eReverseSubtract, 0.0f, 2.0f}};

// Whether an effect of the state can draw at half the scene's size: not when it reads the scene's
// copy or writes the depth.
bool FitsHalf(u32 state) {
    return (state & Scene::EffectReadsScene) == 0 && !WritesDepth(state) &&
           HalfEffects[state / Scene::EffectDepthModes].has_value();
}

// The pipeline of an effect's state (Scene::Header::effect_states).
u32 EffectPipeline(u32 state) {
    state &= ~u32{Scene::EffectReadsScene};
    if (state >= Scene::ListCharacterState) {
        return EffectPipelines + state - Scene::ListCharacterState;
    }
    const u32 depth = state % Scene::EffectDepthModes;
    const u32 test = depth >= 6 ? 2 : (depth == 2 || depth == 3) ? 1 : 0;
    return (state / Scene::EffectDepthModes) * 2 * EffectTests + (depth & 1) * EffectTests + test;
}

// The states an effect's pipeline takes in place of its pass's.
struct PipelineStates {
    vk::PipelineColorBlendAttachmentState blend;
    vk::CullModeFlags cull;
    bool depth_test;
    bool depth_write;
    const Particles::HalfBlend* half{};
    bool depth_equal = false;
    // Another layout than the pass's own.
    vk::PipelineLayout layout;
};

// The push constants of composite.frag, which names them: the game's of a frame, with what a
// variant leaves out set to change nothing.
struct CompositeConstants {
    std::array<float, 4> ink;
    std::array<float, 4> glow;
    std::array<float, 3> shared_light;
    float strength;
    std::array<float, 3> own_light;
    float tone;
    float before;
    float after;
    float character;
    float curve;
    std::array<float, 2> texel;
    float reach;
    float peak;
};
static_assert(sizeof(CompositeConstants) == 96);

// The push constants of bloom.frag: the blur's texel and the step between those it reads, as parts
// of the source; the down-sample's scale and the source's texels each of its pixels covers (step
// in one pass).
struct BloomConstants {
    std::array<float, 2> texel;
    std::array<float, 2> step;
    float scale;
    float span;
};

// What brings the finished scene to the picture's size: the plain scale with one tap a pixel or
// with several, or the upscaler's last filter, which the picture takes itself where it has the
// output's size.
enum Scale : u32 { ScaleOnce, ScaleTaps, ScaleEasu, ScaleSharpen, ScaleCount };

// upscale_easu.frag's and upscale_sharpen.frag's Constants.
struct FilterConstants {
    float sharpening;
    u32 unused;
    std::array<u32, 2> size;
};

using Ms = std::chrono::duration<double, std::milli>;

// Where a frame's shadow coordinates (Scene::Header::character_shadow) lie in a cascade's layer
// (cascade_texture).
struct CascadeLookup {
    std::array<float, 16> matrix;
    std::array<float, 4> texture;
};

// The cascade_texture and kept_turn that take now's shadow coordinates into the layer drawn's
// frame drew. None where the light shines from elsewhere since, by a texel over the depths it
// reaches, or where the box now looks at, which fills used of the layer's sides, lies past the
// other by more than a tenth: past it a lookup finds light, or the shadow at its edge. The part of
// it on the screen, a slice of the view, lies past it by far less.
std::optional<std::array<std::array<float, 4>, 2>> LookThrough(const CascadeLookup& now,
                                                               const CascadeLookup& drawn,
                                                               double used, double texel) {
    const auto n = [&](u32 r, u32 c) { return double{now.matrix[r * 4 + c]}; };
    const auto cofactor = [&](u32 r, u32 c) {
        return n((r + 1) % 3, (c + 1) % 3) * n((r + 2) % 3, (c + 2) % 3) -
               n((r + 1) % 3, (c + 2) % 3) * n((r + 2) % 3, (c + 1) % 3);
    };
    const double determinant =
        n(0, 0) * cofactor(0, 0) + n(0, 1) * cofactor(0, 1) + n(0, 2) * cofactor(0, 2);
    // now's inverse times drawn's: rows for x, y, z and 1, columns for the texture's and the depth.
    std::array<std::array<double, 3>, 4> m{};
    for (u32 c = 0; c < 3; c++) {
        const double scale = c < 2 ? drawn.texture[c] : 1.0;
        m[3][c] = drawn.matrix[12 + c] * scale + (c < 2 ? drawn.texture[2 + c] : 0.0);
        for (u32 r = 0; r < 3; r++) {
            for (u32 k = 0; k < 3; k++) {
                m[r][c] += cofactor(k, r) * drawn.matrix[k * 4 + c] * scale / determinant;
            }
            m[3][c] -= n(3, r) * m[r][c];
        }
    }
    // Neither was made without a light.
    if (!(m[2][2] > 0.0)) {
        return std::nullopt;
    }
    for (u32 c = 0; c < 2; c++) {
        if (!(std::abs(m[2][c]) <= texel)) {
            return std::nullopt;
        }
        for (u32 corner = 0; corner < 4; corner++) {
            const double x = ((corner & 1) * used - now.texture[2]) / now.texture[0];
            const double y = ((corner >> 1) * used - now.texture[3]) / now.texture[1];
            const double at = x * m[0][c] + y * m[1][c] + m[3][c];
            if (!(at >= -0.1 * used && at <= 1.1 * used)) {
                return std::nullopt;
            }
        }
    }
    const auto row = [](double a, double b, double c, double e) {
        return std::array{static_cast<float>(a), static_cast<float>(b), static_cast<float>(c),
                          static_cast<float>(e)};
    };
    return std::array{row(m[0][0], m[1][1], m[3][0], m[3][1]),
                      row(m[1][0], m[0][1], m[2][2], m[3][2])};
}

// The push constants of debug.vert and mesh.vert: the view-projection for the lines,
// Scene::Header::clip_to_world for the meshes.
struct Constants {
    std::array<float, 16> matrix;
    std::array<float, 4> eye;
    u32 kind;
};
// Behind them lies the first draw of a command (draw.glsl).
static_assert(sizeof(Constants) == 84);
// Behind them in split.vert.
struct SplitConstants {
    u32 first_index;
    s32 first_vertex;
    u32 surfaces;
};
// Where draw.glsl has a command's first draw.
constexpr u32 CommandOffset = sizeof(Constants) + sizeof(SplitConstants);
// From there on with a contour shell's colour (shell.frag).
struct ShellConstants {
    u32 first_draw;
    std::array<float, 3> colour;
};

struct Slot {
    vk::CommandBuffer cmd;
    vk::Fence done;
    vk::Semaphore acquired;
    // The scene ring slot the GPU reads until done.
    u32 scene = SceneRing::Slots;
    // The slot's timestamps hold a submitted frame's times.
    bool timed = false;
    // The step each of its further timestamps begins.
    std::vector<Step> steps;
    // The frame last submitted from the slot.
    u64 frame = 0;
};

u32 FramesInFlight() {
    const char* const value = std::getenv("GRRPORT_FRAMES_IN_FLIGHT");
    return value != nullptr ? static_cast<u32>(std::clamp(std::atoi(value), 1, int{MaxSlots}))
                            : DefaultSlots;
}

class Thread {
public:
    void Run();

private:
    bool Init();
    bool CreateRenderPass();
    bool CreateWindowPass();
    vk::RenderPass CreateTargetPass(vk::AttachmentLoadOp load, vk::Format format = BloomFormat);
    vk::Pipeline CreatePipeline(std::span<const u32> vertex_code,
                                std::span<const u32> fragment_code,
                                const vk::PipelineVertexInputStateCreateInfo& vertex_input,
                                vk::PrimitiveTopology topology, Pass target = Pass::Scene,
                                const PipelineStates* states = nullptr,
                                std::span<const u32> geometry_code = {});
    // Has another thread make pipeline, as CreatePipeline does. The vertex input must last until
    // Pipelines::Wait returns.
    void CreateLater(vk::Pipeline& pipeline, std::span<const u32> vertex_code,
                     std::span<const u32> fragment_code,
                     const vk::PipelineVertexInputStateCreateInfo& vertex_input, Pass target,
                     const PipelineStates& states, std::span<const u32> geometry_code = {});
    bool CreateShadows();
    bool SizeShadows(u32 sides);
    std::optional<Casters::Kept> KeepCascade(const SceneRing::Packet& packet, bool culls);
    void ClearShadows(vk::CommandBuffer cmd);
    void RecordShadows(vk::CommandBuffer cmd, const SceneRing::Packet& packet, u32 begin, u32 end,
                       const std::optional<Casters::Kept>& kept, bool culled);
    void RecordDepths(vk::CommandBuffer cmd, u32 slot_index, const SceneRing::Packet& packet,
                      const Constants& constants);
    bool CreatePipelines();
    bool CreateSplit(std::span<const vk::PushConstantRange> ranges);
    void PointSplit(u32 slot);
    bool CreateHalfTargets();
    bool CreateBloom();
    bool CreateComposite();
    bool CreateGain();
    vk::Pipeline CreatePresent();
    bool CreateSky();
    vk::Viewport SceneViewport() const;
    bool CreateTargets();
    bool CreateDelay();
    void RecordDelay(vk::CommandBuffer cmd, u32 iterations);
    void BindMeshes(vk::CommandBuffer cmd, const SceneRing::Packet& packet,
                    const Constants& constants, vk::DescriptorSet set = {});
    void DrawCommands(vk::CommandBuffer cmd, const SceneRing::Packet& packet,
                      Scene::CommandRange range);
    // Those of range among the commands at an offset of the ring, or of buffer.
    void DrawIndirect(vk::CommandBuffer cmd, u64 commands, Scene::CommandRange range,
                      vk::Buffer buffer = {});
    void DrawMeshes(vk::CommandBuffer cmd, const SceneRing::Packet& packet,
                    Scene::CommandRange range);
    void DrawContours(vk::CommandBuffer cmd, const SceneRing::Packet& packet,
                      Scene::CommandRange range);
    void DrawSplits(vk::CommandBuffer cmd, const std::vector<u32>& first_draws,
                    std::span<const Scene::Split> splits);
    void DrawSplit(vk::CommandBuffer cmd, const Scene::Split& split, const u32& first_draw);
    void DrawStaged(vk::CommandBuffer cmd, const SceneRing::Packet& packet,
                    Scene::CommandRange range);
    void RecordSkyTarget(vk::CommandBuffer cmd, const SceneRing::Packet& packet,
                         const Constants& constants);
    void DrawSky(vk::CommandBuffer cmd, const SceneRing::Packet& packet, vk::Pipeline pipeline);
    void RecordOverlay(vk::CommandBuffer cmd, const SceneRing::Packet& packet,
                       const Constants& constants);
    void DrawEffectRun(vk::CommandBuffer cmd, const SceneRing::Packet& packet, u32 pipeline,
                       Scene::CommandRange range);
    void DrawEffects(vk::CommandBuffer cmd, const SceneRing::Packet& packet,
                     Scene::CommandRange commands,
                     const std::array<vk::Pipeline, ListPipelines>& pipelines);
    void RecordLate(vk::CommandBuffer cmd, const SceneRing::Packet& packet,
                    const Constants& constants);
    void RecordBloom(vk::CommandBuffer cmd, u32 slot_index, const SceneRing::Packet& packet);
    void RecordScene(vk::CommandBuffer cmd, u32 slot_index, const SceneRing::Packet& packet,
                     vk::Framebuffer window, bool hidden);
    void RecordBlank(vk::CommandBuffer cmd, vk::Framebuffer window = {});
    bool ShowsNothing(const Scene::Header& header) const;
    void ClearToBlack(vk::CommandBuffer cmd, vk::Image image);
    void ClearAttachment(vk::CommandBuffer cmd, vk::Extent2D extent);
    void CopyScene(vk::CommandBuffer cmd);
    void CopyHeldFrame(vk::CommandBuffer cmd);
    void PushComposite(vk::CommandBuffer cmd, vk::PipelineLayout pushed,
                       const SceneRing::Packet& packet);
    void RecordComposite(vk::CommandBuffer cmd, const SceneRing::Packet& packet,
                         vk::Framebuffer window = {});
    void RecordGain(vk::CommandBuffer cmd, const SceneRing::Packet& packet);
    void RecordFiltered(vk::CommandBuffer cmd, vk::RenderPass pass, vk::Framebuffer framebuffer,
                        vk::Extent2D extent, vk::Pipeline pipeline, vk::DescriptorSet source);
    void RecordAgain(vk::CommandBuffer cmd, u32 slot_index, u32 image);
    void RecordScreenshot(vk::CommandBuffer cmd, u32 slot_index);
    void RecordPresent(vk::CommandBuffer cmd, u32 image, bool generated = false);
    void DrawHdr(vk::CommandBuffer cmd, vk::Pipeline pipeline);
    void RecordEncoded(vk::CommandBuffer cmd);
    void DestroyTargets();
    bool CreateHeldFrame();
    bool RebuildWindow();
    void PointPresent();
    vk::Result WaitIdle();
    bool Recreate(bool keep_picture);
    void WriteRingDescriptors();
    void ShareFrameSet(std::initializer_list<u32> bindings);
    Placement RingPlacement() const;
    bool GrowRing(const Scene::Capacities& wanted);
    vk::Framebuffer Framebuffer(u32 image, bool direct = false);
    void RecordScaled(vk::CommandBuffer cmd, vk::Extent2D extent, vk::Framebuffer window);
    void KeepPicture();
    void Await(const Slot& slot);
    bool Frame(const SceneRing::Packet& packet);
    bool Record(vk::CommandBuffer cmd, u32 slot_index, u32 image, std::optional<u32> generated,
                const SceneRing::Packet& packet);
    bool Show(const Slot& slot, u32 image, std::optional<u32> generated,
              const LowLatency::Frame& input);
    void Mark(vk::CommandBuffer cmd, CrashCatcher::Part part);
    void MarkStep(vk::CommandBuffer cmd, Step step);
    void ReadTimes(u32 slot_index);
    void PublishStats();
    void KeepOverlayOff() const;
    void Report();

    // What Init is doing, for a start that throws.
    const char* start_step = "";
    Device d;
    std::unique_ptr<Memory> memory;
    Buffer ring;
    // On Intel's Windows driver, draws of no indices for DrawIndirect, and the indirect draws its
    // queue holds of the command buffer being recorded.
    Buffer empty_draws;
    u32 queued_draws = 0;
    // The ring's layout; the ring it replaced, freed once the draw thread no longer writes it; the
    // device's largest storage buffer range.
    Scene::Layout ring_layout = Scene::MakeLayout({});
    Buffer old_ring;
    u64 max_storage_range = 0;
    bool ring_full_logged = false;
    std::unique_ptr<Swapchain> swapchain;
    // The size of the game's back buffer, and the finished picture's: the same, or without room for
    // it no more lines than DefaultSceneExtent's; the scene's, smaller when an upscaler makes the
    // picture from it; the part of the window that shows the picture.
    vk::Extent2D game_extent = DefaultSceneExtent;
    vk::Extent2D output_extent = DefaultSceneExtent;
    vk::Extent2D scene_extent = DefaultSceneExtent;
    vk::Rect2D picture;
    // Whether a picture was drawn, which the screen's target holds unless only_in_window.
    bool screen_drawn = false;
    // Whether the driver reset the card, after which nothing can be drawn.
    bool lost = false;
    // Whether the last frame drawn showed the 3D scene, live or captured.
    bool scene_drawn = false;
    // How many of the frames so far showed it again: no meshes and textures were used or freed.
    u64 repeats = 0;
    Image depth;
    // The scene's targets and their framebuffers, the pass that draws the solid draws' depth and
    // the one that draws the scene into them; after
    // its opaque draws, the pass of the occlusion over its colour, and the one over it with its
    // depth tested, and their framebuffers; the pass that composites them into the window, and a
    // framebuffer per swapchain image.
    // The colour has two images, for a frame whose stones read the one before's (stones_read). The
    // others draw into the last one drawn into (scene_turn).
    struct SceneTurn {
        Image colour;
        vk::Framebuffer scene_framebuffer;
        vk::Framebuffer shade_framebuffer;
        vk::Framebuffer overlay_framebuffer;
        // The composite's set that reads it, and the frame set that has it in the copy's place.
        vk::DescriptorSet composite_set;
        vk::DescriptorSet stone_set;
    };
    std::array<SceneTurn, 2> scene_turns{};
    u32 scene_turn = 0;
    Image scene_mask;
    vk::Framebuffer depth_framebuffer;
    vk::RenderPass depth_pass;
    // The scene's, by whether a shader read its depth before it (ReadsDepthBefore) and whether one
    // will after it (ReadsDepthBetween): some drivers rewrite a whole depth image before a shader
    // may.
    std::array<std::array<vk::RenderPass, 2>, 2> render_passes;
    vk::RenderPass shade_pass;
    vk::RenderPass overlay_pass;
    // The pass over it for a frame in which nothing reads the depth between the two
    // (ReadsDepthBetween).
    vk::RenderPass kept_overlay_pass;
    // The pass over the scene split around the depth of field: up to the effects drawn after the
    // clouds, keeping the depth to be read; then on from the blend back.
    vk::RenderPass overlay_first_pass;
    vk::RenderPass overlay_second_pass;
    // The effects after the anti-aliasing (Scene::LateEffects): over the finished scene, its depth
    // tested.
    vk::RenderPass late_pass;
    vk::Framebuffer late_framebuffer;
    vk::RenderPass composite_pass;
    // This port's windows over a window's image that already holds the picture.
    vk::RenderPass windows_pass;
    // The sky's target, kept from frame to frame as the game's, which nothing clears; the pass
    // that draws over it, the pass that clears it once, whether it is cleared, and its
    // framebuffer; the set that reads it, the scene's depth and mask and the frame's constants for
    // the sky pass, its layout, and the pipelines of the sky's meshes and of the sky pass's
    // variants.
    Image sky_target;
    vk::RenderPass sky_target_pass;
    vk::RenderPass sky_clear_pass;
    bool sky_cleared = false;
    vk::Framebuffer sky_framebuffer;
    vk::DescriptorSetLayout sky_set_layout;
    vk::DescriptorPool sky_pool;
    vk::DescriptorSet sky_set;
    vk::PipelineLayout sky_layout;
    vk::Pipeline sky_meshes;
    vk::Pipeline sky_behind;
    vk::Pipeline sky_far;
    // With the occlusion at the scene's size, and at half of it.
    std::array<vk::Pipeline, 2> sky_occlusion;
    // By the swapchain's images: for composite_pass and windows_pass, and for Screen::WindowPass.
    std::array<std::vector<vk::Framebuffer>, 2> framebuffers;
    // The bloom (FUN_00670e20): the scene down a quarter across, then down a quarter, and the
    // blur's other target; their pass and framebuffers; the sets that read the scene and each of
    // the three, their layout and the pipelines of the down-sample across and down and the blur.
    Image bloom_across;
    Image bloom;
    Image bloom_blurred;
    vk::RenderPass bloom_pass;
    std::array<vk::Framebuffer, 3> bloom_framebuffers{};
    vk::DescriptorSetLayout post_set_layout;
    vk::DescriptorPool post_pool;
    std::array<vk::DescriptorSet, 5> post_sets{};
    vk::PipelineLayout post_layout;
    vk::Pipeline bloom_down_across;
    vk::Pipeline bloom_down;
    vk::Pipeline bloom_down_once;
    vk::Pipeline bloom_blur;
    vk::Pipeline bloom_blur_twice;
    // The composite's set (the scene, read by texel and, for its ink contours, filtered; its mask,
    // by texel; the bloom, filtered), its layout with CompositeConstants and its pipelines.
    vk::Sampler bloom_sampler;
    vk::Sampler target_sampler;
    vk::Sampler blur_sampler;
    vk::Sampler ink_sampler;
    vk::DescriptorSetLayout composite_set_layout;
    vk::DescriptorPool composite_pool;
    vk::PipelineLayout composite_layout;
    // By whether the scene has more than 1080 lines.
    std::array<vk::Pipeline, 2> composite{};
    // The anti-aliasing (FUN_00650cb0): the composite into its source, its pass and framebuffer,
    // the set that reads it filtered, and the pipeline from it into the finished scene.
    std::array<vk::Pipeline, 2> composite_post{};
    Image post_target;
    vk::RenderPass post_pass;
    vk::Framebuffer post_framebuffer;
    vk::DescriptorSet anti_aliasing_set;
    vk::Pipeline anti_aliasing;
    // The finished scene, which the composite or the anti-aliasing writes (post_pass): the screen's
    // target, or a target of its own when the picture has another size or is upscaled, which a
    // scale reads through its set into the screen's, or through the others the upscaler's picture,
    // with or without its sharpening.
    Image finished_target;
    vk::Framebuffer finished_framebuffer;
    vk::DescriptorSet scale_set;
    vk::DescriptorSet upscaled_set;
    vk::DescriptorSet unsharpened_set;
    // Each scale into the screen's target and into the window's image itself.
    std::array<std::array<vk::Pipeline, 2>, ScaleCount> scales{};
    // As the composite and the anti-aliasing, into the window's image itself, where the swapchain
    // can have it (Swapchain::SrgbView); the last frame's scale, the set it read and the strength
    // of its sharpening; that frame while the window's image alone holds its picture.
    std::array<vk::Pipeline, 2> composite_window{};
    vk::Pipeline anti_aliasing_window;
    vk::DescriptorSet scaled_set;
    Scale scaled = ScaleOnce;
    float sharpening = 0.0f;
    std::optional<SceneRing::Packet> only_in_window;
    // Whether the frame's motion is drawn.
    bool follows = false;
    // The screen's target, of the picture's size and sRGB as the game's back buffer: the 2D pass
    // draws over the scene in it (Screen::LoadPass), and the present pipeline reads it through its
    // set into the window.
    Image screen_target;
    // Its bytes, which the window of an SDR picture takes.
    vk::ImageView screen_bytes;
    // The last frame the game captured (Scene::Header::capture) as the screen's target held it
    // before the 2D pass, which the 2D pass draws from (Scene::ScreenTextureHeld), black before
    // the first; whether it is cleared.
    Image held_frame;
    bool held_frame_valid = false;
    vk::Framebuffer screen_framebuffer;
    vk::Framebuffer screen_load_framebuffer;
    vk::DescriptorSet present_set;
    vk::Pipeline present;
    // The set of the generated frame's picture, in the place of present_set; the camera of the
    // frame's scene, as Upscaler::BeginFrame takes it.
    vk::DescriptorSet generated_set;
    Upscaler::View camera;
    // The window's format, and whether it takes HDR10, that composite_pass, the present and ImGui's
    // windows are made for.
    vk::Format window_format = vk::Format::eUndefined;
    bool window_hdr = false;
    // HDR output as the settings ask for it at the start: the paper white in units of 10000 nits,
    // and the display's peak in paper whites, at least 1.
    bool hdr = false;
    float hdr_white = 0.0f;
    float hdr_peak = 1.0f;
    // With an HDR window: the finished scene before the 2D pass, in linear light, with the gain of
    // its light in alpha; whether it is of the scene the screen's target holds; its pass,
    // framebuffer and pipeline, the set that reads it, and the layout of the HDR present, which
    // reads it over the screen's target.
    Image gain;
    bool gain_valid = false;
    vk::RenderPass gain_pass;
    vk::Framebuffer gain_framebuffer;
    vk::PipelineLayout gain_layout;
    vk::Pipeline gain_pipeline;
    vk::DescriptorSet gain_set;
    vk::PipelineLayout present_hdr_layout;
    // With an HDR window and frame generation: the picture as the window shows it, for the frames
    // generated from it (gain_pass draws it too), and the pipeline that shows those.
    Image encoded;
    vk::Framebuffer encoded_framebuffer;
    vk::Pipeline encode;
    vk::Pipeline present_generated;
    vk::PipelineLayout layout;
    // The stages that read a command's first draw.
    vk::ShaderStageFlags command_stages;
    vk::Pipeline lines;
    // The meshes of no other pipeline, by their commands' states (SceneRing::Lists::states), and
    // the depth of those that get it first: all their faces, and without the back ones.
    std::array<vk::Pipeline, 4> meshes{};
    std::array<vk::Pipeline, 2> cut_depths{};
    // The characters and the enemies' cores that the game splits (Scene::Split), with split.vert:
    // its pipeline, its indices, and for each frame slot the set of the meshes' buffers. None where
    // a stage may not read that many buffers: they go unsplit.
    vk::PipelineLayout split_layout;
    vk::Pipeline split_meshes;
    // The characters with mesh.frag's TOON (Scene::Split::toon).
    vk::Pipeline split_toon;
    Buffer split_indices;
    std::vector<vk::DescriptorSet> split_sets;
    // The set of the frame being recorded, null when the meshes' buffers are too large for one.
    vk::DescriptorSet split_set;
    // The characters' contour shells (Scene::Header::contours): with a geometry stage where the
    // device has one, which leaves out and splits their triangles as the game's does. By whether
    // their texture cuts pixels; those with the fog in their colour (Scene::Shell) apart.
    std::array<vk::Pipeline, 2> split_contours{};
    vk::Pipeline shaded_contours;
    // The clouds, blended over after the sky (Scene::Header).
    vk::Pipeline clouds;
    // The solid draws (Scene::Header::solids): the depth of those culled and of the others, among
    // them the occluders (Scene::Header::occluders), then their colours, tested against it, of
    // those not culled and of the culled; the main ones' then again for the lit.
    std::array<vk::Pipeline, 2> solid_depths{};
    std::array<vk::Pipeline, 2> solids{};
    std::array<vk::Pipeline, 4> main_solids{};
    // The leaves cut by their texture (Scene::Header::leaves).
    vk::Pipeline leaves;
    // The plain stand-ins (Scene::Header::stand_ins).
    vk::Pipeline stand_ins;
    // The enemies' bodies (Scene::Header::enemies): with a geometry stage where the device has
    // one, which splits their triangles as the game's does. Their contour shells
    // (Scene::Header::enemy_contours) with the same programs, the front faces culled.
    vk::Pipeline enemies;
    vk::Pipeline enemy_contours;
    // The blended background items (Scene::Header::blended), and the characters' glasses added
    // over the scene (Scene::Header::glasses).
    vk::Pipeline blended;
    vk::Pipeline glasses;
    // The distortion items (Scene::Header::distortions), by culling and depth test (EffectPipeline
    // of their depth mode), and the half-size copy of the scene they read: black until a frame
    // with such items copies the scene into it, then that frame's (scene_copy_valid) for the next
    // frame's first items.
    std::array<vk::Pipeline, 2 * EffectTests> distortions{};
    vk::RenderPass overlay_resume_pass;
    // The effects at half the scene's size (Scene::Header::half_effects): their depth, their colour
    // and what they take from the ink contours' source, made when a frame first needs them, their
    // passes and pipelines, and the draws that make the depth from the scene's and blend the two
    // targets over the scene, with what each reads.
    vk::Extent2D half_extent{};
    Image half_depth;
    Image half_colour;
    Image half_ink;
    vk::RenderPass half_depth_pass;
    vk::RenderPass half_pass;
    vk::Framebuffer half_depth_framebuffer;
    vk::Framebuffer half_framebuffer;
    std::array<vk::DescriptorSet, 3> half_sets{};
    std::array<vk::Pipeline, EffectPipelines> half_effects{};
    bool takes_half = false;
    vk::Pipeline half_depths;
    vk::Pipeline half_apply;
    vk::Pipeline half_ink_apply;
    // The gravity stones (Scene::Header::stones), over the scene after the occlusion.
    vk::Pipeline stones;
    Image scene_copy;
    bool scene_copy_cleared = false;
    bool scene_copy_valid = false;
    // The copy is still to be made, from the scene as the frame before left it; the set of the
    // stones and the first distortion items, for which that scene does.
    bool scene_copy_waits = false;
    vk::DescriptorSet stones_read;
    // The effect lists' items, over the scene: by blend mode, culling and depth test
    // (EffectPipeline).
    std::array<vk::Pipeline, ListPipelines> effects{};
    std::array<vk::Pipeline, ListPipelines> late_effects{};
    // The shadow casters, those a texture may cut or a skin bends and the solid ones; each, and the
    // passes below, by half_shadows.
    std::array<vk::Pipeline, 2> shadows{};
    std::array<vk::Pipeline, 2> solid_shadows{};
    // For Casters::DrawTriangles.
    std::array<vk::Pipeline, 2> placed_shadows{};
    // The shadow map, a view and a framebuffer per cascade, the depth-only pass that fills one, and
    // the set the mesh pass reads the frame's constants and the shadow map from.
    Image shadow_map;
    // The far cascades' where they take turns (KeepCascade), else empty: AMD's driver clears a
    // whole image at once, but one layer of an image by writing all its texels.
    std::array<Image, 2> far_shadow_maps;
    // Its sides as they were asked for.
    u32 shadow_sides = 0;
    // Whether its texels are of HalfDepthFormat: maps smaller than the game's. Their formats, the
    // passes and the pipelines, by it.
    bool half_shadows = false;
    std::array<vk::Format, 2> shadow_formats{DepthFormat, HalfDepthFormat};
    std::array<vk::ImageView, Scene::MaxCascades> shadow_layers{};
    std::array<vk::Framebuffer, Scene::MaxCascades> shadow_framebuffers{};
    std::array<vk::RenderPass, 2> shadow_passes{};
    // Clears every layer, or with a framebuffer of one its own.
    std::array<vk::RenderPass, 2> shadow_clear_passes{};
    vk::Framebuffer shadow_clear_framebuffer;
    vk::Sampler shadow_sampler;
    vk::DescriptorSetLayout frame_set_layout;
    vk::DescriptorPool frame_pool;
    vk::DescriptorSet frame_set;
    bool shadow_layout_set = false;
    // How each layer was drawn last, and the one frame, of those that are no repeats, that may
    // keep it.
    struct DrawnCascade {
        CascadeLookup lookup;
        Casters::View view;
        // Without the casters that shaded nothing that frame showed (Casters).
        bool culled;
        u64 kept_by;
    };
    std::array<DrawnCascade, Scene::MaxCascades> drawn_cascades{};
    vk::CommandPool pool;
    vk::QueryPool timestamps;
    std::array<Slot, MaxSlots> slots{};
    u32 slot_count = DefaultSlots;
    // The screenshot being copied: its pixels, their size and the slot that copies them.
    Buffer screenshot;
    vk::Extent2D screenshot_extent;
    u32 screenshot_slot = MaxSlots;
    // GRRPORT_SERIAL: the queue drains after every frame, so nothing overlaps.
    bool serial = false;
    // GRRPORT_DEBUG_LINES: the grid on y = 0 and a cross at each item the renderer does not draw.
    bool debug_lines = false;
    // GRRPORT_GPU_DELAY_US: a dispatch at each frame's start that spins that long, measured once
    // in iterations; its set, layout and pipeline, and the buffer it writes its result to.
    u32 delay_iterations = 0;
    // The samples of the scene's samplers' anisotropic filtering, and their mip level's bias.
    std::pair<u32, float> filtering{Settings::LiveGraphics().anisotropic_filtering, 0.0f};
    vk::DescriptorSetLayout delay_set_layout;
    vk::DescriptorPool delay_pool;
    vk::DescriptorSet delay_set;
    vk::PipelineLayout delay_layout;
    vk::Pipeline delay;
    Buffer delay_sink;
    u32 next_slot = 0;
    // Frames submitted, and the last of them the GPU has finished.
    u64 frame = 0;
    u64 completed = 0;

    // Since the last report.
    u32 frames = 0;
    u32 generated_frames = 0;
    u64 not_drawn = 0;
    u32 markers = 0;
    u32 draws = 0;
    u32 commands = 0;
    Ms cpu{};
    double gpu_ms = 0.0;
    double before_scene_ms = 0.0;
    // The time from a frame's end to the start of the next, and that end while the next is
    // measured.
    double between_ms = 0.0;
    s64 last_ticks = 0;
    u32 timed = 0;
    // The first timestamp of the frame being recorded, the time of each part and the frames that
    // had them all.
    u32 first_stamp = 0;
    std::array<double, Timestamps> part_ms{};
    std::array<double, StepNames.size()> step_ms{};
    // The frames that drew both far cascades (KeepCascade).
    u32 both_far = 0;
    u32 parts_timed = 0;
    // Those of the slot being recorded.
    std::vector<Step>* steps = nullptr;
    Ms wait{};
    double capture_ms = 0.0;
    // The counts above at the last statistics published, and the game's frames.
    struct Published {
        std::chrono::steady_clock::time_point time{};
        u32 game_frames = 0;
        u32 frames = 0;
        u32 generated = 0;
        u32 timed = 0;
        Ms cpu{};
        Ms wait{};
        double gpu_ms = 0.0;
        double capture_ms = 0.0;
    };
    Published published;
};

bool Thread::CreateRenderPass() {
    // The scene's colour goes on to the pass over it, its mask to be read, its depth to be read and
    // tested there.
    const auto target = [](vk::Format format, vk::ImageLayout final_layout) {
        return vk::AttachmentDescription{
            .format = format,
            .samples = vk::SampleCountFlagBits::e1,
            .loadOp = vk::AttachmentLoadOp::eClear,
            .storeOp = vk::AttachmentStoreOp::eStore,
            .stencilLoadOp = vk::AttachmentLoadOp::eDontCare,
            .stencilStoreOp = vk::AttachmentStoreOp::eDontCare,
            .initialLayout = vk::ImageLayout::eUndefined,
            .finalLayout = final_layout,
        };
    };
    std::array attachments{
        target(SceneFormat, vk::ImageLayout::eColorAttachmentOptimal),
        target(MaskFormat, vk::ImageLayout::eShaderReadOnlyOptimal),
        target(DepthFormat, vk::ImageLayout::eDepthStencilReadOnlyOptimal),
    };
    vk::AttachmentDescription depth_attachment = attachments[2];
    depth_attachment.initialLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal;
    depth_attachment.finalLayout = depth_attachment.initialLayout;
    attachments[2].loadOp = vk::AttachmentLoadOp::eLoad;
    attachments[2].initialLayout = attachments[2].finalLayout;
    const std::array colours{
        vk::AttachmentReference{
            .attachment = 0,
            .layout = vk::ImageLayout::eColorAttachmentOptimal,
        },
        vk::AttachmentReference{
            .attachment = 1,
            .layout = vk::ImageLayout::eColorAttachmentOptimal,
        },
    };
    const vk::AttachmentReference depth_reference{
        .attachment = 2,
        .layout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
    };
    const vk::SubpassDescription subpass{
        .pipelineBindPoint = vk::PipelineBindPoint::eGraphics,
        .colorAttachmentCount = static_cast<u32>(colours.size()),
        .pColorAttachments = colours.data(),
        .pDepthStencilAttachment = &depth_reference,
    };
    // The targets are written once the previous frame's passes have read, tested and written
    // them; what this pass writes is read, tested and written on once it is done.
    constexpr vk::PipelineStageFlags fragment_stages =
        vk::PipelineStageFlagBits::eFragmentShader |
        vk::PipelineStageFlagBits::eEarlyFragmentTests |
        vk::PipelineStageFlagBits::eLateFragmentTests |
        vk::PipelineStageFlagBits::eColorAttachmentOutput;
    constexpr vk::AccessFlags writes = vk::AccessFlagBits::eColorAttachmentWrite |
                                       vk::AccessFlagBits::eDepthStencilAttachmentWrite;
    constexpr vk::AccessFlags accesses = writes | vk::AccessFlagBits::eShaderRead |
                                         vk::AccessFlagBits::eColorAttachmentRead |
                                         vk::AccessFlagBits::eDepthStencilAttachmentRead;
    const std::array dependencies{
        vk::SubpassDependency{
            .srcSubpass = VK_SUBPASS_EXTERNAL,
            .dstSubpass = 0,
            .srcStageMask = fragment_stages,
            .dstStageMask = fragment_stages,
            .srcAccessMask = writes,
            .dstAccessMask = accesses,
        },
        vk::SubpassDependency{
            .srcSubpass = 0,
            .dstSubpass = VK_SUBPASS_EXTERNAL,
            .srcStageMask = fragment_stages,
            .dstStageMask = fragment_stages,
            .srcAccessMask = writes,
            .dstAccessMask = accesses,
        },
    };
    const vk::RenderPassCreateInfo scene_info{
        .attachmentCount = static_cast<u32>(attachments.size()),
        .pAttachments = attachments.data(),
        .subpassCount = 1,
        .pSubpasses = &subpass,
        .dependencyCount = static_cast<u32>(dependencies.size()),
        .pDependencies = dependencies.data(),
    };
    const auto depth_layout = [](bool read) {
        return read ? vk::ImageLayout::eDepthStencilReadOnlyOptimal
                    : vk::ImageLayout::eDepthStencilAttachmentOptimal;
    };
    bool passes_made = true;
    for (const bool before : {false, true}) {
        for (const bool after : {false, true}) {
            attachments[2].initialLayout = depth_layout(before);
            attachments[2].finalLayout = depth_layout(after);
            const auto [made, pass] = d.device.createRenderPass(scene_info, nullptr, d.dispatch);
            render_passes[before][after] = pass;
            passes_made = passes_made && made == vk::Result::eSuccess;
        }
    }

    // Before it the solid draws' depth, between RecordDepths' barriers.
    const vk::AttachmentReference first_depth{
        .attachment = 0,
        .layout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
    };
    const vk::SubpassDescription depth_subpass{
        .pipelineBindPoint = vk::PipelineBindPoint::eGraphics,
        .pDepthStencilAttachment = &first_depth,
    };
    const auto [depth_result, first_pass] = d.device.createRenderPass(
        {
            .attachmentCount = 1,
            .pAttachments = &depth_attachment,
            .subpassCount = 1,
            .pSubpasses = &depth_subpass,
        },
        nullptr, d.dispatch);
    depth_pass = first_pass;

    // The occlusion over the scene after its opaque draws: its colour, kept for the pass after. The
    // depth is read by the shaders alone: as an attachment, the store would write it while they
    // read it.
    const vk::AttachmentDescription shade_attachment{
        .format = SceneFormat,
        .samples = vk::SampleCountFlagBits::e1,
        .loadOp = vk::AttachmentLoadOp::eLoad,
        .storeOp = vk::AttachmentStoreOp::eStore,
        .stencilLoadOp = vk::AttachmentLoadOp::eDontCare,
        .stencilStoreOp = vk::AttachmentStoreOp::eDontCare,
        .initialLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .finalLayout = vk::ImageLayout::eColorAttachmentOptimal,
    };
    const vk::AttachmentReference shade_colour{
        .attachment = 0,
        .layout = vk::ImageLayout::eColorAttachmentOptimal,
    };
    const vk::SubpassDescription shade_subpass{
        .pipelineBindPoint = vk::PipelineBindPoint::eGraphics,
        .colorAttachmentCount = 1,
        .pColorAttachments = &shade_colour,
    };
    const auto [shade_result, shade] = d.device.createRenderPass(
        {
            .attachmentCount = 1,
            .pAttachments = &shade_attachment,
            .subpassCount = 1,
            .pSubpasses = &shade_subpass,
            .dependencyCount = static_cast<u32>(dependencies.size()),
            .pDependencies = dependencies.data(),
        },
        nullptr, d.dispatch);
    shade_pass = shade;

    // Then over the scene: its colour, kept and then read, and its depth, tested and written by
    // the effects that write it, kept for the effects after the anti-aliasing.
    const std::array overlay_attachments{
        vk::AttachmentDescription{
            .format = SceneFormat,
            .samples = vk::SampleCountFlagBits::e1,
            .loadOp = vk::AttachmentLoadOp::eLoad,
            .storeOp = vk::AttachmentStoreOp::eStore,
            .stencilLoadOp = vk::AttachmentLoadOp::eDontCare,
            .stencilStoreOp = vk::AttachmentStoreOp::eDontCare,
            .initialLayout = vk::ImageLayout::eColorAttachmentOptimal,
            .finalLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
        },
        vk::AttachmentDescription{
            .format = DepthFormat,
            .samples = vk::SampleCountFlagBits::e1,
            .loadOp = vk::AttachmentLoadOp::eLoad,
            .storeOp = vk::AttachmentStoreOp::eStore,
            .stencilLoadOp = vk::AttachmentLoadOp::eDontCare,
            .stencilStoreOp = vk::AttachmentStoreOp::eDontCare,
            .initialLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal,
            .finalLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
        },
    };
    const vk::AttachmentReference overlay_colour{
        .attachment = 0,
        .layout = vk::ImageLayout::eColorAttachmentOptimal,
    };
    const vk::AttachmentReference overlay_depth{
        .attachment = 1,
        .layout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
    };
    const vk::SubpassDescription overlay_subpass{
        .pipelineBindPoint = vk::PipelineBindPoint::eGraphics,
        .colorAttachmentCount = 1,
        .pColorAttachments = &overlay_colour,
        .pDepthStencilAttachment = &overlay_depth,
    };
    const auto [overlay_result, overlay] = d.device.createRenderPass(
        {
            .attachmentCount = static_cast<u32>(overlay_attachments.size()),
            .pAttachments = overlay_attachments.data(),
            .subpassCount = 1,
            .pSubpasses = &overlay_subpass,
            .dependencyCount = static_cast<u32>(dependencies.size()),
            .pDependencies = dependencies.data(),
        },
        nullptr, d.dispatch);
    overlay_pass = overlay;
    auto split = overlay_attachments;
    split[1].storeOp = vk::AttachmentStoreOp::eStore;
    split[1].finalLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal;
    const vk::RenderPassCreateInfo split_info{
        .attachmentCount = static_cast<u32>(split.size()),
        .pAttachments = split.data(),
        .subpassCount = 1,
        .pSubpasses = &overlay_subpass,
        .dependencyCount = static_cast<u32>(dependencies.size()),
        .pDependencies = dependencies.data(),
    };
    overlay_first_pass = d.device.createRenderPass(split_info, nullptr, d.dispatch).value;
    split = overlay_attachments;
    split[0].initialLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
    overlay_second_pass = d.device.createRenderPass(split_info, nullptr, d.dispatch).value;
    // On after the scene's copy: the colour read by then, the depth as the pass left it.
    split = overlay_attachments;
    split[0].initialLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
    split[1].initialLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal;
    overlay_resume_pass = d.device.createRenderPass(split_info, nullptr, d.dispatch).value;
    // The effects at half the scene's size, their two targets read by the draws over the scene, and
    // their depth, made anew from the scene's.
    split = overlay_attachments;
    split[0].loadOp = vk::AttachmentLoadOp::eClear;
    split[0].initialLayout = vk::ImageLayout::eUndefined;
    split[1].initialLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal;
    std::array half_attachments{split[0], split[1], split[0]};
    half_attachments[2].format = HalfInkFormat;
    const std::array half_references{
        overlay_colour,
        vk::AttachmentReference{2, vk::ImageLayout::eColorAttachmentOptimal},
    };
    const vk::SubpassDescription half_subpass{
        .pipelineBindPoint = vk::PipelineBindPoint::eGraphics,
        .colorAttachmentCount = static_cast<u32>(half_references.size()),
        .pColorAttachments = half_references.data(),
        .pDepthStencilAttachment = &overlay_depth,
    };
    half_pass = d.device
                    .createRenderPass(
                        {
                            .attachmentCount = static_cast<u32>(half_attachments.size()),
                            .pAttachments = half_attachments.data(),
                            .subpassCount = 1,
                            .pSubpasses = &half_subpass,
                            .dependencyCount = static_cast<u32>(dependencies.size()),
                            .pDependencies = dependencies.data(),
                        },
                        nullptr, d.dispatch)
                    .value;
    split[1].loadOp = vk::AttachmentLoadOp::eDontCare;
    split[1].initialLayout = vk::ImageLayout::eUndefined;
    half_depth_pass = d.device
                          .createRenderPass(
                              {
                                  .attachmentCount = 1,
                                  .pAttachments = &split[1],
                                  .subpassCount = 1,
                                  .pSubpasses = &depth_subpass,
                                  .dependencyCount = static_cast<u32>(dependencies.size()),
                                  .pDependencies = dependencies.data(),
                              },
                              nullptr, d.dispatch)
                          .value;
    split = overlay_attachments;
    split[1].initialLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal;
    kept_overlay_pass = d.device.createRenderPass(split_info, nullptr, d.dispatch).value;
    // The finished scene as the anti-aliasing or the composite left it, and its depth as the pass
    // over the scene left it.
    split = overlay_attachments;
    split[0].format = PostFormat;
    split[0].initialLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
    split[1].storeOp =
        Motion::Wanted() ? vk::AttachmentStoreOp::eStore : vk::AttachmentStoreOp::eDontCare;
    split[1].initialLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal;
    late_pass = d.device.createRenderPass(split_info, nullptr, d.dispatch).value;

    const vk::AttachmentReference window_reference{
        .attachment = 0,
        .layout = vk::ImageLayout::eColorAttachmentOptimal,
    };
    const vk::SubpassDescription window_subpass{
        .pipelineBindPoint = vk::PipelineBindPoint::eGraphics,
        .colorAttachmentCount = 1,
        .pColorAttachments = &window_reference,
    };

    // The anti-aliasing's source: written whole by the composite once the previous frame's
    // anti-aliasing has read it, then read by this frame's.
    const vk::AttachmentDescription post{
        .format = PostFormat,
        .samples = vk::SampleCountFlagBits::e1,
        .loadOp = vk::AttachmentLoadOp::eDontCare,
        .storeOp = vk::AttachmentStoreOp::eStore,
        .stencilLoadOp = vk::AttachmentLoadOp::eDontCare,
        .stencilStoreOp = vk::AttachmentStoreOp::eDontCare,
        .initialLayout = vk::ImageLayout::eUndefined,
        .finalLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
    };
    const std::array post_dependencies{
        vk::SubpassDependency{
            .srcSubpass = VK_SUBPASS_EXTERNAL,
            .dstSubpass = 0,
            .srcStageMask = vk::PipelineStageFlagBits::eFragmentShader,
            .dstStageMask = vk::PipelineStageFlagBits::eColorAttachmentOutput,
            .dstAccessMask = vk::AccessFlagBits::eColorAttachmentWrite,
        },
        vk::SubpassDependency{
            .srcSubpass = 0,
            .dstSubpass = VK_SUBPASS_EXTERNAL,
            .srcStageMask = vk::PipelineStageFlagBits::eColorAttachmentOutput,
            .dstStageMask = vk::PipelineStageFlagBits::eFragmentShader,
            .srcAccessMask = vk::AccessFlagBits::eColorAttachmentWrite,
            .dstAccessMask = vk::AccessFlagBits::eShaderRead,
        },
    };
    const auto [post_result, post_render_pass] = d.device.createRenderPass(
        {
            .attachmentCount = 1,
            .pAttachments = &post,
            .subpassCount = 1,
            .pSubpasses = &window_subpass,
            .dependencyCount = static_cast<u32>(post_dependencies.size()),
            .pDependencies = post_dependencies.data(),
        },
        nullptr, d.dispatch);
    post_pass = post_render_pass;
    return passes_made && depth_result == vk::Result::eSuccess &&
           shade_result == vk::Result::eSuccess && overlay_result == vk::Result::eSuccess &&
           CreateWindowPass() && post_result == vk::Result::eSuccess && overlay_first_pass &&
           overlay_second_pass && overlay_resume_pass && half_pass && half_depth_pass &&
           kept_overlay_pass && late_pass;
}

// The passes into the window's images, in the format they have now, or into frame generation's
// pictures, which are copied into them.
bool Thread::CreateWindowPass() {
    // The present writes every pixel of the swapchain image once the acquire's semaphore, waited
    // at the colour stage, has signalled, reading the screen's target once it is written.
    vk::AttachmentDescription window{
        .format = swapchain->Format(),
        .samples = vk::SampleCountFlagBits::e1,
        .loadOp = vk::AttachmentLoadOp::eDontCare,
        .storeOp = vk::AttachmentStoreOp::eStore,
        .stencilLoadOp = vk::AttachmentLoadOp::eDontCare,
        .stencilStoreOp = vk::AttachmentStoreOp::eDontCare,
        .initialLayout = vk::ImageLayout::eUndefined,
        .finalLayout = FrameGeneration::Active() ? vk::ImageLayout::eTransferSrcOptimal
                                                 : vk::ImageLayout::ePresentSrcKHR,
    };
    const vk::AttachmentReference window_reference{
        .attachment = 0,
        .layout = vk::ImageLayout::eColorAttachmentOptimal,
    };
    const vk::SubpassDescription window_subpass{
        .pipelineBindPoint = vk::PipelineBindPoint::eGraphics,
        .colorAttachmentCount = 1,
        .pColorAttachments = &window_reference,
    };
    const std::array window_dependencies{
        vk::SubpassDependency{
            .srcSubpass = VK_SUBPASS_EXTERNAL,
            .dstSubpass = 0,
            .srcStageMask = vk::PipelineStageFlagBits::eColorAttachmentOutput,
            .dstStageMask = vk::PipelineStageFlagBits::eColorAttachmentOutput |
                            vk::PipelineStageFlagBits::eFragmentShader,
            .srcAccessMask = vk::AccessFlagBits::eColorAttachmentWrite,
            .dstAccessMask = vk::AccessFlagBits::eColorAttachmentRead |
                             vk::AccessFlagBits::eColorAttachmentWrite |
                             vk::AccessFlagBits::eShaderRead,
        },
        // Before FrameGeneration::ReleasePicture's barrier.
        vk::SubpassDependency{
            .srcSubpass = 0,
            .dstSubpass = VK_SUBPASS_EXTERNAL,
            .srcStageMask = vk::PipelineStageFlagBits::eColorAttachmentOutput,
            .dstStageMask = vk::PipelineStageFlagBits::eColorAttachmentOutput,
            .srcAccessMask = vk::AccessFlagBits::eColorAttachmentWrite,
        },
    };
    const vk::RenderPassCreateInfo info{
        .attachmentCount = 1,
        .pAttachments = &window,
        .subpassCount = 1,
        .pSubpasses = &window_subpass,
        .dependencyCount = static_cast<u32>(window_dependencies.size()),
        .pDependencies = window_dependencies.data(),
    };
    const auto [window_result, window_pass] = d.device.createRenderPass(info, nullptr, d.dispatch);
    composite_pass = window_pass;
    window.loadOp = vk::AttachmentLoadOp::eLoad;
    window.initialLayout = vk::ImageLayout::eColorAttachmentOptimal;
    const auto [windows_result, over_window] = d.device.createRenderPass(info, nullptr, d.dispatch);
    windows_pass = over_window;
    window_format = swapchain->Format();
    window_hdr = swapchain->Hdr();
    return window_result == vk::Result::eSuccess && windows_result == vk::Result::eSuccess;
}

// A pass that draws one target of format, cleared, kept from the frames before (load,
// read by the shaders since) or drawn whole, once its source's writes are done and the previous
// frame's reads and writes of it; it is read once written.
vk::RenderPass Thread::CreateTargetPass(vk::AttachmentLoadOp load, vk::Format format) {
    const vk::AttachmentDescription attachment{
        .format = format,
        .samples = vk::SampleCountFlagBits::e1,
        .loadOp = load,
        .storeOp = vk::AttachmentStoreOp::eStore,
        .stencilLoadOp = vk::AttachmentLoadOp::eDontCare,
        .stencilStoreOp = vk::AttachmentStoreOp::eDontCare,
        .initialLayout = load == vk::AttachmentLoadOp::eLoad
                             ? vk::ImageLayout::eShaderReadOnlyOptimal
                             : vk::ImageLayout::eUndefined,
        .finalLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
    };
    const vk::AttachmentReference reference{
        .attachment = 0,
        .layout = vk::ImageLayout::eColorAttachmentOptimal,
    };
    const vk::SubpassDescription subpass{
        .pipelineBindPoint = vk::PipelineBindPoint::eGraphics,
        .colorAttachmentCount = 1,
        .pColorAttachments = &reference,
    };
    const std::array dependencies{
        vk::SubpassDependency{
            .srcSubpass = VK_SUBPASS_EXTERNAL,
            .dstSubpass = 0,
            .srcStageMask = vk::PipelineStageFlagBits::eColorAttachmentOutput |
                            vk::PipelineStageFlagBits::eFragmentShader,
            .dstStageMask = vk::PipelineStageFlagBits::eFragmentShader |
                            vk::PipelineStageFlagBits::eColorAttachmentOutput,
            .srcAccessMask = vk::AccessFlagBits::eColorAttachmentWrite,
            .dstAccessMask = vk::AccessFlagBits::eShaderRead |
                             vk::AccessFlagBits::eColorAttachmentRead |
                             vk::AccessFlagBits::eColorAttachmentWrite,
        },
        vk::SubpassDependency{
            .srcSubpass = 0,
            .dstSubpass = VK_SUBPASS_EXTERNAL,
            .srcStageMask = vk::PipelineStageFlagBits::eColorAttachmentOutput,
            .dstStageMask = vk::PipelineStageFlagBits::eFragmentShader,
            .srcAccessMask = vk::AccessFlagBits::eColorAttachmentWrite,
            .dstAccessMask = vk::AccessFlagBits::eShaderRead,
        },
    };
    return d.device
        .createRenderPass(
            {
                .attachmentCount = 1,
                .pAttachments = &attachment,
                .subpassCount = 1,
                .pSubpasses = &subpass,
                .dependencyCount = static_cast<u32>(dependencies.size()),
                .pDependencies = dependencies.data(),
            },
            nullptr, d.dispatch)
        .value;
}

vk::Pipeline Thread::CreatePipeline(std::span<const u32> vertex_code,
                                    std::span<const u32> fragment_code,
                                    const vk::PipelineVertexInputStateCreateInfo& vertex_input,
                                    vk::PrimitiveTopology topology, Pass target,
                                    const PipelineStates* states,
                                    std::span<const u32> geometry_code) {
    const auto& dl = d.dispatch;
    const vk::ShaderModule vertex = CreateModule(d, vertex_code);
    // Without a fragment stage a pipeline writes depth alone.
    const vk::ShaderModule fragment =
        fragment_code.empty() ? vk::ShaderModule{} : CreateModule(d, fragment_code);
    const vk::ShaderModule geometry =
        geometry_code.empty() ? vk::ShaderModule{} : CreateModule(d, geometry_code);
    const BuildNote note{vertex, fragment, geometry};
    const Particles::HalfBlend* const half = states != nullptr ? states->half : nullptr;
    // Whether mesh.frag finds the far cascades in images of their own: the same for all of a run.
    const vk::Bool32 far_apart = SceneRing::far_cascades_kept;
    const vk::SpecializationMapEntry far_entry{2, 0, sizeof(far_apart)};
    const vk::SpecializationInfo constants =
        half ? Particles::HalfConstants(*half)
             : vk::SpecializationInfo{1, &far_entry, sizeof(far_apart), &far_apart};
    // The geometry stage last: without one the pipeline takes the first two.
    const std::array stages{
        vk::PipelineShaderStageCreateInfo{
            .stage = vk::ShaderStageFlagBits::eVertex,
            .module = vertex,
            .pName = "main",
        },
        vk::PipelineShaderStageCreateInfo{
            .stage = vk::ShaderStageFlagBits::eFragment,
            .module = fragment,
            .pName = "main",
            .pSpecializationInfo = &constants,
        },
        vk::PipelineShaderStageCreateInfo{
            .stage = vk::ShaderStageFlagBits::eGeometry,
            .module = geometry,
            .pName = "main",
        },
    };
    const vk::PipelineInputAssemblyStateCreateInfo assembly{.topology = topology};
    const vk::PipelineViewportStateCreateInfo viewport{.viewportCount = 1, .scissorCount = 1};
    const bool shadow = target == Pass::Shadow || target == Pass::HalfShadow;
    // The scene's pass, its colour, mask and depth; the occlusion's, its colour; the pass over it,
    // its colour and depth read only; the sky pass's full-screen draws, one in each.
    const bool depth_only = target == Pass::Depth;
    const bool scene = target == Pass::Scene || target == Pass::Split || target == Pass::SkyFar;
    const bool occlusion = target == Pass::SkyOcclusion;
    const bool overlay = target == Pass::SkyBehind || target == Pass::Over;
    const bool sky = occlusion || target == Pass::SkyBehind || target == Pass::SkyFar;
    // Shadow casters move their depth away from the light by a constant and a slope.
    const vk::PipelineRasterizationStateCreateInfo raster{
        .polygonMode = vk::PolygonMode::eFill,
        .cullMode = states != nullptr ? states->cull : vk::CullModeFlagBits::eNone,
        // The casters' bias is the frame's (Scene::Header::caster_slope_bias).
        .depthBiasEnable = shadow,
        .lineWidth = 1.0f,
    };
    const vk::PipelineMultisampleStateCreateInfo multisample{
        .rasterizationSamples = vk::SampleCountFlagBits::e1,
    };
    const vk::PipelineDepthStencilStateCreateInfo depth_state{
        .depthTestEnable = states != nullptr ? states->depth_test
                                             : shadow || scene || target == Pass::SkyBehind ||
                                                   target == Pass::Over,
        .depthWriteEnable = states != nullptr ? states->depth_write : shadow || scene,
        // The half depth is written whole over what was there.
        .depthCompareOp = target == Pass::HalfDepth                  ? vk::CompareOp::eAlways
                          : states != nullptr && states->depth_equal ? vk::CompareOp::eEqual
                                                                     : vk::CompareOp::eLessOrEqual,
    };
    const vk::PipelineColorBlendAttachmentState write_all{
        .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                          vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA,
    };
    const vk::PipelineColorBlendAttachmentState write_none{};
    // The colour over the scene by its alpha, the scene's alpha kept (FUN_006769c0's blend 4, 5,
    // 0, 1).
    const vk::PipelineColorBlendAttachmentState blend_over{
        .blendEnable = VK_TRUE,
        .srcColorBlendFactor = vk::BlendFactor::eSrcAlpha,
        .dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha,
        .colorBlendOp = vk::BlendOp::eAdd,
        .srcAlphaBlendFactor = vk::BlendFactor::eZero,
        .dstAlphaBlendFactor = vk::BlendFactor::eOne,
        .alphaBlendOp = vk::BlendOp::eAdd,
        .colorWriteMask = write_all.colorWriteMask,
    };
    // Without the independentBlend feature both of a pass's targets take the same state.
    const bool over = target == Pass::SkyOcclusion || target == Pass::Over;
    const vk::PipelineColorBlendAttachmentState first = states != nullptr ? states->blend
                                                        : over            ? blend_over
                                                                          : write_all;
    const bool two = scene || target == Pass::Half;
    const std::array blends{first, two ? first : write_none};
    const vk::PipelineColorBlendStateCreateInfo blend_state{
        .attachmentCount = shadow || depth_only || target == Pass::HalfDepth ? 0u
                           : two                                             ? 2u
                                                                             : 1u,
        .pAttachments = blends.data(),
    };
    const std::array dynamic{vk::DynamicState::eViewport, vk::DynamicState::eScissor,
                             vk::DynamicState::eDepthBias};
    const vk::PipelineDynamicStateCreateInfo dynamic_state{
        .dynamicStateCount = static_cast<u32>(dynamic.size()) - (shadow ? 0u : 1u),
        .pDynamicStates = dynamic.data(),
    };
    const vk::GraphicsPipelineCreateInfo info{
        .stageCount = geometry   ? 3u
                      : fragment ? 2u
                                 : 1u,
        .pStages = stages.data(),
        .pVertexInputState = &vertex_input,
        .pInputAssemblyState = &assembly,
        .pViewportState = &viewport,
        .pRasterizationState = &raster,
        .pMultisampleState = &multisample,
        .pDepthStencilState = &depth_state,
        .pColorBlendState = &blend_state,
        .pDynamicState = &dynamic_state,
        .layout =
            target == Pass::Composite || target == Pass::Post || target == Pass::WindowComposite
                ? composite_layout
            : target == Pass::Gain ? gain_layout
            : (target == Pass::Present && window_hdr) || target == Pass::Encoded
                ? present_hdr_layout
            : target == Pass::Bloom || target == Pass::AntiAliasing || target == Pass::Present ||
                    target == Pass::Generated || target == Pass::Window ||
                    target == Pass::HalfDepth || target == Pass::HalfApply
                ? post_layout
            : sky                                 ? sky_layout
            : target == Pass::Split               ? split_layout
            : states != nullptr && states->layout ? states->layout
                                                  : layout,
        .renderPass = shadow       ? shadow_passes[target == Pass::HalfShadow]
                      : depth_only ? depth_pass
                      : scene      ? render_passes[1][1]
                      : occlusion  ? shade_pass
                      : overlay || target == Pass::HalfApply                 ? overlay_pass
                      : target == Pass::Half                                 ? half_pass
                      : target == Pass::HalfDepth                            ? half_depth_pass
                      : target == Pass::Late                                 ? late_pass
                      : target == Pass::SkyTarget                            ? sky_target_pass
                      : target == Pass::Bloom                                ? bloom_pass
                      : target == Pass::Present || target == Pass::Generated ? composite_pass
                      : target == Pass::Window || target == Pass::WindowComposite
                          ? Screen::WindowPass(true)
                      : target == Pass::Gain || target == Pass::Encoded ? gain_pass
                                                                        : post_pass,
    };
    const auto [result, pipeline] =
        d.device.createGraphicsPipeline(d.pipeline_cache, info, nullptr, dl);
    d.device.destroyShaderModule(vertex, nullptr, dl);
    d.device.destroyShaderModule(fragment, nullptr, dl);
    if (geometry) {
        d.device.destroyShaderModule(geometry, nullptr, dl);
    }
    if (result != vk::Result::eSuccess) {
        LogNoPipeline(result);
        return {};
    }
    return pipeline;
}

void Thread::CreateLater(vk::Pipeline& pipeline, std::span<const u32> vertex_code,
                         std::span<const u32> fragment_code,
                         const vk::PipelineVertexInputStateCreateInfo& vertex_input, Pass target,
                         const PipelineStates& states, std::span<const u32> geometry_code) {
    Pipelines::Later([this, &pipeline, vertex_code, fragment_code, &vertex_input, target, states,
                      geometry_code] {
        pipeline =
            CreatePipeline(vertex_code, fragment_code, vertex_input,
                           vk::PrimitiveTopology::eTriangleList, target, &states, geometry_code);
    });
}

// What split.vert reads besides the scene's: the buffers of the meshes, and its indices. True
// without them where a vertex stage may not read as many buffers (it reads two, the frame set
// three).
bool Thread::CreateSplit(std::span<const vk::PushConstantRange> ranges) {
    const auto& dl = d.dispatch;
    if (d.gpu.getProperties(dl).limits.maxPerStageDescriptorStorageBuffers < 5) {
        return true;
    }
    split_indices = memory->CreateBuffer(u64{Scene::MaxSplitTriangles} *
                                             Scene::SplitPattern.size() * sizeof(u32),
                                         vk::BufferUsageFlagBits::eIndexBuffer, Placement::Upload);
    if (split_indices.mapped == nullptr) {
        return false;
    }
    auto* const indices = reinterpret_cast<u32*>(split_indices.mapped);
    for (u32 i = 0; i < Scene::MaxSplitTriangles * Scene::SplitPattern.size(); i++) {
        indices[i] = i / Scene::SplitPattern.size() * Scene::SplitVertices +
                     Scene::SplitPattern[i % Scene::SplitPattern.size()];
    }
    constexpr auto Type = vk::DescriptorType::eStorageBuffer;
    const std::array bindings{
        vk::DescriptorSetLayoutBinding{0, Type, 1, vk::ShaderStageFlagBits::eVertex},
        vk::DescriptorSetLayoutBinding{1, Type, 1, vk::ShaderStageFlagBits::eVertex},
    };
    const vk::DescriptorSetLayout set_layout =
        d.device
            .createDescriptorSetLayout(
                {.bindingCount = static_cast<u32>(bindings.size()), .pBindings = bindings.data()},
                nullptr, dl)
            .value;
    const vk::DescriptorPoolSize size{Type, slot_count * static_cast<u32>(bindings.size())};
    const vk::DescriptorPool pool =
        d.device
            .createDescriptorPool({.maxSets = slot_count, .poolSizeCount = 1, .pPoolSizes = &size},
                                  nullptr, dl)
            .value;
    if (!set_layout || !pool) {
        return false;
    }
    const std::vector<vk::DescriptorSetLayout> layouts(slot_count, set_layout);
    const auto [result, sets] = d.device.allocateDescriptorSets(
        {.descriptorPool = pool, .descriptorSetCount = slot_count, .pSetLayouts = layouts.data()},
        dl);
    if (result != vk::Result::eSuccess) {
        return false;
    }
    split_sets.assign(sets.begin(), sets.end());
    // As layout for the sets and constants before it, so that what is bound for one stays for both.
    const std::array set_layouts{Textures::SetLayout(), frame_set_layout, set_layout};
    split_layout = d.device
                       .createPipelineLayout(
                           {
                               .setLayoutCount = static_cast<u32>(set_layouts.size()),
                               .pSetLayouts = set_layouts.data(),
                               .pushConstantRangeCount = static_cast<u32>(ranges.size()),
                               .pPushConstantRanges = ranges.data(),
                           },
                           nullptr, dl)
                       .value;
    return static_cast<bool>(split_layout);
}

// Points the slot's set at the meshes' buffers, which a grown pool replaces.
void Thread::PointSplit(u32 slot) {
    split_set = nullptr;
    if (split_sets.empty() || Meshes::LargestBuffer() > max_storage_range) {
        return;
    }
    split_set = split_sets[slot];
    const std::array buffers{
        vk::DescriptorBufferInfo{Meshes::VertexBuffer(), 0, vk::WholeSize},
        vk::DescriptorBufferInfo{Meshes::IndexBuffer(), 0, vk::WholeSize},
    };
    const vk::WriteDescriptorSet write{
        .dstSet = split_set,
        .dstBinding = 0,
        .descriptorCount = static_cast<u32>(buffers.size()),
        .descriptorType = vk::DescriptorType::eStorageBuffer,
        .pBufferInfo = buffers.data(),
    };
    d.device.updateDescriptorSets(write, {}, d.dispatch);
}

bool Thread::CreatePipelines() {
    command_stages = vk::ShaderStageFlagBits::eFragment;
    if (d.geometry_shaders) {
        command_stages |= vk::ShaderStageFlagBits::eGeometry;
    }
    const std::array ranges{
        vk::PushConstantRange{
            .stageFlags = vk::ShaderStageFlagBits::eVertex,
            .size = CommandOffset,
        },
        vk::PushConstantRange{
            .stageFlags = command_stages,
            .offset = CommandOffset,
            .size = sizeof(ShellConstants),
        },
    };
    const std::array set_layouts{Textures::SetLayout(), frame_set_layout};
    layout = d.device
                 .createPipelineLayout(
                     {
                         .setLayoutCount = static_cast<u32>(set_layouts.size()),
                         .pSetLayouts = set_layouts.data(),
                         .pushConstantRangeCount = static_cast<u32>(ranges.size()),
                         .pPushConstantRanges = ranges.data(),
                     },
                     nullptr, d.dispatch)
                 .value;
    if (!CreateSplit(ranges)) {
        return false;
    }

    // The markers are per-instance attributes read from the scene ring.
    const vk::VertexInputBindingDescription marker_binding{
        .binding = 0,
        .stride = sizeof(Scene::Marker),
        .inputRate = vk::VertexInputRate::eInstance,
    };
    const std::array marker_attributes{
        vk::VertexInputAttributeDescription{
            .location = 0,
            .binding = 0,
            .format = vk::Format::eR32G32B32Sfloat,
            .offset = 0,
        },
        vk::VertexInputAttributeDescription{
            .location = 1,
            .binding = 0,
            .format = vk::Format::eR32Uint,
            .offset = 12,
        },
    };
    const vk::PipelineVertexInputStateCreateInfo marker_input{
        .vertexBindingDescriptionCount = 1,
        .pVertexBindingDescriptions = &marker_binding,
        .vertexAttributeDescriptionCount = static_cast<u32>(marker_attributes.size()),
        .pVertexAttributeDescriptions = marker_attributes.data(),
    };
    lines = CreatePipeline(GRR_DEBUG_VERT, GRR_DEBUG_FRAG, marker_input,
                           vk::PrimitiveTopology::eLineList);

    // The vertices' positions and their other attributes from the mesh buffer. The vertex programs
    // take their draw from the draws' buffer (draw.glsl): each indirect command's first instance is
    // its first draw's index.
    const std::array mesh_bindings{
        vk::VertexInputBindingDescription{
            .binding = 0,
            .stride = sizeof(Meshes::Position),
            .inputRate = vk::VertexInputRate::eVertex,
        },
        vk::VertexInputBindingDescription{
            .binding = 1,
            .stride = sizeof(Meshes::Vertex),
            .inputRate = vk::VertexInputRate::eVertex,
        },
        vk::VertexInputBindingDescription{
            .binding = 2,
            .stride = sizeof(Meshes::Surface),
            .inputRate = vk::VertexInputRate::eVertex,
        },
    };
    const std::array mesh_attributes{
        vk::VertexInputAttributeDescription{
            .location = 0,
            .binding = 0,
            .format = vk::Format::eR32G32B32Sfloat,
        },
        // Both texture coordinates in one attribute: a device has 16 locations for certain.
        vk::VertexInputAttributeDescription{
            .location = 6,
            .binding = 2,
            .format = vk::Format::eR32G32B32A32Sfloat,
            .offset = offsetof(Meshes::Surface, texcoord),
        },
        vk::VertexInputAttributeDescription{
            .location = 7,
            .binding = 1,
            .format = vk::Format::eR8G8B8A8Uint,
            .offset = offsetof(Meshes::Vertex, bones),
        },
        vk::VertexInputAttributeDescription{
            .location = 8,
            .binding = 1,
            .format = vk::Format::eR32G32B32A32Sfloat,
            .offset = offsetof(Meshes::Vertex, weights),
        },
        vk::VertexInputAttributeDescription{
            .location = 11,
            .binding = 2,
            .format = vk::Format::eR16G16B16A16Sfloat,
            .offset = offsetof(Meshes::Surface, normal),
        },
        vk::VertexInputAttributeDescription{
            .location = 13,
            .binding = 1,
            .format = vk::Format::eR8G8B8A8Unorm,
            .offset = offsetof(Meshes::Vertex, colour),
        },
        vk::VertexInputAttributeDescription{
            .location = 14,
            .binding = 1,
            .format = vk::Format::eR16G16B16A16Sfloat,
            .offset = offsetof(Meshes::Vertex, tangent),
        },
        vk::VertexInputAttributeDescription{
            .location = 15,
            .binding = 1,
            .format = vk::Format::eR16G16B16A16Sfloat,
            .offset = offsetof(Meshes::Vertex, binormal),
        },
    };
    static_assert(offsetof(Meshes::Surface, texcoord1) ==
                  offsetof(Meshes::Surface, texcoord) + 2 * sizeof(float));
    const vk::PipelineVertexInputStateCreateInfo scene_input{
        .vertexBindingDescriptionCount = static_cast<u32>(mesh_bindings.size()),
        .pVertexBindingDescriptions = mesh_bindings.data(),
        .vertexAttributeDescriptionCount = static_cast<u32>(mesh_attributes.size()),
        .pVertexAttributeDescriptions = mesh_attributes.data(),
    };
    // A solid draw's depth (solid.vert) reads the position, the first.
    const vk::PipelineVertexInputStateCreateInfo solid_input{
        .vertexBindingDescriptionCount = 1,
        .pVertexBindingDescriptions = mesh_bindings.data(),
        .vertexAttributeDescriptionCount = 1,
        .pVertexAttributeDescriptions = mesh_attributes.data(),
    };
    // The faces that mesh.frag leaves out of all of a pipeline's draws are culled before it.
    PipelineStates scene_states{
        .blend = {.colorWriteMask =
                      vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                      vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA},
        .cull = vk::CullModeFlagBits::eBack,
        .depth_test = true,
        .depth_write = true,
    };
    for (u32 state = 0; state < meshes.size(); state++) {
        PipelineStates states = scene_states;
        states.cull = (state & SceneRing::CullsBack) != 0 ? vk::CullModeFlagBits::eBack
                                                          : vk::CullModeFlagBits::eNone;
        if (state < cut_depths.size()) {
            cut_depths[state] =
                CreatePipeline(GRR_MESH_LEAF_VERT, GRR_CUT_FRAG, scene_input,
                               vk::PrimitiveTopology::eTriangleList, Pass::Depth, &states);
        }
        states.depth_equal = (state & SceneRing::DepthFirst) != 0;
        states.depth_write = !states.depth_equal;
        meshes[state] = CreatePipeline(GRR_MESH_VERT, GRR_MESH_FOGGED_FRAG, scene_input,
                                       vk::PrimitiveTopology::eTriangleList, Pass::Scene, &states);
    }
    leaves = CreatePipeline(GRR_MESH_LEAF_VERT, GRR_MESH_LEAF_FRAG, scene_input,
                            vk::PrimitiveTopology::eTriangleList);
    if (!leaves) {
        return false;
    }
    const auto split = [&](std::span<const u32> vertex, std::span<const u32> fragment,
                           std::span<const u32> geometry, std::span<const u32> both) {
        return d.vertex_splits
                   ? CreatePipeline(both, fragment, {}, vk::PrimitiveTopology::eTriangleList,
                                    Pass::Split, &scene_states)
               : d.geometry_shaders
                   ? CreatePipeline(vertex, fragment, scene_input,
                                    vk::PrimitiveTopology::eTriangleList, Pass::Scene,
                                    &scene_states, geometry)
                   : CreatePipeline(GRR_MESH_VERT, GRR_MESH_FOGGED_FRAG, scene_input,
                                    vk::PrimitiveTopology::eTriangleList, Pass::Scene,
                                    &scene_states);
    };
    if (split_layout) {
        split_meshes =
            CreatePipeline(GRR_SPLIT_VERT, GRR_MESH_FOGGED_FRAG, {},
                           vk::PrimitiveTopology::eTriangleList, Pass::Split, &scene_states);
        split_toon =
            CreatePipeline(GRR_SPLIT_VERT, GRR_MESH_TOON_FRAG, {},
                           vk::PrimitiveTopology::eTriangleList, Pass::Split, &scene_states);
        if (!split_meshes || !split_toon) {
            return false;
        }
    }
    scene_states.cull = vk::CullModeFlagBits::eFront;
    split_contours = {
        split(GRR_SHELL_VERT, GRR_SHELL_FOGGED_FRAG, GRR_SHELL_GEOM, GRR_SPLIT_SHELL_VERT),
        split(GRR_SHELL_VERT, GRR_SHELL_CUT_FOGGED_FRAG, GRR_SHELL_CUT_GEOM,
              GRR_SPLIT_SHELL_CUT_VERT)};
    if (d.geometry_shaders || d.vertex_splits) {
        shaded_contours =
            split(GRR_SHELL_VERT, GRR_SHELL_SHADED_FRAG, GRR_SHELL_GEOM, GRR_SPLIT_SHELL_VERT);
        if (!shaded_contours) {
            return false;
        }
    }
    clouds = CreatePipeline(GRR_MESH_VERT, GRR_MESH_FRAG, scene_input,
                            vk::PrimitiveTopology::eTriangleList, Pass::Over);
    // FUN_00673c90 turns the colour off and culls nothing around the occluders.
    PipelineStates solid_states{.depth_test = true, .depth_write = true};
    solid_depths[1] =
        CreatePipeline(GRR_SOLID_VERT, {}, solid_input, vk::PrimitiveTopology::eTriangleList,
                       Pass::Depth, &solid_states);
    solid_states.cull = vk::CullModeFlagBits::eBack;
    solid_depths[0] =
        CreatePipeline(GRR_SOLID_VERT, {}, solid_input, vk::PrimitiveTopology::eTriangleList,
                       Pass::Depth, &solid_states);
    // They write their depth as well: the small solids get theirs here alone (SmallSolid).
    for (u32 culled = 0; culled < solids.size(); culled++) {
        scene_states.cull = culled != 0 ? vk::CullModeFlagBits::eBack : vk::CullModeFlagBits::eNone;
        solids[culled] =
            CreatePipeline(GRR_MESH_VERT, GRR_MESH_FOGGED_FRAG, scene_input,
                           vk::PrimitiveTopology::eTriangleList, Pass::Scene, &scene_states);
        main_solids[culled] =
            CreatePipeline(GRR_MESH_MAIN_VERT, GRR_MESH_MAIN_FRAG, scene_input,
                           vk::PrimitiveTopology::eTriangleList, Pass::Scene, &scene_states);
        main_solids[2 + culled] =
            CreatePipeline(GRR_MESH_MAIN_VERT, GRR_MESH_MAIN_LIT_FRAG, scene_input,
                           vk::PrimitiveTopology::eTriangleList, Pass::Scene, &scene_states);
    }
    stand_ins = CreatePipeline(GRR_STANDIN_VERT, GRR_STANDIN_FRAG, scene_input,
                               vk::PrimitiveTopology::eTriangleList, Pass::Scene, &scene_states);
    // The casters read World where the meshes read World * ViewProj. The shadow pass culls their
    // back faces (FUN_00674b30: cull value 2 with the game's HiRes shadows, 0x19e82c1, on unless
    // it starts with -lowresshadows), as the scene pass's cull value 2 does.
    const PipelineStates caster_states{
        .cull = vk::CullModeFlagBits::eBack,
        .depth_test = true,
        .depth_write = true,
    };
    PipelineStates placed_states = caster_states;
    placed_states.layout = Casters::TrianglesLayout();
    for (const bool half : {false, true}) {
        const Pass pass = half ? Pass::HalfShadow : Pass::Shadow;
        shadows[half] = CreatePipeline(GRR_SHADOW_VERT, GRR_SHADOW_FRAG, scene_input,
                                       vk::PrimitiveTopology::eTriangleList, pass, &caster_states);
        solid_shadows[half] =
            CreatePipeline(GRR_SOLID_SHADOW_VERT, {}, solid_input,
                           vk::PrimitiveTopology::eTriangleList, pass, &caster_states);
        placed_shadows[half] = CreatePipeline(
            GRR_PLACED_VERT, {}, {}, vk::PrimitiveTopology::eTriangleList, pass, &placed_states);
    }
    if (!lines || std::ranges::contains(meshes, vk::Pipeline{}) || !cut_depths[0] ||
        !cut_depths[1] || !split_contours[0] || !split_contours[1] || !clouds || !solid_depths[0] ||
        !solid_depths[1] || !solids[0] || !solids[1] ||
        std::ranges::contains(main_solids, vk::Pipeline{}) || !stand_ins ||
        std::ranges::contains(shadows, vk::Pipeline{}) ||
        std::ranges::contains(solid_shadows, vk::Pipeline{}) ||
        std::ranges::contains(placed_shadows, vk::Pipeline{}) || !CreateBloom() ||
        !CreateComposite() || !CreateSky()) {
        return false;
    }
    sky_meshes = CreatePipeline(GRR_MESH_VERT, GRR_MESH_FRAG, scene_input,
                                vk::PrimitiveTopology::eTriangleList, Pass::SkyTarget);
    // The transparents' blend mode 0 and cull value 2 (FUN_00676120).
    const PipelineStates blended_states{
        .blend =
            {
                .blendEnable = VK_TRUE,
                .srcColorBlendFactor = EffectBlends[0].colour_source,
                .dstColorBlendFactor = EffectBlends[0].colour_target,
                .colorBlendOp = EffectBlends[0].colour,
                .srcAlphaBlendFactor = EffectBlends[0].alpha_source,
                .dstAlphaBlendFactor = EffectBlends[0].alpha_target,
                .alphaBlendOp = EffectBlends[0].alpha,
                .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                                  vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA,
            },
        .cull = vk::CullModeFlagBits::eBack,
        .depth_test = true,
        .depth_write = false,
    };
    blended = CreatePipeline(GRR_MESH_VERT, GRR_MESH_FRAG, scene_input,
                             vk::PrimitiveTopology::eTriangleList, Pass::Over, &blended_states);
    // Blend mode 3, nothing culled (FUN_00676120 leaves the cull value 0 from the item before).
    PipelineStates glasses_states = blended_states;
    glasses_states.blend.srcColorBlendFactor = EffectBlends[3].colour_source;
    glasses_states.blend.dstColorBlendFactor = EffectBlends[3].colour_target;
    glasses_states.blend.colorBlendOp = EffectBlends[3].colour;
    glasses_states.blend.srcAlphaBlendFactor = EffectBlends[3].alpha_source;
    glasses_states.blend.dstAlphaBlendFactor = EffectBlends[3].alpha_target;
    glasses_states.blend.alphaBlendOp = EffectBlends[3].alpha;
    glasses_states.cull = vk::CullModeFlagBits::eNone;
    glasses = CreatePipeline(GRR_MESH_VERT, GRR_MESH_FRAG, scene_input,
                             vk::PrimitiveTopology::eTriangleList, Pass::Over, &glasses_states);
    // The opaque pass culls the enemies' back faces (FUN_00673c90, the game's 0x19e8304 set).
    const PipelineStates enemy_states{
        .blend = {.colorWriteMask = blended_states.blend.colorWriteMask},
        .cull = vk::CullModeFlagBits::eBack,
        .depth_test = true,
        .depth_write = true,
    };
    enemies =
        d.vertex_splits
            ? CreatePipeline(GRR_SPLIT_ENEMY_VERT, GRR_ENEMY_FOGGED_FRAG, {},
                             vk::PrimitiveTopology::eTriangleList, Pass::Split, &enemy_states)
        : d.geometry_shaders
            ? CreatePipeline(GRR_ENEMY_SPLIT_VERT, GRR_ENEMY_FOGGED_FRAG, scene_input,
                             vk::PrimitiveTopology::eTriangleList, Pass::Scene, &enemy_states,
                             GRR_ENEMY_GEOM)
            : CreatePipeline(GRR_ENEMY_VERT, GRR_ENEMY_FOGGED_FRAG, scene_input,
                             vk::PrimitiveTopology::eTriangleList, Pass::Scene, &enemy_states);
    // The gravity stones in the same states (FUN_006747f0), over the scene.
    stones = CreatePipeline(GRR_MESH_VERT, GRR_MESH_STONE_FRAG, scene_input,
                            vk::PrimitiveTopology::eTriangleList, Pass::Over, &enemy_states);
    PipelineStates enemy_contour_states = enemy_states;
    enemy_contour_states.cull = vk::CullModeFlagBits::eFront;
    enemy_contours = d.vertex_splits ? CreatePipeline(GRR_SPLIT_ENEMY_VERT, GRR_ENEMY_FOGGED_FRAG,
                                                      {}, vk::PrimitiveTopology::eTriangleList,
                                                      Pass::Split, &enemy_contour_states)
                     : d.geometry_shaders
                         ? CreatePipeline(GRR_ENEMY_SPLIT_VERT, GRR_ENEMY_FOGGED_FRAG, scene_input,
                                          vk::PrimitiveTopology::eTriangleList, Pass::Scene,
                                          &enemy_contour_states, GRR_ENEMY_GEOM)
                         : CreatePipeline(GRR_ENEMY_VERT, GRR_ENEMY_FOGGED_FRAG, scene_input,
                                          vk::PrimitiveTopology::eTriangleList, Pass::Scene,
                                          &enemy_contour_states);
    if (!d.geometry_shaders && !d.vertex_splits) {
        LOG_INFO(Render_Vulkan,
                 "GRRport: the GPU has no geometry shaders: the enemies' triangles are drawn as "
                 "the meshes hold them, not split in four, and their contour shells and the "
                 "characters' keep the triangles the game's geometry programs leave out");
    }
    if (!sky_meshes || !blended || !glasses || !stones || !enemies || !enemy_contours) {
        return false;
    }
    for (u32 i = 0; i < EffectPipelines; i++) {
        const EffectBlend& blend = EffectBlends[i / (2 * EffectTests)];
        const u32 test = i % EffectTests;
        const PipelineStates states{
            .blend =
                {
                    .blendEnable = VK_TRUE,
                    .srcColorBlendFactor = blend.colour_source,
                    .dstColorBlendFactor = blend.colour_target,
                    .colorBlendOp = blend.colour,
                    .srcAlphaBlendFactor = blend.alpha_source,
                    .dstAlphaBlendFactor = blend.alpha_target,
                    .alphaBlendOp = blend.alpha,
                    .colorWriteMask =
                        vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                        vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA,
                },
            .cull = (i / EffectTests) % 2 != 0 ? vk::CullModeFlagBits::eBack
                                               : vk::CullModeFlagBits::eNone,
            .depth_test = test != 0,
            .depth_write = test == 2,
        };
        CreateLater(effects[i], GRR_EFFECT_VERT, GRR_EFFECT_FRAG, scene_input, Pass::Over, states);
        CreateLater(late_effects[i], GRR_EFFECT_VERT, GRR_EFFECT_FRAG, scene_input, Pass::Late,
                    states);
        if (const auto& half = HalfEffects[i / (2 * EffectTests)]; half && !states.depth_write) {
            CreateLater(half_effects[i], GRR_EFFECT_VERT, GRR_EFFECT_HALF_FRAG, scene_input,
                        Pass::Half,
                        {.blend = Particles::HalfAttachment(*half),
                         .cull = states.cull,
                         .depth_test = states.depth_test,
                         .depth_write = false,
                         .half = &*half});
        }
    }
    // The distortion items: over the scene by their alpha, the scene's alpha kept
    // (FUN_00673a30's blend 4, 5, 0, 1).
    for (u32 i = 0; i < distortions.size(); i++) {
        const u32 test = i % EffectTests;
        const PipelineStates states{
            .blend =
                {
                    .blendEnable = VK_TRUE,
                    .srcColorBlendFactor = vk::BlendFactor::eSrcAlpha,
                    .dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha,
                    .colorBlendOp = vk::BlendOp::eAdd,
                    .srcAlphaBlendFactor = vk::BlendFactor::eZero,
                    .dstAlphaBlendFactor = vk::BlendFactor::eOne,
                    .alphaBlendOp = vk::BlendOp::eAdd,
                    .colorWriteMask = blended_states.blend.colorWriteMask,
                },
            .cull =
                i / EffectTests != 0 ? vk::CullModeFlagBits::eBack : vk::CullModeFlagBits::eNone,
            .depth_test = test != 0,
            .depth_write = test == 2,
        };
        CreateLater(distortions[i], GRR_EFFECT_VERT, GRR_EFFECT_FRAG, scene_input, Pass::Over,
                    states);
    }
    // The lists' mesh items: blend mode 0 and the depth written; the contour shells' front
    // faces culled.
    PipelineStates list_states = blended_states;
    list_states.depth_write = true;
    PipelineStates shell_states = list_states;
    shell_states.cull = vk::CullModeFlagBits::eFront;
    // CreateLater reads it when it makes the pipelines.
    const vk::PipelineVertexInputStateCreateInfo no_input;
    for (const Pass pass : {Pass::Over, Pass::Late}) {
        auto& pipelines = pass == Pass::Over ? effects : late_effects;
        const auto list = [&](u32 state) -> vk::Pipeline& {
            return pipelines[EffectPipeline(state)];
        };
        const auto split = [&](u32 state, std::span<const u32> vertex,
                               std::span<const u32> fragment, PipelineStates states,
                               std::span<const u32> geometry, std::span<const u32> both) {
            if (d.vertex_splits) {
                states.layout = split_layout;
                CreateLater(list(state), both, fragment, no_input, pass, states);
            } else if (d.geometry_shaders) {
                CreateLater(list(state), vertex, fragment, scene_input, pass, states, geometry);
            } else {
                CreateLater(list(state), GRR_MESH_VERT, GRR_MESH_FRAG, scene_input, pass, states);
            }
        };
        const auto enemy = [&](u32 state, PipelineStates states) {
            if (d.vertex_splits) {
                states.layout = split_layout;
                CreateLater(list(state), GRR_SPLIT_ENEMY_VERT, GRR_ENEMY_FRAG, no_input, pass,
                            states);
            } else if (d.geometry_shaders) {
                CreateLater(list(state), GRR_ENEMY_SPLIT_VERT, GRR_ENEMY_FRAG, scene_input, pass,
                            states, GRR_ENEMY_GEOM);
            } else {
                CreateLater(list(state), GRR_ENEMY_VERT, GRR_ENEMY_FRAG, scene_input, pass, states);
            }
        };
        split(Scene::ListCharacterState, GRR_MESH_SPLIT_VERT, GRR_MESH_FRAG, list_states,
              GRR_CONTOUR_GEOM, GRR_SPLIT_LISTED_VERT);
        split(Scene::ListContourState, GRR_SHELL_VERT, GRR_SHELL_CUT_FRAG, shell_states,
              GRR_SHELL_CUT_GEOM, GRR_SPLIT_SHELL_CUT_VERT);
        enemy(Scene::ListEnemyState, list_states);
        enemy(Scene::ListEnemyContourState, shell_states);
    }
    Pipelines::Wait();
    const auto made = [](vk::Pipeline pipeline) { return static_cast<bool>(pipeline); };
    for (u32 state = 0; state < Scene::ListCharacterState; state++) {
        if (FitsHalf(state) && !half_effects[EffectPipeline(state)]) {
            return false;
        }
    }
    return std::ranges::all_of(effects, made) && std::ranges::all_of(late_effects, made) &&
           std::ranges::all_of(distortions, made);
}

// The targets of the effects at half the scene's size, unless there are some.
bool Thread::CreateHalfTargets() {
    if (half_framebuffer) {
        return true;
    }
    half_extent = vk::Extent2D{(scene_extent.width + 1) / 2, (scene_extent.height + 1) / 2};
    half_depth = memory->CreateImage(DepthFormat, half_extent,
                                     vk::ImageUsageFlagBits::eDepthStencilAttachment,
                                     vk::ImageAspectFlagBits::eDepth);
    half_colour = memory->CreateImage(SceneFormat, half_extent,
                                      vk::ImageUsageFlagBits::eColorAttachment |
                                          vk::ImageUsageFlagBits::eSampled,
                                      vk::ImageAspectFlagBits::eColor);
    half_ink = memory->CreateImage(HalfInkFormat, half_extent,
                                   vk::ImageUsageFlagBits::eColorAttachment |
                                       vk::ImageUsageFlagBits::eSampled,
                                   vk::ImageAspectFlagBits::eColor);
    if (!half_depth.image || !half_colour.image || !half_ink.image) {
        memory->Destroy(half_depth);
        memory->Destroy(half_colour);
        memory->Destroy(half_ink);
        return false;
    }
    const auto framebuffer = [&](vk::RenderPass pass, std::span<const vk::ImageView> views) {
        return d.device
            .createFramebuffer(
                {
                    .renderPass = pass,
                    .attachmentCount = static_cast<u32>(views.size()),
                    .pAttachments = views.data(),
                    .width = half_extent.width,
                    .height = half_extent.height,
                    .layers = 1,
                },
                nullptr, d.dispatch)
            .value;
    };
    const std::array views{half_colour.view, half_depth.view, half_ink.view};
    half_depth_framebuffer = framebuffer(half_depth_pass, std::span{views}.subspan(1, 1));
    half_framebuffer = framebuffer(half_pass, views);
    const std::array infos{
        vk::DescriptorImageInfo{target_sampler, depth.view,
                                vk::ImageLayout::eDepthStencilReadOnlyOptimal},
        vk::DescriptorImageInfo{bloom_sampler, half_colour.view,
                                vk::ImageLayout::eShaderReadOnlyOptimal},
        vk::DescriptorImageInfo{bloom_sampler, half_ink.view,
                                vk::ImageLayout::eShaderReadOnlyOptimal},
    };
    std::array<vk::WriteDescriptorSet, 3> writes{};
    for (u32 i = 0; i < writes.size(); i++) {
        writes[i] = {.dstSet = half_sets[i],
                     .dstBinding = 0,
                     .descriptorCount = 1,
                     .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                     .pImageInfo = &infos[i]};
    }
    d.device.updateDescriptorSets(writes, {}, d.dispatch);
    return half_depth_framebuffer && half_framebuffer;
}

bool Thread::CreateBloom() {
    const auto& dl = d.dispatch;
    // Each target is written whole.
    bloom_pass = CreateTargetPass(vk::AttachmentLoadOp::eDontCare);
    bloom_sampler = d.device
                        .createSampler(
                            {
                                .magFilter = vk::Filter::eLinear,
                                .minFilter = vk::Filter::eLinear,
                                .mipmapMode = vk::SamplerMipmapMode::eNearest,
                                .addressModeU = vk::SamplerAddressMode::eClampToEdge,
                                .addressModeV = vk::SamplerAddressMode::eClampToEdge,
                                .addressModeW = vk::SamplerAddressMode::eClampToEdge,
                            },
                            nullptr, dl)
                        .value;
    const vk::DescriptorSetLayoutBinding binding{
        .binding = 0,
        .descriptorType = vk::DescriptorType::eCombinedImageSampler,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eFragment,
    };
    post_set_layout =
        d.device.createDescriptorSetLayout({.bindingCount = 1, .pBindings = &binding}, nullptr, dl)
            .value;
    const vk::DescriptorPoolSize size{vk::DescriptorType::eCombinedImageSampler,
                                      static_cast<u32>(post_sets.size() + half_sets.size()) + 7};
    post_pool = d.device
                    .createDescriptorPool(
                        {.maxSets = size.descriptorCount, .poolSizeCount = 1, .pPoolSizes = &size},
                        nullptr, dl)
                    .value;
    if (!bloom_pass || !bloom_sampler || !post_set_layout || !post_pool) {
        return false;
    }
    const std::vector<vk::DescriptorSetLayout> layouts(post_sets.size() + half_sets.size(),
                                                       post_set_layout);
    const auto [result, sets] =
        d.device.allocateDescriptorSets({.descriptorPool = post_pool,
                                         .descriptorSetCount = static_cast<u32>(layouts.size()),
                                         .pSetLayouts = layouts.data()},
                                        dl);
    if (result != vk::Result::eSuccess) {
        return false;
    }
    std::ranges::copy_n(sets.begin(), post_sets.size(), post_sets.begin());
    std::ranges::copy_n(sets.begin() + post_sets.size(), half_sets.size(), half_sets.begin());
    const vk::PushConstantRange range{
        .stageFlags = vk::ShaderStageFlagBits::eFragment,
        .size = sizeof(BloomConstants),
    };
    post_layout = d.device
                      .createPipelineLayout({.setLayoutCount = 1,
                                             .pSetLayouts = &post_set_layout,
                                             .pushConstantRangeCount = 1,
                                             .pPushConstantRanges = &range},
                                            nullptr, dl)
                      .value;
    const vk::PipelineVertexInputStateCreateInfo no_input{};
    bloom_down_across = CreatePipeline(GRR_COMPOSITE_VERT, GRR_BLOOM_ACROSS_FRAG, no_input,
                                       vk::PrimitiveTopology::eTriangleList, Pass::Bloom);
    bloom_down = CreatePipeline(GRR_COMPOSITE_VERT, GRR_BLOOM_DOWN_FRAG, no_input,
                                vk::PrimitiveTopology::eTriangleList, Pass::Bloom);
    bloom_down_once = CreatePipeline(GRR_COMPOSITE_VERT, GRR_BLOOM_DOWN_ONCE_FRAG, no_input,
                                     vk::PrimitiveTopology::eTriangleList, Pass::Bloom);
    bloom_blur = CreatePipeline(GRR_COMPOSITE_VERT, GRR_BLOOM_BLUR_FRAG, no_input,
                                vk::PrimitiveTopology::eTriangleList, Pass::Bloom);
    bloom_blur_twice = CreatePipeline(GRR_COMPOSITE_VERT, GRR_BLOOM_BLUR_TWICE_FRAG, no_input,
                                      vk::PrimitiveTopology::eTriangleList, Pass::Bloom);
    constexpr auto All = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                         vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
    const PipelineStates half_depth_states{
        .cull = vk::CullModeFlagBits::eNone, .depth_test = true, .depth_write = true};
    half_depths =
        CreatePipeline(GRR_COMPOSITE_VERT, GRR_HALF_DEPTH_FRAG, no_input,
                       vk::PrimitiveTopology::eTriangleList, Pass::HalfDepth, &half_depth_states);
    // The scene, its alpha too, by the share of it that shows through; then what its alpha loses.
    PipelineStates half_apply_states{
        .blend = {.blendEnable = VK_TRUE,
                  .srcColorBlendFactor = vk::BlendFactor::eOne,
                  .dstColorBlendFactor = vk::BlendFactor::eSrcAlpha,
                  .colorBlendOp = vk::BlendOp::eAdd,
                  .srcAlphaBlendFactor = vk::BlendFactor::eZero,
                  .dstAlphaBlendFactor = vk::BlendFactor::eSrcAlpha,
                  .alphaBlendOp = vk::BlendOp::eAdd,
                  .colorWriteMask = All},
        .cull = vk::CullModeFlagBits::eNone,
        .depth_test = false,
        .depth_write = false,
    };
    half_apply =
        CreatePipeline(GRR_COMPOSITE_VERT, GRR_HALF_APPLY_FRAG, no_input,
                       vk::PrimitiveTopology::eTriangleList, Pass::HalfApply, &half_apply_states);
    half_apply_states.blend.srcAlphaBlendFactor = vk::BlendFactor::eOne;
    half_apply_states.blend.dstAlphaBlendFactor = vk::BlendFactor::eOne;
    half_apply_states.blend.alphaBlendOp = vk::BlendOp::eReverseSubtract;
    half_apply_states.blend.colorWriteMask = vk::ColorComponentFlagBits::eA;
    half_ink_apply =
        CreatePipeline(GRR_COMPOSITE_VERT, GRR_HALF_INK_FRAG, no_input,
                       vk::PrimitiveTopology::eTriangleList, Pass::HalfApply, &half_apply_states);
    return bloom_down_across && bloom_down && bloom_down_once && bloom_blur && bloom_blur_twice &&
           half_depths && half_apply && half_ink_apply;
}

bool Thread::CreateComposite() {
    const auto& dl = d.dispatch;
    // The bloom's blurs read past their image, 0 there; the ink contours past the scene, its other
    // side.
    vk::SamplerCreateInfo sampler{
        .magFilter = vk::Filter::eNearest,
        .minFilter = vk::Filter::eNearest,
        .mipmapMode = vk::SamplerMipmapMode::eNearest,
        .addressModeU = vk::SamplerAddressMode::eClampToBorder,
        .addressModeV = vk::SamplerAddressMode::eClampToBorder,
        .addressModeW = vk::SamplerAddressMode::eClampToBorder,
        .borderColor = vk::BorderColor::eFloatTransparentBlack,
    };
    target_sampler = d.device.createSampler(sampler, nullptr, dl).value;
    sampler.magFilter = sampler.minFilter = vk::Filter::eLinear;
    blur_sampler = d.device.createSampler(sampler, nullptr, dl).value;
    // The game leaves this one of the ink contours repeating.
    sampler.addressModeU = sampler.addressModeV = vk::SamplerAddressMode::eRepeat;
    ink_sampler = d.device.createSampler(sampler, nullptr, dl).value;
    const auto image_binding = [](u32 binding) {
        return vk::DescriptorSetLayoutBinding{
            .binding = binding,
            .descriptorType = vk::DescriptorType::eCombinedImageSampler,
            .descriptorCount = 1,
            .stageFlags = vk::ShaderStageFlagBits::eFragment,
        };
    };
    const std::array bindings{
        image_binding(0),
        image_binding(1),
        image_binding(3),
    };
    composite_set_layout =
        d.device
            .createDescriptorSetLayout(
                {.bindingCount = static_cast<u32>(bindings.size()), .pBindings = bindings.data()},
                nullptr, dl)
            .value;
    const vk::DescriptorPoolSize size{vk::DescriptorType::eCombinedImageSampler, 3 * 2};
    composite_pool = d.device
                         .createDescriptorPool(
                             {.maxSets = 2, .poolSizeCount = 1, .pPoolSizes = &size}, nullptr, dl)
                         .value;
    if (!target_sampler || !blur_sampler || !ink_sampler || !composite_set_layout ||
        !composite_pool) {
        return false;
    }
    const std::array set_layouts{composite_set_layout, composite_set_layout};
    const auto [result, sets] = d.device.allocateDescriptorSets({.descriptorPool = composite_pool,
                                                                 .descriptorSetCount = 2,
                                                                 .pSetLayouts = set_layouts.data()},
                                                                dl);
    if (result != vk::Result::eSuccess) {
        return false;
    }
    scene_turns[0].composite_set = sets[0];
    scene_turns[1].composite_set = sets[1];
    const vk::PushConstantRange range{
        .stageFlags = vk::ShaderStageFlagBits::eFragment,
        .size = sizeof(CompositeConstants),
    };
    composite_layout = d.device
                           .createPipelineLayout({.setLayoutCount = 1,
                                                  .pSetLayouts = &composite_set_layout,
                                                  .pushConstantRangeCount = 1,
                                                  .pPushConstantRanges = &range},
                                                 nullptr, dl)
                           .value;
    // A triangle that covers the window, made by its vertex shader.
    const vk::PipelineVertexInputStateCreateInfo no_input{};
    const std::array<std::span<const u32>, 2> plain{GRR_COMPOSITE_FRAG, GRR_COMPOSITE_TALL_FRAG};
    const std::array<std::span<const u32>, 2> before_filter{GRR_COMPOSITE_POST_FRAG,
                                                            GRR_COMPOSITE_POST_TALL_FRAG};
    for (u32 tall = 0; tall < 2; tall++) {
        composite[tall] = CreatePipeline(GRR_COMPOSITE_VERT, plain[tall], no_input,
                                         vk::PrimitiveTopology::eTriangleList, Pass::Composite);
        composite_window[tall] =
            CreatePipeline(GRR_COMPOSITE_VERT, plain[tall], no_input,
                           vk::PrimitiveTopology::eTriangleList, Pass::WindowComposite);
        composite_post[tall] = CreatePipeline(GRR_COMPOSITE_VERT, before_filter[tall], no_input,
                                              vk::PrimitiveTopology::eTriangleList, Pass::Post);
        if (!composite[tall] || !composite_window[tall] || !composite_post[tall]) {
            return false;
        }
    }
    // Its rounding is NVIDIA's; another filter's would move single pixels.
    const std::span<const u32> filter = d.driver_id == vk::DriverId::eNvidiaProprietary
                                            ? std::span<const u32>{GRR_FXAA_QUAD_FRAG}
                                            : std::span<const u32>{GRR_FXAA_FRAG};
    anti_aliasing = CreatePipeline(GRR_COMPOSITE_VERT, filter, no_input,
                                   vk::PrimitiveTopology::eTriangleList, Pass::AntiAliasing);
    anti_aliasing_window = CreatePipeline(GRR_COMPOSITE_VERT, filter, no_input,
                                          vk::PrimitiveTopology::eTriangleList, Pass::Window);
    const std::array<std::span<const u32>, ScaleCount> scale_code{
        GRR_PRESENT_FRAG, GRR_SCALE_FRAG, GRR_UPSCALE_EASU_FRAG, GRR_UPSCALE_SHARPEN_FRAG};
    for (u32 i = 0; i < (Upscaler::Active() ? ScaleCount : ScaleEasu); i++) {
        for (u32 direct = 0; direct < 2; direct++) {
            scales[i][direct] = CreatePipeline(GRR_PICTURE_VERT, scale_code[i], no_input,
                                               vk::PrimitiveTopology::eTriangleList,
                                               direct != 0 ? Pass::Window : Pass::AntiAliasing);
            if (!scales[i][direct]) {
                return false;
            }
        }
    }
    if (hdr && !CreateGain()) {
        return false;
    }
    present = CreatePresent();
    const std::array post_layouts{post_set_layout, post_set_layout, post_set_layout,
                                  post_set_layout, post_set_layout, post_set_layout,
                                  post_set_layout};
    const auto [set_result, sets_post] = d.device.allocateDescriptorSets(
        {.descriptorPool = post_pool,
         .descriptorSetCount = static_cast<u32>(post_layouts.size()),
         .pSetLayouts = post_layouts.data()},
        dl);
    if (set_result != vk::Result::eSuccess) {
        return false;
    }
    anti_aliasing_set = sets_post[0];
    present_set = sets_post[1];
    scale_set = sets_post[2];
    gain_set = sets_post[3];
    upscaled_set = sets_post[4];
    generated_set = sets_post[5];
    unsharpened_set = sets_post[6];
    return anti_aliasing && anti_aliasing_window && present;
}

// The gain image's pass, pipeline and layout, and the layout of the HDR present that reads it: each
// reads a set more than its SDR kin.
bool Thread::CreateGain() {
    const auto layout_after = [&](vk::DescriptorSetLayout first, u32 constants) {
        const std::array sets{first, post_set_layout};
        const vk::PushConstantRange range{.stageFlags = vk::ShaderStageFlagBits::eFragment,
                                          .size = constants};
        return d.device
            .createPipelineLayout({.setLayoutCount = static_cast<u32>(sets.size()),
                                   .pSetLayouts = sets.data(),
                                   .pushConstantRangeCount = 1,
                                   .pPushConstantRanges = &range},
                                  nullptr, d.dispatch)
            .value;
    };
    gain_layout = layout_after(composite_set_layout, sizeof(CompositeConstants));
    present_hdr_layout = layout_after(post_set_layout, sizeof(PresentConstants));
    gain_pass = CreateTargetPass(vk::AttachmentLoadOp::eDontCare, SceneFormat);
    if (!gain_layout || !present_hdr_layout || !gain_pass) {
        return false;
    }
    const vk::PipelineVertexInputStateCreateInfo no_input{};
    gain_pipeline = CreatePipeline(GRR_COMPOSITE_VERT, GRR_GAIN_FRAG, no_input,
                                   vk::PrimitiveTopology::eTriangleList, Pass::Gain);
    if (FrameGeneration::Active()) {
        encode = CreatePipeline(GRR_PICTURE_VERT, GRR_PRESENT_HDR_FRAG, no_input,
                                vk::PrimitiveTopology::eTriangleList, Pass::Encoded);
    }
    return static_cast<bool>(gain_pipeline);
}

// The pipeline from the screen's target into the window as it is now, and with it the one that
// shows an HDR window the generated pictures.
vk::Pipeline Thread::CreatePresent() {
    const vk::PipelineVertexInputStateCreateInfo no_input{};
    if (window_hdr && FrameGeneration::Active()) {
        present_generated = CreatePipeline(GRR_PICTURE_VERT, GRR_PRESENT_FRAG, no_input,
                                           vk::PrimitiveTopology::eTriangleList, Pass::Generated);
    }
    return CreatePipeline(GRR_PICTURE_VERT,
                          window_hdr ? std::span<const u32>{GRR_PRESENT_HDR_FRAG}
                                     : std::span<const u32>{GRR_PRESENT_FRAG},
                          no_input, vk::PrimitiveTopology::eTriangleList, Pass::Present);
}

// The passes of the sky's target, one that draws over what it holds and one that clears it to
// black once, and the sky pass (FUN_006759f0): its set (the sky's target, filtered; the scene's
// depth and mask, by texel; the frame's constants), its layout and the pipelines of its three
// variants.
bool Thread::CreateSky() {
    const auto& dl = d.dispatch;
    sky_target_pass = CreateTargetPass(vk::AttachmentLoadOp::eLoad);
    sky_clear_pass = CreateTargetPass(vk::AttachmentLoadOp::eClear);
    const auto image_binding = [](u32 binding) {
        return vk::DescriptorSetLayoutBinding{
            .binding = binding,
            .descriptorType = vk::DescriptorType::eCombinedImageSampler,
            .descriptorCount = 1,
            .stageFlags = vk::ShaderStageFlagBits::eFragment,
        };
    };
    const std::array bindings{
        image_binding(0),
        image_binding(1),
        image_binding(2),
        vk::DescriptorSetLayoutBinding{
            .binding = 3,
            .descriptorType = vk::DescriptorType::eUniformBufferDynamic,
            .descriptorCount = 1,
            .stageFlags = vk::ShaderStageFlagBits::eFragment,
        },
    };
    sky_set_layout =
        d.device
            .createDescriptorSetLayout(
                {.bindingCount = static_cast<u32>(bindings.size()), .pBindings = bindings.data()},
                nullptr, dl)
            .value;
    const std::array sizes{
        vk::DescriptorPoolSize{vk::DescriptorType::eCombinedImageSampler, 3},
        vk::DescriptorPoolSize{vk::DescriptorType::eUniformBufferDynamic, 1},
    };
    sky_pool = d.device
                   .createDescriptorPool({.maxSets = 1,
                                          .poolSizeCount = static_cast<u32>(sizes.size()),
                                          .pPoolSizes = sizes.data()},
                                         nullptr, dl)
                   .value;
    if (!sky_target_pass || !sky_clear_pass || !sky_set_layout || !sky_pool) {
        return false;
    }
    const auto [result, sets] = d.device.allocateDescriptorSets(
        {.descriptorPool = sky_pool, .descriptorSetCount = 1, .pSetLayouts = &sky_set_layout}, dl);
    if (result != vk::Result::eSuccess) {
        return false;
    }
    sky_set = sets[0];
    const std::array sky_layouts{sky_set_layout, Ssao::SetLayout()};
    const vk::PushConstantRange apply_range = Ssao::PushRange();
    sky_layout = d.device
                     .createPipelineLayout(
                         {
                             .setLayoutCount = static_cast<u32>(sky_layouts.size()),
                             .pSetLayouts = sky_layouts.data(),
                             .pushConstantRangeCount = 1,
                             .pPushConstantRanges = &apply_range,
                         },
                         nullptr, dl)
                     .value;
    const vk::PipelineVertexInputStateCreateInfo no_input{};
    sky_behind = CreatePipeline(GRR_SKY_VERT, GRR_SKY_FRAG, no_input,
                                vk::PrimitiveTopology::eTriangleList, Pass::SkyBehind);
    // The far plane, where the depth is still what it was cleared to.
    const PipelineStates far_states{
        .blend = {.colorWriteMask =
                      vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                      vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA},
        .depth_test = true,
        .depth_write = false,
    };
    sky_far = CreatePipeline(GRR_COMPOSITE_VERT, GRR_SKY_FAR_FRAG, no_input,
                             vk::PrimitiveTopology::eTriangleList, Pass::SkyFar, &far_states);
    // Its colour and the scene's times its alpha, the scene's alpha kept.
    const PipelineStates occlusion_states{
        .blend =
            {
                .blendEnable = VK_TRUE,
                .srcColorBlendFactor = vk::BlendFactor::eOne,
                .dstColorBlendFactor = vk::BlendFactor::eSrcAlpha,
                .colorBlendOp = vk::BlendOp::eAdd,
                .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                                  vk::ColorComponentFlagBits::eB,
            },
    };
    sky_occlusion = {CreatePipeline(GRR_COMPOSITE_VERT, GRR_SKY_OCCLUSION_FRAG, no_input,
                                    vk::PrimitiveTopology::eTriangleList, Pass::SkyOcclusion,
                                    &occlusion_states),
                     CreatePipeline(GRR_COMPOSITE_VERT, GRR_SKY_HALF_OCCLUSION_FRAG, no_input,
                                    vk::PrimitiveTopology::eTriangleList, Pass::SkyOcclusion,
                                    &occlusion_states)};
    return sky_behind && sky_far && sky_occlusion[0] && sky_occlusion[1];
}

bool Thread::CreateShadows() {
    const auto& dl = d.dispatch;
    // Filling the far cascades takes a tenth of an integrated GPU's frame.
    SceneRing::far_cascades_kept =
        d.gpu.getProperties(dl).deviceType == vk::PhysicalDeviceType::eIntegratedGpu;
    constexpr vk::FormatFeatureFlags drawn_and_read =
        vk::FormatFeatureFlagBits::eDepthStencilAttachment |
        vk::FormatFeatureFlagBits::eSampledImageFilterLinear;
    if (!SceneRing::far_cascades_kept &&
        (d.gpu.getFormatProperties(FastDepthFormat, dl).optimalTilingFeatures & drawn_and_read) ==
            drawn_and_read) {
        shadow_formats[0] = FastDepthFormat;
    }
    vk::AttachmentDescription attachment{
        .samples = vk::SampleCountFlagBits::e1,
        .storeOp = vk::AttachmentStoreOp::eStore,
        .stencilLoadOp = vk::AttachmentLoadOp::eDontCare,
        .stencilStoreOp = vk::AttachmentStoreOp::eDontCare,
        .initialLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
        .finalLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
    };
    const vk::AttachmentReference reference{
        .attachment = 0,
        .layout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
    };
    const vk::SubpassDescription subpass{
        .pipelineBindPoint = vk::PipelineBindPoint::eGraphics,
        .pDepthStencilAttachment = &reference,
    };
    const vk::RenderPassCreateInfo info{
        .attachmentCount = 1,
        .pAttachments = &attachment,
        .subpassCount = 1,
        .pSubpasses = &subpass,
    };
    for (const bool half : {false, true}) {
        attachment.format = shadow_formats[half];
        attachment.loadOp = vk::AttachmentLoadOp::eClear;
        shadow_clear_passes[half] = d.device.createRenderPass(info, nullptr, dl).value;
        attachment.loadOp = vk::AttachmentLoadOp::eLoad;
        shadow_passes[half] = d.device.createRenderPass(info, nullptr, dl).value;
    }
    // The game's shadow sampler: four texels compared as less, their results mixed.
    shadow_sampler = d.device
                         .createSampler(
                             {
                                 .magFilter = vk::Filter::eLinear,
                                 .minFilter = vk::Filter::eLinear,
                                 .mipmapMode = vk::SamplerMipmapMode::eNearest,
                                 .addressModeU = vk::SamplerAddressMode::eClampToEdge,
                                 .addressModeV = vk::SamplerAddressMode::eClampToEdge,
                                 .addressModeW = vk::SamplerAddressMode::eClampToEdge,
                                 .compareEnable = VK_TRUE,
                                 .compareOp = vk::CompareOp::eLess,
                             },
                             nullptr, dl)
                         .value;
    const vk::ShaderStageFlags every_stage =
        vk::ShaderStageFlagBits::eFragment | vk::ShaderStageFlagBits::eVertex |
        (d.geometry_shaders ? vk::ShaderStageFlagBits::eGeometry : vk::ShaderStageFlagBits{});
    const std::array bindings{
        vk::DescriptorSetLayoutBinding{
            .binding = 0,
            .descriptorType = vk::DescriptorType::eUniformBufferDynamic,
            .descriptorCount = 1,
            .stageFlags = every_stage,
        },
        vk::DescriptorSetLayoutBinding{
            .binding = 1,
            .descriptorType = vk::DescriptorType::eCombinedImageSampler,
            .descriptorCount = 1,
            .stageFlags = vk::ShaderStageFlagBits::eFragment,
        },
        vk::DescriptorSetLayoutBinding{
            .binding = 2,
            .descriptorType = vk::DescriptorType::eStorageBufferDynamic,
            .descriptorCount = 1,
            .stageFlags = vk::ShaderStageFlagBits::eVertex,
        },
        // The enemies' vertex and geometry programs read their rows too.
        vk::DescriptorSetLayoutBinding{
            .binding = 3,
            .descriptorType = vk::DescriptorType::eStorageBufferDynamic,
            .descriptorCount = 1,
            .stageFlags = every_stage,
        },
        // The scene's mask, which the veins read after the scene pass (CreateTargets).
        vk::DescriptorSetLayoutBinding{
            .binding = 4,
            .descriptorType = vk::DescriptorType::eSampledImage,
            .descriptorCount = 1,
            .stageFlags = vk::ShaderStageFlagBits::eFragment,
        },
        // The scene's half-size copy, which the distortion items read.
        vk::DescriptorSetLayoutBinding{
            .binding = 5,
            .descriptorType = vk::DescriptorType::eSampledImage,
            .descriptorCount = 1,
            .stageFlags = vk::ShaderStageFlagBits::eFragment,
        },
        // The frame's draws, whose matrices the characters' geometry programs read.
        vk::DescriptorSetLayoutBinding{
            .binding = 6,
            .descriptorType = vk::DescriptorType::eStorageBufferDynamic,
            .descriptorCount = 1,
            .stageFlags = every_stage,
        },
        // The far cascades' shadow maps.
        vk::DescriptorSetLayoutBinding{
            .binding = 7,
            .descriptorType = vk::DescriptorType::eCombinedImageSampler,
            .descriptorCount = 2,
            .stageFlags = vk::ShaderStageFlagBits::eFragment,
        },
        // The sky's target, for the fog.
        vk::DescriptorSetLayoutBinding{
            .binding = 8,
            .descriptorType = vk::DescriptorType::eCombinedImageSampler,
            .descriptorCount = 1,
            .stageFlags = vk::ShaderStageFlagBits::eFragment,
        },
    };
    frame_set_layout =
        d.device
            .createDescriptorSetLayout(
                {.bindingCount = static_cast<u32>(bindings.size()), .pBindings = bindings.data()},
                nullptr, dl)
            .value;
    // The frame set and the stones' two.
    const std::array set_layouts{frame_set_layout, frame_set_layout, frame_set_layout};
    constexpr u32 Sets = static_cast<u32>(set_layouts.size());
    const std::array sizes{
        vk::DescriptorPoolSize{vk::DescriptorType::eUniformBufferDynamic, 1 * Sets},
        vk::DescriptorPoolSize{vk::DescriptorType::eCombinedImageSampler, 4 * Sets},
        vk::DescriptorPoolSize{vk::DescriptorType::eStorageBufferDynamic, 3 * Sets},
        vk::DescriptorPoolSize{vk::DescriptorType::eSampledImage, 2 * Sets},
    };
    frame_pool = d.device
                     .createDescriptorPool({.maxSets = Sets,
                                            .poolSizeCount = static_cast<u32>(sizes.size()),
                                            .pPoolSizes = sizes.data()},
                                           nullptr, dl)
                     .value;
    if (std::ranges::contains(shadow_passes, vk::RenderPass{}) ||
        std::ranges::contains(shadow_clear_passes, vk::RenderPass{}) || !shadow_sampler ||
        !frame_set_layout || !frame_pool) {
        return false;
    }
    const auto [result, sets] = d.device.allocateDescriptorSets({.descriptorPool = frame_pool,
                                                                 .descriptorSetCount = Sets,
                                                                 .pSetLayouts = set_layouts.data()},
                                                                dl);
    if (result != vk::Result::eSuccess) {
        return false;
    }
    frame_set = sets[0];
    scene_turns[0].stone_set = sets[1];
    scene_turns[1].stone_set = sets[2];
    return SizeShadows(ShadowSize);
}

// The shadow maps, sides texels a side, their framebuffers and the frame set's view of them, with
// the GPU idle. Where there is no room for more, they are as the game's.
bool Thread::SizeShadows(u32 sides) {
    const auto& dl = d.dispatch;
    d.device.destroyFramebuffer(std::exchange(shadow_clear_framebuffer, nullptr), nullptr, dl);
    for (u32 c = 0; c < Scene::MaxCascades; c++) {
        d.device.destroyFramebuffer(std::exchange(shadow_framebuffers[c], nullptr), nullptr, dl);
        d.device.destroyImageView(std::exchange(shadow_layers[c], nullptr), nullptr, dl);
    }
    const auto destroy = [this] {
        memory->Destroy(shadow_map);
        memory->Destroy(far_shadow_maps[0]);
        memory->Destroy(far_shadow_maps[1]);
    };
    destroy();
    shadow_layout_set = false;
    drawn_cascades = {};
    half_shadows = sides < ShadowSize;
    const vk::Format format = shadow_formats[half_shadows];
    const u32 most = d.gpu.getProperties(dl).limits.maxImageDimension2D;
    const bool apart = SceneRing::far_cascades_kept;
    const u32 layers = apart ? 2 : Scene::MaxCascades;
    for (const u32 size : {std::min(sides, most), ShadowSize}) {
        const auto image = [&](u32 count) {
            return memory->CreateImage(format, {size, size},
                                       vk::ImageUsageFlagBits::eDepthStencilAttachment |
                                           vk::ImageUsageFlagBits::eSampled,
                                       vk::ImageAspectFlagBits::eDepth, count);
        };
        shadow_map = image(layers);
        if (apart) {
            far_shadow_maps = {image(1), image(1)};
        }
        if (shadow_map.image &&
            (!apart || (far_shadow_maps[0].image && far_shadow_maps[1].image))) {
            break;
        }
        destroy();
    }
    shadow_sides = shadow_map.image ? sides : 0;
    if (!shadow_map.image) {
        return false;
    }
    for (u32 c = 0; c < Scene::MaxCascades; c++) {
        const bool own = c >= layers;
        shadow_layers[c] =
            d.device
                .createImageView(
                    {
                        .image = own ? far_shadow_maps[c - layers].image : shadow_map.image,
                        .viewType = vk::ImageViewType::e2D,
                        .format = format,
                        .subresourceRange = {vk::ImageAspectFlagBits::eDepth, 0, 1, own ? 0 : c, 1},
                    },
                    nullptr, dl)
                .value;
        shadow_framebuffers[c] = d.device
                                     .createFramebuffer(
                                         {
                                             .renderPass = shadow_passes[half_shadows],
                                             .attachmentCount = 1,
                                             .pAttachments = &shadow_layers[c],
                                             .width = shadow_map.extent.width,
                                             .height = shadow_map.extent.height,
                                             .layers = 1,
                                         },
                                         nullptr, dl)
                                     .value;
    }
    shadow_clear_framebuffer = d.device
                                   .createFramebuffer(
                                       {
                                           .renderPass = shadow_clear_passes[half_shadows],
                                           .attachmentCount = 1,
                                           .pAttachments = &shadow_map.view,
                                           .width = shadow_map.extent.width,
                                           .height = shadow_map.extent.height,
                                           .layers = layers,
                                       },
                                       nullptr, dl)
                                   .value;
    const auto info = [this](vk::ImageView view) {
        return vk::DescriptorImageInfo{shadow_sampler, view,
                                       vk::ImageLayout::eShaderReadOnlyOptimal};
    };
    const std::array infos{info(shadow_map.view), info(shadow_layers[2]), info(shadow_layers[3])};
    vk::WriteDescriptorSet first{
        .dstSet = frame_set,
        .dstBinding = 1,
        .descriptorCount = 1,
        .descriptorType = vk::DescriptorType::eCombinedImageSampler,
        .pImageInfo = &infos[0],
    };
    vk::WriteDescriptorSet others = first;
    others.dstBinding = 7;
    others.descriptorCount = 2;
    others.pImageInfo = &infos[1];
    d.device.updateDescriptorSets({first, others}, {}, dl);
    ShareFrameSet({1, 7});
    return true;
}

// Gives the stones' sets what the frame set has in these bindings.
void Thread::ShareFrameSet(std::initializer_list<u32> bindings) {
    for (const SceneTurn& turn : scene_turns) {
        for (const u32 binding : bindings) {
            const vk::CopyDescriptorSet copy{
                .srcSet = frame_set,
                .srcBinding = binding,
                .dstSet = turn.stone_set,
                .dstBinding = binding,
                .descriptorCount = binding == 7 ? 2u : 1u,
            };
            d.device.updateDescriptorSets({}, copy, d.dispatch);
        }
    }
}

// Points every set that reads the scene ring at it, with ranges its layout's rooms need.
void Thread::WriteRingDescriptors() {
    const vk::DescriptorBufferInfo frame_info{ring.buffer, 0, sizeof(Scene::FrameConstants)};
    const vk::DescriptorBufferInfo bones_info{ring.buffer, 0, ring_layout.size.bone_rows * 16ull};
    const vk::DescriptorBufferInfo pixel_info{ring.buffer, 0, ring_layout.size.pixel_rows * 16ull};
    // The shadow passes read the casters' draws through it.
    const vk::DescriptorBufferInfo draws_info{
        ring.buffer, 0,
        std::max(ring_layout.size.draws, ring_layout.size.casters) * sizeof(Scene::Draw)};
    const auto buffer = [](vk::DescriptorSet set, u32 binding, vk::DescriptorType type,
                           const vk::DescriptorBufferInfo& info) {
        return vk::WriteDescriptorSet{.dstSet = set,
                                      .dstBinding = binding,
                                      .descriptorCount = 1,
                                      .descriptorType = type,
                                      .pBufferInfo = &info};
    };
    using Type = vk::DescriptorType;
    const std::array writes{
        buffer(frame_set, 0, Type::eUniformBufferDynamic, frame_info),
        buffer(frame_set, 2, Type::eStorageBufferDynamic, bones_info),
        buffer(frame_set, 3, Type::eStorageBufferDynamic, pixel_info),
        buffer(frame_set, 6, Type::eStorageBufferDynamic, draws_info),
        buffer(sky_set, 3, Type::eUniformBufferDynamic, frame_info),
    };
    d.device.updateDescriptorSets(writes, {}, d.dispatch);
    ShareFrameSet({0, 2, 3, 6});
    Screen::Rebind(ring.buffer, ring_layout);
    Particles::Rebind(ring.buffer);
    if (!Casters::Resize(ring_layout)) {
        LOG_WARNING(Render_Vulkan, "GRRport: no room for the commands of the casters that show");
    }
    if (Motion::Wanted() && !Motion::Rebind(ring.buffer, ring_layout.size.bone_rows)) {
        LOG_WARNING(Render_Vulkan, "GRRport: no room for the last frame's bones");
    }
}

// The rooms the frames after header's need: each one it overflowed, or filled more than half of,
// doubled until it holds twice what the frame used.
Scene::Capacities Wanted(const Scene::Header& header) {
    Scene::Capacities c = header.layout.size;
    const auto grow = [](u32& room, u64 used, bool full) {
        if (full) {
            room *= 2;
        }
        while (used * 2 > room) {
            room *= 2;
        }
    };
    grow(c.draws, std::max(header.draws, header.commands), header.full & Scene::FullDraws);
    grow(c.casters, std::max(header.casters, std::ranges::max(header.cascade_commands)),
         header.full & Scene::FullCasters);
    grow(c.bone_rows, header.bone_rows, header.full & Scene::FullBones);
    grow(c.pixel_rows, header.pixel_rows, header.full & Scene::FullPixels);
    grow(c.screen_draws, header.screen_draws, header.full & Scene::FullScreenDraws);
    grow(c.screen_words, header.screen_words, header.full & Scene::FullScreenWords);
    return c;
}

// Where the CPU writes the scenes: with little device memory the GPU reads them from system memory.
Placement Thread::RingPlacement() const {
    return memory->IsSmall() ? Placement::Staging : Placement::Upload;
}

// When a frame needs more room than its slot's (wanted, Wanted): a ring with that room, which the
// draw thread takes up at its next frame. The GPU is drained first, so no frame reads the old ring
// again, and the sets that read the ring are pointed at the new one. Its slots stay 4 GB at most
// (dynamic offsets are 32 bits) and each room within the device's storage buffer range. False
// when it did not grow.
bool Thread::GrowRing(const Scene::Capacities& wanted) {
    if (old_ring.buffer && SceneRing::TakenUp()) {
        memory->Destroy(old_ring);
    }
    if (wanted == ring_layout.size || old_ring.buffer) {
        return false;
    }
    const Scene::Layout grown = Scene::MakeLayout(wanted);
    const u64 bytes = SceneRing::Slots * grown.bytes;
    Buffer bigger;
    if (bytes <= (1ull << 32) && wanted.bone_rows * 16ull <= max_storage_range &&
        wanted.pixel_rows * 16ull <= max_storage_range &&
        wanted.screen_words * 4ull <= max_storage_range) {
        bigger = memory->CreateBuffer(bytes, RingUsage, RingPlacement());
    }
    if (bigger.mapped == nullptr) {
        if (bigger.buffer) {
            memory->Destroy(bigger);
        }
        if (!ring_full_logged) {
            ring_full_logged = true;
            LOG_WARNING(Render_Vulkan, "GRRport: the scene ring cannot grow to {} MB", bytes >> 20);
        }
        return false;
    }
    const auto& dl = d.dispatch;
    if (only_in_window) {
        KeepPicture();
    }
    {
        const auto lock = d.LockQueue();
        (void)d.queue.waitIdle(dl);
    }
    for (Slot& slot : slots) {
        if (slot.scene != SceneRing::Slots) {
            SceneRing::Release(slot.scene);
            slot.scene = SceneRing::Slots;
        }
        completed = std::max(completed, slot.frame);
    }
    old_ring = ring;
    ring = bigger;
    ring_layout = grown;
    WriteRingDescriptors();
    SceneRing::Offer(ring.mapped, ring_layout);
    LOG_INFO(Render_Vulkan,
             "GRRport: the scene ring grew to {} MB: room for {} draws, {} caster draws, {} bone "
             "rows, {} material rows, {} 2D draws and {} 2D words a frame",
             ring.size >> 20, wanted.draws, wanted.casters, wanted.bone_rows, wanted.pixel_rows,
             wanted.screen_draws, wanted.screen_words);
    return true;
}

// The part of the window that shows a picture: all of it when their shapes are within a hundredth
// of each other, else the largest of the picture's shape, in the middle.
vk::Rect2D FitPicture(vk::Extent2D picture, vk::Extent2D window) {
    vk::Extent2D size = window;
    const u64 wide = u64{window.width} * picture.height;
    const u64 tall = u64{window.height} * picture.width;
    if (wide * 100 > tall * 101) {
        size.width = std::max(static_cast<u32>(tall / picture.height), 1u);
    } else if (tall * 100 > wide * 101) {
        size.height = std::max(static_cast<u32>(wide / picture.width), 1u);
    }
    return {{static_cast<s32>((window.width - size.width) / 2),
             static_cast<s32>((window.height - size.height) / 2)},
            size};
}

// The held frame at the picture's size, in place of the one of another size, with the GPU idle.
bool Thread::CreateHeldFrame() {
    const Image image =
        memory->CreateImage(PostFormat, picture.extent,
                            vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eSampled,
                            vk::ImageAspectFlagBits::eColor);
    if (!image.image) {
        return false;
    }
    memory->Destroy(held_frame);
    held_frame = image;
    held_frame_valid = false;
    Screen::SetHeldFrame(held_frame.view, held_frame.extent);
    return true;
}

// The scene's viewport: of negative height, which puts clip space's +y at the top, as the game's
// projection expects, and moved by the upscaler's jitter.
vk::Viewport Thread::SceneViewport() const {
    const Upscaler::Offset jitter = Upscaler::Jitter();
    return {
        .x = jitter.x,
        .y = static_cast<float>(scene_extent.height) + jitter.y,
        .width = static_cast<float>(scene_extent.width),
        .height = -static_cast<float>(scene_extent.height),
        .minDepth = 1.0f,
    };
}

// The scene's targets at the scene's size, the screen's at the picture's, their framebuffers, and
// the composite's view of them.
bool Thread::CreateTargets() {
    const vk::Extent2D extent = scene_extent;
    // Some GPUs' images and framebuffers end short of an 8K picture's width.
    const vk::PhysicalDeviceLimits limits = d.gpu.getProperties(d.dispatch).limits;
    if (std::max(extent.width, extent.height) >
        std::min({limits.maxImageDimension2D, limits.maxFramebufferWidth,
                  limits.maxFramebufferHeight})) {
        return false;
    }
    picture = FitPicture(output_extent, swapchain->Extent());
    // The sky pass reads the scene's depth.
    depth = memory->CreateImage(DepthFormat, extent,
                                vk::ImageUsageFlagBits::eDepthStencilAttachment |
                                    vk::ImageUsageFlagBits::eSampled,
                                vk::ImageAspectFlagBits::eDepth);
    const vk::ImageUsageFlags usage =
        vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled;
    for (SceneTurn& turn : scene_turns) {
        turn.colour =
            memory->CreateImage(SceneFormat, extent, usage | vk::ImageUsageFlagBits::eTransferSrc,
                                vk::ImageAspectFlagBits::eColor);
    }
    scene_copy = memory->CreateImage(
        SceneFormat, {std::max(extent.width / 2, 1u), std::max(extent.height / 2, 1u)},
        vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eSampled,
        vk::ImageAspectFlagBits::eColor);
    scene_copy_cleared = false;
    scene_copy_valid = false;
    scene_copy_waits = false;
    scene_mask = memory->CreateImage(MaskFormat, extent, usage, vk::ImageAspectFlagBits::eColor);
    sky_target = memory->CreateImage(BloomFormat, SkySize, usage, vk::ImageAspectFlagBits::eColor);
    if (!sky_target.image) {
        return false;
    }
    sky_cleared = false;
    sky_framebuffer = d.device
                          .createFramebuffer(
                              {
                                  .renderPass = sky_target_pass,
                                  .attachmentCount = 1,
                                  .pAttachments = &sky_target.view,
                                  .width = SkySize.width,
                                  .height = SkySize.height,
                                  .layers = 1,
                              },
                              nullptr, d.dispatch)
                          .value;
    // The bloom's targets: the blur's width, then its width and height.
    const vk::Extent2D quarter{std::max(Scene::BlurHeight * extent.width / extent.height, 1u),
                               Scene::BlurHeight};
    const vk::Extent2D across{quarter.width, extent.height};
    bloom_across = memory->CreateImage(BloomFormat, across, usage, vk::ImageAspectFlagBits::eColor);
    bloom = memory->CreateImage(BloomFormat, quarter, usage, vk::ImageAspectFlagBits::eColor);
    bloom_blurred =
        memory->CreateImage(BloomFormat, quarter, usage, vk::ImageAspectFlagBits::eColor);
    if (!depth.image || !scene_turns[0].colour.image || !scene_turns[1].colour.image ||
        !scene_copy.image || !scene_mask.image || !bloom_across.image || !bloom.image ||
        !bloom_blurred.image) {
        return false;
    }
    Exposure::SetSource(bloom.view);
    post_target = memory->CreateImage(PostFormat, extent, usage, vk::ImageAspectFlagBits::eColor);
    if (!post_target.image || !Cull::CreateTargets(extent, depth.view) ||
        !Ssao::CreateTargets(extent, depth.view, Ssao::Half()) ||
        !Dof::CreateTargets(extent, depth.view,
                            {scene_turns[0].colour.view, scene_turns[1].colour.view},
                            Cull::Farthest())) {
        return false;
    }
    post_framebuffer = d.device
                           .createFramebuffer(
                               {
                                   .renderPass = post_pass,
                                   .attachmentCount = 1,
                                   .pAttachments = &post_target.view,
                                   .width = extent.width,
                                   .height = extent.height,
                                   .layers = 1,
                               },
                               nullptr, d.dispatch)
                           .value;
    // Frame generation and the window read its sRGB bytes, not decoded.
    screen_target = memory->CreateImage(
        PostFormat, picture.extent, usage | vk::ImageUsageFlagBits::eTransferSrc,
        vk::ImageAspectFlagBits::eColor, 1, 1, vk::ImageCreateFlagBits::eMutableFormat);
    if (!screen_target.image || (!held_frame.image && !CreateHeldFrame()) ||
        !Screen::CreateMask(output_extent)) {
        return false;
    }
    screen_bytes = d.device
                       .createImageView(
                           {
                               .image = screen_target.image,
                               .viewType = vk::ImageViewType::e2D,
                               .format = vk::Format::eR8G8B8A8Unorm,
                               .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
                           },
                           nullptr, d.dispatch)
                       .value;
    vk::ImageView finished = screen_target.view;
    if (picture.extent != extent || Upscaler::Active()) {
        finished_target =
            memory->CreateImage(PostFormat, extent, usage, vk::ImageAspectFlagBits::eColor);
        if (!finished_target.image) {
            return false;
        }
        finished = finished_target.view;
    }
    if (Motion::Wanted() && !Motion::CreateTargets(extent, depth.view)) {
        return false;
    }
    if (Upscaler::Active()) {
        // When it cannot, it is off: the frame made at the render size is scaled as any other, and
        // the next one makes the targets again.
        Upscaler::Resize(extent, output_extent,
                         {
                             .colour = finished_target.image,
                             .colour_view = finished,
                             .depth = depth.image,
                             .depth_view = depth.view,
                             .motion = Motion::Target(),
                             .motion_view = Motion::TargetView(),
                         });
    }
    if (Upscaler::Active()) {
        for (const auto& [set, view] : {std::pair{upscaled_set, Upscaler::OutputView()},
                                        std::pair{unsharpened_set, Upscaler::UnsharpenedView()}}) {
            const vk::DescriptorImageInfo upscaled{
                .sampler = bloom_sampler,
                .imageView = view,
                .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
            };
            d.device.updateDescriptorSets(
                vk::WriteDescriptorSet{
                    .dstSet = set,
                    .dstBinding = 0,
                    .descriptorCount = 1,
                    .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                    .pImageInfo = &upscaled,
                },
                {}, d.dispatch);
        }
    }
    const auto framebuffer_for = [&](vk::RenderPass pass, vk::ImageView view, vk::Extent2D size) {
        return d.device
            .createFramebuffer(
                {
                    .renderPass = pass,
                    .attachmentCount = 1,
                    .pAttachments = &view,
                    .width = size.width,
                    .height = size.height,
                    .layers = 1,
                },
                nullptr, d.dispatch)
            .value;
    };
    finished_framebuffer = framebuffer_for(post_pass, finished, extent);
    screen_framebuffer = framebuffer_for(post_pass, screen_target.view, picture.extent);
    screen_load_framebuffer =
        framebuffer_for(Screen::LoadPass(), screen_target.view, picture.extent);
    const vk::DescriptorImageInfo post_info{
        .sampler = bloom_sampler,
        .imageView = post_target.view,
        .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
    };
    const vk::DescriptorImageInfo finished_info{
        .sampler = bloom_sampler,
        .imageView = finished,
        .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
    };
    const std::array post_writes{
        vk::WriteDescriptorSet{
            .dstSet = anti_aliasing_set,
            .dstBinding = 0,
            .descriptorCount = 1,
            .descriptorType = vk::DescriptorType::eCombinedImageSampler,
            .pImageInfo = &post_info,
        },
        vk::WriteDescriptorSet{
            .dstSet = scale_set,
            .dstBinding = 0,
            .descriptorCount = 1,
            .descriptorType = vk::DescriptorType::eCombinedImageSampler,
            .pImageInfo = &finished_info,
        },
    };
    d.device.updateDescriptorSets(post_writes, {}, d.dispatch);
    PointPresent();
    if (FrameGeneration::Active()) {
        FrameGeneration::Resize(extent, picture.extent, window_hdr, depth.image, depth.view,
                                Motion::Target(), Motion::TargetView());
    }
    // Null until FrameGeneration::Resize has made it.
    if (const vk::ImageView generated = FrameGeneration::GeneratedView()) {
        const vk::DescriptorImageInfo generated_info{
            .sampler = target_sampler,
            .imageView = generated,
            .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
        };
        d.device.updateDescriptorSets(
            vk::WriteDescriptorSet{
                .dstSet = generated_set,
                .dstBinding = 0,
                .descriptorCount = 1,
                .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                .pImageInfo = &generated_info,
            },
            {}, d.dispatch);
    }
    if (swapchain->Hdr()) {
        gain = memory->CreateImage(SceneFormat, extent, usage, vk::ImageAspectFlagBits::eColor);
        if (!gain.image) {
            return false;
        }
        gain_framebuffer = framebuffer_for(gain_pass, gain.view, extent);
        if (FrameGeneration::Active()) {
            encoded = memory->CreateImage(SceneFormat, picture.extent,
                                          usage | vk::ImageUsageFlagBits::eTransferSrc,
                                          vk::ImageAspectFlagBits::eColor);
            if (!encoded.image) {
                return false;
            }
            encoded_framebuffer = framebuffer_for(gain_pass, encoded.view, picture.extent);
        }
        // shortcut: one filtered read, so a scene over twice the window's size loses the smallest
        // highlights; read it as present.frag's SCALE does if that shows.
        const vk::DescriptorImageInfo gain_info{
            .sampler = bloom_sampler,
            .imageView = gain.view,
            .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
        };
        d.device.updateDescriptorSets(
            vk::WriteDescriptorSet{
                .dstSet = gain_set,
                .dstBinding = 0,
                .descriptorCount = 1,
                .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                .pImageInfo = &gain_info,
            },
            {}, d.dispatch);
    }
    const std::array<const Image*, 3> bloom_targets{&bloom_across, &bloom, &bloom_blurred};
    for (size_t i = 0; i < bloom_targets.size(); i++) {
        bloom_framebuffers[i] = d.device
                                    .createFramebuffer(
                                        {
                                            .renderPass = bloom_pass,
                                            .attachmentCount = 1,
                                            .pAttachments = &bloom_targets[i]->view,
                                            .width = bloom_targets[i]->extent.width,
                                            .height = bloom_targets[i]->extent.height,
                                            .layers = 1,
                                        },
                                        nullptr, d.dispatch)
                                    .value;
    }
    // The bloom's sources: the scene, then each target by texel, then the scene's other image.
    const std::array<const Image*, 5> sources{&scene_turns[0].colour, &bloom_across, &bloom,
                                              &bloom_blurred, &scene_turns[1].colour};
    std::array<vk::DescriptorImageInfo, 5> source_infos{};
    std::array<vk::WriteDescriptorSet, 5> source_writes{};
    for (size_t i = 0; i < sources.size(); i++) {
        source_infos[i] = {
            .sampler = i == 1 ? target_sampler : blur_sampler,
            .imageView = sources[i]->view,
            .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
        };
        source_writes[i] = {
            .dstSet = post_sets[i],
            .dstBinding = 0,
            .descriptorCount = 1,
            .descriptorType = vk::DescriptorType::eCombinedImageSampler,
            .pImageInfo = &source_infos[i],
        };
    }
    d.device.updateDescriptorSets(source_writes, {}, d.dispatch);
    const vk::DescriptorImageInfo mask_info{
        .imageView = scene_mask.view,
        .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
    };
    const vk::DescriptorImageInfo copy_info{
        .imageView = scene_copy.view,
        .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
    };
    const std::array frame_writes{
        vk::WriteDescriptorSet{.dstSet = frame_set,
                               .dstBinding = 4,
                               .descriptorCount = 1,
                               .descriptorType = vk::DescriptorType::eSampledImage,
                               .pImageInfo = &mask_info},
        vk::WriteDescriptorSet{.dstSet = frame_set,
                               .dstBinding = 5,
                               .descriptorCount = 1,
                               .descriptorType = vk::DescriptorType::eSampledImage,
                               .pImageInfo = &copy_info},
    };
    d.device.updateDescriptorSets(frame_writes, {}, d.dispatch);
    ShareFrameSet({4});
    Particles::BindCopy(scene_copy.view);
    depth_framebuffer = d.device
                            .createFramebuffer(
                                {
                                    .renderPass = depth_pass,
                                    .attachmentCount = 1,
                                    .pAttachments = &depth.view,
                                    .width = extent.width,
                                    .height = extent.height,
                                    .layers = 1,
                                },
                                nullptr, d.dispatch)
                            .value;
    for (SceneTurn& turn : scene_turns) {
        const auto framebuffer = [&](vk::RenderPass pass,
                                     std::initializer_list<vk::ImageView> views) {
            return d.device
                .createFramebuffer(
                    {
                        .renderPass = pass,
                        .attachmentCount = static_cast<u32>(views.size()),
                        .pAttachments = views.begin(),
                        .width = extent.width,
                        .height = extent.height,
                        .layers = 1,
                    },
                    nullptr, d.dispatch)
                .value;
        };
        turn.scene_framebuffer =
            framebuffer(render_passes[1][1], {turn.colour.view, scene_mask.view, depth.view});
        turn.shade_framebuffer = framebuffer(shade_pass, {turn.colour.view});
        turn.overlay_framebuffer = framebuffer(overlay_pass, {turn.colour.view, depth.view});
        if (!turn.scene_framebuffer || !turn.shade_framebuffer || !turn.overlay_framebuffer) {
            return false;
        }
        const vk::DescriptorImageInfo colour_info{
            .imageView = turn.colour.view,
            .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
        };
        d.device.updateDescriptorSets(
            vk::WriteDescriptorSet{.dstSet = turn.stone_set,
                                   .dstBinding = 5,
                                   .descriptorCount = 1,
                                   .descriptorType = vk::DescriptorType::eSampledImage,
                                   .pImageInfo = &colour_info},
            {}, d.dispatch);
    }
    const std::array late_views{finished, depth.view};
    late_framebuffer = d.device
                           .createFramebuffer(
                               {
                                   .renderPass = late_pass,
                                   .attachmentCount = static_cast<u32>(late_views.size()),
                                   .pAttachments = late_views.data(),
                                   .width = extent.width,
                                   .height = extent.height,
                                   .layers = 1,
                               },
                               nullptr, d.dispatch)
                           .value;
    const std::array sky_images{
        vk::DescriptorImageInfo{
            .sampler = bloom_sampler,
            .imageView = sky_target.view,
            .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
        },
        vk::DescriptorImageInfo{
            .sampler = target_sampler,
            .imageView = depth.view,
            .imageLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal,
        },
        vk::DescriptorImageInfo{
            .sampler = target_sampler,
            .imageView = scene_mask.view,
            .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
        },
    };
    const vk::WriteDescriptorSet sky_write{
        .dstSet = sky_set,
        .dstBinding = 0,
        .descriptorCount = static_cast<u32>(sky_images.size()),
        .descriptorType = vk::DescriptorType::eCombinedImageSampler,
        .pImageInfo = sky_images.data(),
    };
    vk::WriteDescriptorSet drawn_sky_write = sky_write;
    drawn_sky_write.dstSet = frame_set;
    drawn_sky_write.dstBinding = 8;
    drawn_sky_write.descriptorCount = 1;
    d.device.updateDescriptorSets({sky_write, drawn_sky_write}, {}, d.dispatch);
    ShareFrameSet({8});
    for (const SceneTurn& turn : scene_turns) {
        const std::array images{
            vk::DescriptorImageInfo{
                .sampler = ink_sampler,
                .imageView = turn.colour.view,
                .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
            },
            vk::DescriptorImageInfo{
                .sampler = target_sampler,
                .imageView = scene_mask.view,
                .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
            },
            vk::DescriptorImageInfo{
                .sampler = bloom_sampler,
                .imageView = bloom.view,
                .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
            },
        };
        const std::array writes{
            vk::WriteDescriptorSet{
                .dstSet = turn.composite_set,
                .dstBinding = 0,
                .descriptorCount = 1,
                .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                .pImageInfo = &images[0],
            },
            vk::WriteDescriptorSet{
                .dstSet = turn.composite_set,
                .dstBinding = 1,
                .descriptorCount = 1,
                .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                .pImageInfo = &images[1],
            },
            vk::WriteDescriptorSet{
                .dstSet = turn.composite_set,
                .dstBinding = 3,
                .descriptorCount = 1,
                .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                .pImageInfo = &images[2],
            },
        };
        d.device.updateDescriptorSets(writes, {}, d.dispatch);
    }
    return depth_framebuffer && sky_framebuffer;
}

bool Thread::Init() {
    start_step = "showing the window";
    SDL_Window* const window = Window::Show();
    start_step = "starting Vulkan and picking the GPU";
    if (window == nullptr || !Grr::CreateDevice(window, d)) {
        return false;
    }
    start_step = "setting up the renderer";
    const auto& dl = d.dispatch;
    memory = std::make_unique<Memory>(d);
    if (!memory->Create()) {
        LOG_ERROR(Render_Vulkan, "GRRport: no memory allocator for the renderer");
        return false;
    }
    CrashCatcher::Create(d, *memory);
    max_storage_range = d.gpu.getProperties(dl).limits.maxStorageBufferRange;
    ring = memory->CreateBuffer(SceneRing::Slots * ring_layout.bytes, RingUsage, RingPlacement());
    if (ring.mapped == nullptr) {
        LOG_ERROR(Render_Vulkan, "GRRport: no scene ring");
        return false;
    }
    if (d.driver_id == vk::DriverId::eIntelProprietaryWindows) {
        empty_draws =
            memory->CreateBuffer(IntelEmptyDraws * sizeof(Scene::DrawCommand),
                                 vk::BufferUsageFlagBits::eIndirectBuffer, Placement::Upload);
        if (empty_draws.mapped == nullptr) {
            LOG_ERROR(Render_Vulkan, "GRRport: no draws for Intel's queue");
            return false;
        }
        std::memset(empty_draws.mapped, 0, empty_draws.size);
    }
    slot_count = FramesInFlight();
    serial = std::getenv("GRRPORT_SERIAL") != nullptr;
    debug_lines = std::getenv("GRRPORT_DEBUG_LINES") != nullptr;
    const Settings::Display display = Settings::Get().display;
    const float paper_white = static_cast<float>(std::max(display.hdr_paper_white_nits, 1u));
    hdr = display.hdr;
    hdr_white = paper_white / 10000.0f;
    hdr_peak = std::max(static_cast<float>(display.hdr_peak_nits) / paper_white, 1.0f);
    if (!Meshes::Create(d, *memory, slot_count) || !Textures::Create(d, *memory, slot_count) ||
        !Screen::Create(d, *memory, hdr) || !Exposure::Create(d, *memory, slot_count) ||
        !CreateShadows()) {
        return false;
    }
    Upscaler::Start(d, *memory);
    scene_extent = Upscaler::RenderExtent(output_extent);
    FrameGeneration::Start(d, *memory);
    LowLatency::Start(d);
    swapchain = std::make_unique<Swapchain>(d, hdr);
    swapchain->SetTwoPresents(FrameGeneration::Active());
    // A minimised window has no size to create a swapchain with.
    while ((SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) != 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds{50});
    }
    const Window::Size size = Window::PixelSize();
    if (!swapchain->Create(size.width, size.height)) {
        LOG_ERROR(Render_Vulkan, "GRRport: no swapchain for the renderer's window");
        return false;
    }
    // Every pipeline is built before the first frame.
    start_step = "building the shaders";
    std::optional<Splash> splash{std::in_place, d, *memory, *swapchain};
    if (!CreateRenderPass() || !Cull::Create(d, *memory, slot_count) ||
        !Casters::Create(d, *memory, slot_count) ||
        (Motion::Wanted() && !Motion::Create(d, *memory, slot_count)) ||
        !Ssao::Create(d, *memory, shade_pass) || !Dof::Create(d, *memory, overlay_pass) ||
        !Particles::Create(d, overlay_pass, half_pass) ||
        !ImGuiRelay::Start(d, *memory, composite_pass, window_hdr ? hdr_white : 0.0f) ||
        !CreatePipelines() || !CreateTargets() ||
        (FrameGeneration::Active() && !FrameGeneration::MakePictures(*swapchain, slot_count))) {
        return false;
    }
    splash.reset();
    pool = d.device
               .createCommandPool({.flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer,
                                   .queueFamilyIndex = d.queue_family},
                                  nullptr, dl)
               .value;
    const vk::CommandBufferAllocateInfo info{
        .commandPool = pool,
        .level = vk::CommandBufferLevel::ePrimary,
        .commandBufferCount = slot_count,
    };
    const std::vector<vk::CommandBuffer> commands = d.device.allocateCommandBuffers(info, dl).value;
    for (u32 i = 0; i < slot_count; i++) {
        slots[i].cmd = commands[i];
        slots[i].done =
            d.device.createFence({.flags = vk::FenceCreateFlagBits::eSignaled}, nullptr, dl).value;
        slots[i].acquired = d.device.createSemaphore({}, nullptr, dl).value;
    }
    if (d.timestamp_period != 0.0) {
        const vk::QueryPoolCreateInfo query_info{
            .queryType = vk::QueryType::eTimestamp,
            .queryCount = SlotStamps * slot_count,
        };
        timestamps = d.device.createQueryPool(query_info, nullptr, dl).value;
    }
    if (!CreateDelay()) {
        return false;
    }
    Pipelines::SaveCache(d);
    WriteRingDescriptors();
    SceneRing::Offer(ring.mapped, ring_layout);
    const vk::Extent2D extent = swapchain->Extent();
    LOG_INFO(Render_Vulkan,
             "GRRport: renderer window {}x{}, {}; scene ring {} MB; {} frames in flight{}; GPU "
             "delay {} iterations a frame",
             extent.width, extent.height, vk::to_string(swapchain->Format()), ring.size >> 20,
             slot_count, serial ? ", the queue drained after each" : "", delay_iterations);
    return true;
}

// GRRPORT_GPU_DELAY_US=n: the spin's pipeline, and its iterations for n microseconds, from
// timestamps around a measured run, doubled until it lasts 2 ms. Off without timestamps.
bool Thread::CreateDelay() {
    const char* const value = std::getenv("GRRPORT_GPU_DELAY_US");
    if (value == nullptr) {
        return true;
    }
    const auto& dl = d.dispatch;
    const u32 microseconds =
        static_cast<u32>(std::clamp<long long>(std::atoll(value), 1, MaxDelayMicroseconds));
    if (!timestamps) {
        LOG_ERROR(Render_Vulkan, "GRRport: GRRPORT_GPU_DELAY_US needs timestamps; off");
        return true;
    }
    delay_sink =
        memory->CreateBuffer(256, vk::BufferUsageFlagBits::eStorageBuffer, Placement::Device);
    const vk::DescriptorSetLayoutBinding binding{
        .binding = 0,
        .descriptorType = vk::DescriptorType::eStorageBuffer,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eCompute,
    };
    delay_set_layout =
        d.device.createDescriptorSetLayout({.bindingCount = 1, .pBindings = &binding}, nullptr, dl)
            .value;
    const vk::DescriptorPoolSize size{vk::DescriptorType::eStorageBuffer, 1};
    delay_pool = d.device
                     .createDescriptorPool({.maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &size},
                                           nullptr, dl)
                     .value;
    if (!delay_sink.buffer || !delay_set_layout || !delay_pool) {
        return false;
    }
    delay_set = d.device
                    .allocateDescriptorSets({.descriptorPool = delay_pool,
                                             .descriptorSetCount = 1,
                                             .pSetLayouts = &delay_set_layout},
                                            dl)
                    .value[0];
    const vk::DescriptorBufferInfo sink_info{delay_sink.buffer, 0, VK_WHOLE_SIZE};
    const vk::WriteDescriptorSet write{
        .dstSet = delay_set,
        .dstBinding = 0,
        .descriptorCount = 1,
        .descriptorType = vk::DescriptorType::eStorageBuffer,
        .pBufferInfo = &sink_info,
    };
    d.device.updateDescriptorSets(write, {}, dl);
    const vk::PushConstantRange range{
        .stageFlags = vk::ShaderStageFlagBits::eCompute,
        .size = sizeof(u32),
    };
    delay_layout = d.device
                       .createPipelineLayout({.setLayoutCount = 1,
                                              .pSetLayouts = &delay_set_layout,
                                              .pushConstantRangeCount = 1,
                                              .pPushConstantRanges = &range},
                                             nullptr, dl)
                       .value;
    const vk::ShaderModule module = CreateModule(d, GRR_DELAY_COMP);
    const BuildNote note{module};
    delay = d.device
                .createComputePipeline({},
                                       {
                                           .stage =
                                               {
                                                   .stage = vk::ShaderStageFlagBits::eCompute,
                                                   .module = module,
                                                   .pName = "main",
                                               },
                                           .layout = delay_layout,
                                       },
                                       nullptr, dl)
                .value;
    d.device.destroyShaderModule(module, nullptr, dl);
    if (!delay) {
        LOG_ERROR(Render_Vulkan, "GRRport: no pipeline for GRRPORT_GPU_DELAY_US; modules {}",
                  BeingBuilt());
        return false;
    }
    const vk::CommandBuffer cmd = slots[0].cmd;
    const vk::Fence done = slots[0].done;
    for (u32 iterations = 1u << 12; iterations <= (1u << 30); iterations <<= 1) {
        (void)d.device.resetFences(done, dl);
        (void)cmd.begin({.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit}, dl);
        cmd.resetQueryPool(timestamps, 0, 2, dl);
        cmd.writeTimestamp(vk::PipelineStageFlagBits::eTopOfPipe, timestamps, 0, dl);
        RecordDelay(cmd, iterations);
        cmd.writeTimestamp(vk::PipelineStageFlagBits::eBottomOfPipe, timestamps, 1, dl);
        (void)cmd.end(dl);
        const vk::SubmitInfo submit{.commandBufferCount = 1, .pCommandBuffers = &cmd};
        if (d.queue.submit(submit, done, dl) != vk::Result::eSuccess ||
            d.device.waitForFences(done, true, UINT64_MAX, dl) != vk::Result::eSuccess) {
            return false;
        }
        // Without a valid time the doubling could reach a run past the GPU timeout: stay off.
        std::array<u64, 2> ticks{};
        if (d.device.getQueryPoolResults(timestamps, 0, 2, sizeof(ticks), ticks.data(), sizeof(u64),
                                         vk::QueryResultFlagBits::e64,
                                         dl) != vk::Result::eSuccess ||
            ticks[1] <= ticks[0]) {
            LOG_ERROR(Render_Vulkan, "GRRport: GRRPORT_GPU_DELAY_US got no valid time; off");
            return true;
        }
        const double spun = static_cast<double>(ticks[1] - ticks[0]) * d.timestamp_period * 1e-3;
        if (spun >= 2000.0 || iterations == (1u << 30)) {
            delay_iterations = static_cast<u32>(
                std::min(static_cast<double>(iterations) * microseconds / spun, 2147483647.0));
            break;
        }
    }
    return true;
}

// The spin of GRRPORT_GPU_DELAY_US, then every later command waits for it. Its result is written
// again by the next frame's spin.
void Thread::RecordDelay(vk::CommandBuffer cmd, u32 iterations) {
    const auto& dl = d.dispatch;
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, delay, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, delay_layout, 0, delay_set, {}, dl);
    cmd.pushConstants(delay_layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(iterations),
                      &iterations, dl);
    cmd.dispatch(1, 1, 1, dl);
    const vk::MemoryBarrier barrier{
        .srcAccessMask = vk::AccessFlagBits::eShaderWrite,
        .dstAccessMask = vk::AccessFlagBits::eShaderRead | vk::AccessFlagBits::eShaderWrite,
    };
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eComputeShader,
                        vk::PipelineStageFlagBits::eAllCommands, {}, barrier, {}, {}, dl);
}

void Thread::DestroyTargets() {
    for (vk::Framebuffer* const framebuffer : {&depth_framebuffer,
                                               &scene_turns[0].scene_framebuffer,
                                               &scene_turns[0].shade_framebuffer,
                                               &scene_turns[0].overlay_framebuffer,
                                               &scene_turns[1].scene_framebuffer,
                                               &scene_turns[1].shade_framebuffer,
                                               &scene_turns[1].overlay_framebuffer,
                                               &late_framebuffer,
                                               &sky_framebuffer,
                                               &post_framebuffer,
                                               &finished_framebuffer,
                                               &screen_framebuffer,
                                               &screen_load_framebuffer,
                                               &gain_framebuffer,
                                               &encoded_framebuffer,
                                               &bloom_framebuffers[0],
                                               &bloom_framebuffers[1],
                                               &bloom_framebuffers[2],
                                               &half_depth_framebuffer,
                                               &half_framebuffer}) {
        d.device.destroyFramebuffer(*framebuffer, nullptr, d.dispatch);
        *framebuffer = nullptr;
    }
    Cull::DestroyTargets();
    Motion::DestroyTargets();
    Ssao::DestroyTargets();
    Dof::DestroyTargets();
    memory->Destroy(depth);
    memory->Destroy(scene_turns[0].colour);
    memory->Destroy(scene_turns[1].colour);
    memory->Destroy(scene_copy);
    memory->Destroy(half_depth);
    memory->Destroy(half_colour);
    memory->Destroy(half_ink);
    memory->Destroy(scene_mask);
    memory->Destroy(sky_target);
    memory->Destroy(bloom_across);
    memory->Destroy(bloom);
    memory->Destroy(bloom_blurred);
    memory->Destroy(post_target);
    memory->Destroy(finished_target);
    d.device.destroyImageView(std::exchange(screen_bytes, nullptr), nullptr, d.dispatch);
    memory->Destroy(screen_target);
    memory->Destroy(gain);
    memory->Destroy(encoded);
    gain_valid = false;
    screen_drawn = false;
    only_in_window.reset();
}

// With the GPU idle, for a swapchain of another format: the pass into the window and what draws in
// it. Without them the next frame tries again.
bool Thread::RebuildWindow() {
    d.device.destroyPipeline(present, nullptr, d.dispatch);
    d.device.destroyPipeline(present_generated, nullptr, d.dispatch);
    present = present_generated = nullptr;
    d.device.destroyRenderPass(composite_pass, nullptr, d.dispatch);
    d.device.destroyRenderPass(windows_pass, nullptr, d.dispatch);
    if (!CreateWindowPass() || !ImGuiRelay::Resize(composite_pass, window_hdr ? hdr_white : 0.0f)) {
        return false;
    }
    present = CreatePresent();
    return static_cast<bool>(present);
}

// With the GPU idle: the pass into the window reads the picture decoded for an HDR window, else its
// bytes.
void Thread::PointPresent() {
    const vk::DescriptorImageInfo info{
        .sampler = target_sampler,
        .imageView = window_hdr ? screen_target.view : screen_bytes,
        .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
    };
    d.device.updateDescriptorSets(
        vk::WriteDescriptorSet{
            .dstSet = present_set,
            .dstBinding = 0,
            .descriptorCount = 1,
            .descriptorType = vk::DescriptorType::eCombinedImageSampler,
            .pImageInfo = &info,
        },
        {}, d.dispatch);
}

// Waits for the GPU, and first for the thread of the paced presents: no queue may be in use.
vk::Result Thread::WaitIdle() {
    FrameGeneration::WaitPresents();
    return d.device.waitIdle(d.dispatch);
}

// Makes the swapchain and the targets again for the window's size and the game's, or without the
// targets, to keep the picture they hold. False without a window to draw into, or without room for
// the targets, which the next frame tries again.
bool Thread::Recreate(bool keep_picture) {
    const Window::Size size = Window::PixelSize();
    if (size.width == 0 || size.height == 0) {
        return false;
    }
    if (const vk::Result idle = WaitIdle(); idle != vk::Result::eSuccess) {
        lost = idle == vk::Result::eErrorDeviceLost;
        return false;
    }
    for (std::vector<vk::Framebuffer>& made : framebuffers) {
        for (const vk::Framebuffer framebuffer : made) {
            d.device.destroyFramebuffer(framebuffer, nullptr, d.dispatch);
        }
        made.clear();
    }
    if (!keep_picture) {
        DestroyTargets();
    }
    if (!swapchain->Create(size.width, size.height)) {
        return false;
    }
    // The display's HDR was turned on or off, or the window moved to another one.
    const bool same = swapchain->Format() == window_format && swapchain->Hdr() == window_hdr;
    if ((!same || !present) && !RebuildWindow()) {
        return false;
    }
    if (FrameGeneration::Active() && !FrameGeneration::MakePictures(*swapchain, slot_count)) {
        DestroyTargets();
        swapchain->SetOutdated();
        return false;
    }
    if (keep_picture) {
        if (screen_target.image) {
            PointPresent();
        }
        picture = FitPicture(output_extent, swapchain->Extent());
        return true;
    }
    if (!CreateTargets()) {
        LOG_ERROR(Render_Vulkan, "GRRport: no room for the scene's images at {}x{}",
                  scene_extent.width, scene_extent.height);
        DestroyTargets();
        const u32 lines = std::min(game_extent.height, DefaultSceneExtent.height);
        output_extent = {std::max(lines * game_extent.width / game_extent.height, 1u), lines};
        scene_extent = Upscaler::RenderExtent(output_extent);
        if (!CreateTargets()) {
            DestroyTargets();
            return false;
        }
    }
    LOG_INFO(Render_Vulkan, "GRRport: the scene is drawn at {}x{} and shown at {}x{}",
             scene_extent.width, scene_extent.height, picture.extent.width, picture.extent.height);
    return true;
}

// The image's, or with frame generation the picture's, for composite_pass and windows_pass, or,
// direct, for Screen::WindowPass.
vk::Framebuffer Thread::Framebuffer(u32 image, bool direct) {
    std::vector<vk::Framebuffer>& made = framebuffers[direct];
    if (image >= made.size()) {
        made.resize(image + 1);
    }
    if (!made[image]) {
        const vk::ImageView view = direct                      ? swapchain->SrgbView(image)
                                   : FrameGeneration::Active() ? FrameGeneration::PictureView(image)
                                                               : swapchain->View(image);
        const vk::Extent2D extent = swapchain->Extent();
        made[image] = d.device
                          .createFramebuffer(
                              {
                                  .renderPass = direct ? Screen::WindowPass(true) : composite_pass,
                                  .attachmentCount = 1,
                                  .pAttachments = &view,
                                  .width = extent.width,
                                  .height = extent.height,
                                  .layers = 1,
                              },
                              nullptr, d.dispatch)
                          .value;
    }
    return made[image];
}

// The finished scene, as the frame's scaled and scaled_set say, over a picture of extent: the
// window's image itself, or without its framebuffer the screen's target.
void Thread::RecordScaled(vk::CommandBuffer cmd, vk::Extent2D extent, vk::Framebuffer window) {
    const FilterConstants constants{.sharpening = sharpening,
                                    .size = {extent.width, extent.height}};
    cmd.pushConstants(post_layout, vk::ShaderStageFlagBits::eFragment, 0, sizeof(constants),
                      &constants, d.dispatch);
    RecordFiltered(cmd, window ? Screen::WindowPass(true) : post_pass,
                   window ? window : screen_framebuffer, extent, scales[scaled][window ? 1 : 0],
                   scaled_set);
}

// Draws the last frame's picture, which the window's image alone holds, into the screen's target
// too: from the finished scene, or without a target for it what the composite makes it of, which
// stay until the next frame's, if it shows, and the 2D draws of its packet, whose slot is still
// held. Waits for the GPU, as the next frame may free what they read.
void Thread::KeepPicture() {
    const SceneRing::Packet packet = *std::exchange(only_in_window, std::nullopt);
    if (WaitIdle() != vk::Result::eSuccess) {
        return;
    }
    const vk::CommandBuffer cmd = slots[next_slot].cmd;
    (void)cmd.begin({.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit}, d.dispatch);
    const vk::Extent2D extent = screen_target.extent;
    const u32 cover = Screen::Cover(packet);
    if (cover == 0 && (packet.header->screen_only != 0 || ShowsNothing(*packet.header))) {
        RecordBlank(cmd);
    } else if (cover == 0 && !finished_target.image) {
        RecordComposite(cmd, packet);
    } else if (cover == 0) {
        RecordScaled(cmd, extent, {});
    }
    Screen::Record(cmd, packet, false, screen_load_framebuffer, extent, false, cover);
    (void)cmd.end(d.dispatch);
    const vk::SubmitInfo submit{.commandBufferCount = 1, .pCommandBuffers = &cmd};
    (void)d.queue.submit(submit, nullptr, d.dispatch);
    (void)d.queue.waitIdle(d.dispatch);
}

// The range if it lies in the frame's commands, else none.
Scene::CommandRange Within(const Scene::Header& header, Scene::CommandRange range) {
    return range.first + range.count <= header.commands ? range : Scene::CommandRange{};
}

// Binds what the mesh pipelines read: the textures and the frame's set, the vertices and the
// frame's draws, the indices, and the camera.
void Thread::BindMeshes(vk::CommandBuffer cmd, const SceneRing::Packet& packet,
                        const Constants& constants, vk::DescriptorSet set) {
    const auto& dl = d.dispatch;
    const Scene::Layout& where = packet.header->layout;
    const std::array sets{Textures::Set(), set ? set : frame_set};
    const std::array<u32, 4> frame_offsets{static_cast<u32>(packet.offset + where.frame),
                                           static_cast<u32>(packet.offset + where.bones),
                                           static_cast<u32>(packet.offset + where.pixels),
                                           static_cast<u32>(packet.offset + where.draws)};
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, layout, 0, sets, frame_offsets, dl);
    const std::array buffers{Meshes::VertexBuffer(), Meshes::VertexBuffer(),
                             Meshes::VertexBuffer()};
    const std::array<vk::DeviceSize, 3> offsets{0, Meshes::AttributesOffset(),
                                                Meshes::SurfacesOffset()};
    cmd.bindVertexBuffers(0, buffers, offsets, dl);
    cmd.bindIndexBuffer(Meshes::IndexBuffer(), 0, vk::IndexType::eUint16, dl);
    cmd.pushConstants(layout, vk::ShaderStageFlagBits::eVertex, 0, sizeof(constants), &constants,
                      dl);
}

void Thread::DrawCommands(vk::CommandBuffer cmd, const SceneRing::Packet& packet,
                          Scene::CommandRange range) {
    const std::vector<u32>& first_draws = SceneRing::ListsOf(packet.slot).first_draws;
    const u32 end = range.first + range.count;
    while (range.first != end) {
        const u32& first_draw = first_draws[range.first];
        range.count = 1;
        while (range.first + range.count != end &&
               first_draws[range.first + range.count] == first_draw) {
            range.count++;
        }
        if (range.count != 1) {
            MarkStep(cmd, Step::StandIns);
        }
        cmd.pushConstants(layout, command_stages, CommandOffset, sizeof(u32), &first_draw,
                          d.dispatch);
        DrawIndirect(cmd, packet.offset + packet.header->layout.commands, range);
        if (range.count != 1) {
            MarkStep(cmd, Step::Others);
        }
        range.first += range.count;
    }
}

// Whether the draws cut by their texture get their depth before the scene. Close to a tree its
// layers of leaves then shade the pixels in front alone; drawing small ones twice costs more than
// it saves. A mesh that bones move may show where its box does not, so the largest decides for all.
bool CutsFirst(const Scene::Header& header) {
    constexpr float LargeCut = 0.05f;
    return header.cut_cover > LargeCut;
}

// The queue's commands that no pipeline of their own draws.
void Thread::DrawMeshes(vk::CommandBuffer cmd, const SceneRing::Packet& packet,
                        Scene::CommandRange range) {
    const SceneRing::Lists& lists = SceneRing::ListsOf(packet.slot);
    const std::span<const Scene::Split> splits =
        split_set ? std::span<const Scene::Split>{lists.splits} : std::span<const Scene::Split>{};
    auto split = std::ranges::lower_bound(splits, range.first, {}, &Scene::Split::command);
    const u8 known = SceneRing::CullsBack | (CutsFirst(*packet.header) ? SceneRing::DepthFirst : 0);
    const u32 end = range.first + range.count;
    while (range.first != end) {
        const auto first = split;
        while (range.first != end && split != splits.end() && split->command == range.first) {
            ++split;
            range.first++;
        }
        if (split != first) {
            DrawSplits(cmd, lists.first_draws, {first, split});
            continue;
        }
        const u8 state = lists.states[range.first] & known;
        const u32 stop = split != splits.end() ? std::min(end, split->command) : end;
        range.count = 1;
        while (range.first + range.count != stop &&
               (lists.states[range.first + range.count] & known) == state) {
            range.count++;
        }
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, meshes[state], d.dispatch);
        DrawCommands(cmd, packet, range);
        range.first += range.count;
    }
}

// The characters' contour shells.
void Thread::DrawContours(vk::CommandBuffer cmd, const SceneRing::Packet& packet,
                          Scene::CommandRange range) {
    const auto& dl = d.dispatch;
    const SceneRing::Lists& lists = SceneRing::ListsOf(packet.slot);
    auto shell = std::ranges::lower_bound(lists.shells, range.first, {}, &Scene::Shell::command);
    vk::Pipeline bound;
    for (u32 i = range.first; i != range.first + range.count; i++) {
        const bool shaded = shaded_contours && shell != lists.shells.end() && shell->command == i;
        const vk::Pipeline pipeline =
            shaded ? shaded_contours : split_contours[(lists.states[i] & SceneRing::Cuts) != 0];
        if (std::exchange(bound, pipeline) != pipeline) {
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline, dl);
        }
        if (!shaded) {
            DrawStaged(cmd, packet, {i, 1});
            continue;
        }
        const ShellConstants constants{lists.first_draws[i], shell->colour};
        cmd.pushConstants(layout, command_stages, CommandOffset, sizeof(constants), &constants, dl);
        if (d.vertex_splits) {
            DrawStaged(cmd, packet, {i, 1});
        } else {
            DrawIndirect(cmd, packet.offset + packet.header->layout.commands, {i, 1});
        }
        ++shell;
    }
}

// The draws of commands in a row that split.vert splits. They leave the meshes' indices bound.
void Thread::DrawSplits(vk::CommandBuffer cmd, const std::vector<u32>& first_draws,
                        std::span<const Scene::Split> splits) {
    const auto& dl = d.dispatch;
    MarkStep(cmd, Step::Characters);
    vk::Pipeline bound;
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, split_layout, 2, split_set, {}, dl);
    bool shared = true;
    for (const Scene::Split& split : splits) {
        const vk::Pipeline its = split.toon ? split_toon : split_meshes;
        if (std::exchange(bound, its) != its) {
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, its, dl);
        }
        if (shared != (split.first_split != 0)) {
            shared = !shared;
            if (shared) {
                cmd.bindIndexBuffer(Meshes::IndexBuffer(), 0, vk::IndexType::eUint16, dl);
            } else {
                cmd.bindIndexBuffer(split_indices.buffer, 0, vk::IndexType::eUint32, dl);
            }
        }
        DrawSplit(cmd, split, first_draws[split.command]);
    }
    cmd.bindIndexBuffer(Meshes::IndexBuffer(), 0, vk::IndexType::eUint16, dl);
    MarkStep(cmd, Step::Others);
}

void Thread::DrawSplit(vk::CommandBuffer cmd, const Scene::Split& split, const u32& first_draw) {
    const auto& dl = d.dispatch;
    const SplitConstants constants{
        .first_index = split.first_index,
        .first_vertex = split.vertex_offset,
        .surfaces = static_cast<u32>(Meshes::SurfacesOffset() / sizeof(u32)),
    };
    cmd.pushConstants(split_layout, vk::ShaderStageFlagBits::eVertex, sizeof(Constants),
                      sizeof(constants), &constants, dl);
    cmd.pushConstants(split_layout, command_stages, CommandOffset, sizeof(u32), &first_draw, dl);
    cmd.drawIndexed(split.index_count / 3 * static_cast<u32>(Scene::SplitPattern.size()), 1,
                    split.first_split, 0, first_draw, dl);
}

// DrawCommands for a pipeline with a geometry stage, or with Device::vertex_splits for one whose
// vertex program does that stage's work (split_shell.vert, split_enemy.vert, split.vert).
void Thread::DrawStaged(vk::CommandBuffer cmd, const SceneRing::Packet& packet,
                        Scene::CommandRange range) {
    if (!d.vertex_splits) {
        DrawCommands(cmd, packet, range);
        return;
    }
    const auto& dl = d.dispatch;
    const SceneRing::Lists& lists = SceneRing::ListsOf(packet.slot);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, split_layout, 2, split_set, {}, dl);
    cmd.bindIndexBuffer(split_indices.buffer, 0, vk::IndexType::eUint32, dl);
    auto split = std::ranges::lower_bound(lists.staged, range.first, {}, &Scene::Split::command);
    for (u32 i = range.first; i != range.first + range.count; i++) {
        DrawSplit(cmd, *split++, lists.first_draws[i]);
    }
    cmd.bindIndexBuffer(Meshes::IndexBuffer(), 0, vk::IndexType::eUint16, dl);
}

void Thread::DrawIndirect(vk::CommandBuffer cmd, u64 commands, Scene::CommandRange range,
                          vk::Buffer buffer) {
    buffer = buffer ? buffer : ring.buffer;
    const auto draw = [&](vk::Buffer from, u64 offset, u32 count) {
        cmd.drawIndexedIndirect(from, offset, count, sizeof(Scene::DrawCommand), d.dispatch);
    };
    u64 offset = commands + range.first * sizeof(Scene::DrawCommand);
    if (!empty_draws.buffer) {
        if (range.count != 0) {
            draw(buffer, offset, range.count);
        }
        return;
    }
    while (range.count != 0) {
        u32 count = std::min(range.count, IntelQueueSafe);
        if (queued_draws + count > IntelQueueSafe && queued_draws + count < IntelQueueLimit) {
            count = IntelQueueSafe - queued_draws;
        }
        if (count == 0) {
            // The driver empties the full queue before draws of no indices that reach its limit.
            draw(empty_draws.buffer, 0, IntelEmptyDraws);
            queued_draws = IntelEmptyDraws;
            continue;
        }
        draw(buffer, offset, count);
        queued_draws = queued_draws + count < IntelQueueLimit ? queued_draws + count : count;
        offset += u64{count} * sizeof(Scene::DrawCommand);
        range.count -= count;
    }
}

// The sky (category 0x27) over its own target, without depth, in the order of the queue, as the
// bloom pass draws it (FUN_00670e20) for the next frame, whose camera the items already have; a
// frame without sky items keeps the sky drawn last.
void Thread::RecordSkyTarget(vk::CommandBuffer cmd, const SceneRing::Packet& packet,
                             const Constants& constants) {
    const auto& dl = d.dispatch;
    const Scene::Header& header = *packet.header;
    const Scene::CommandRange sky = Within(header, header.sky);
    if (sky_cleared && sky.count == 0) {
        return;
    }
    const vk::ClearValue clear{vk::ClearColorValue{std::array<float, 4>{}}};
    cmd.beginRenderPass(
        {
            .renderPass = sky_cleared ? sky_target_pass : sky_clear_pass,
            .framebuffer = sky_framebuffer,
            .renderArea = {.extent = SkySize},
            .clearValueCount = 1,
            .pClearValues = &clear,
        },
        vk::SubpassContents::eInline, dl);
    sky_cleared = true;
    if (sky.count != 0) {
        const vk::Viewport viewport{
            .y = static_cast<float>(SkySize.height),
            .width = static_cast<float>(SkySize.width),
            .height = -static_cast<float>(SkySize.height),
            .minDepth = 1.0f,
        };
        cmd.setViewport(0, viewport, dl);
        cmd.setScissor(0, vk::Rect2D{.extent = SkySize}, dl);
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, sky_meshes, dl);
        BindMeshes(cmd, packet, constants);
        DrawCommands(cmd, packet, sky);
    }
    cmd.endRenderPass(dl);
}

// A full-screen draw of the sky pass.
void Thread::DrawSky(vk::CommandBuffer cmd, const SceneRing::Packet& packet,
                     vk::Pipeline pipeline) {
    const auto& dl = d.dispatch;
    const u32 frame_offset = static_cast<u32>(packet.offset + packet.header->layout.frame);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, sky_layout, 0, sky_set, frame_offset,
                           dl);
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline, dl);
    cmd.draw(3, 1, 0, 0, dl);
}

// Whether a shader reads the depth of the scene's solid draws before its other ones.
bool ReadsDepthBefore(const Scene::Header& header) {
    return Cull::Runs(header) || Casters::Runs(header);
}

// Whether a pass reads the scene's depth after its opaque draws and before the effects over it.
bool ReadsDepthBetween(const Scene::Header& header) {
    return Ssao::Runs(header) || header.dof != 0;
}

// Over the scene after its opaque draws, which took the fog of the sky pass (FUN_006759f0), as
// FUN_00428de0 goes on: the ambient occlusion; the gravity stones (FUN_006747f0), with their fog;
// without fog, the sky behind the scene's depth; then the clouds (FUN_006769c0), and the effect
// lists after the clouds, the transparents and the distortion, each run of effects of one state
// with its pipeline.
void Thread::RecordOverlay(vk::CommandBuffer cmd, const SceneRing::Packet& packet,
                           const Constants& constants) {
    const auto& dl = d.dispatch;
    const Scene::Header& header = *packet.header;
    const vk::Extent2D extent = scene_extent;
    const vk::Viewport viewport = SceneViewport();
    const bool sky = (header.sky_pass & Scene::SkyPass) != 0;
    const bool fog = header.sky_pass == (Scene::SkyPass | Scene::SkyFog);
    const auto begin = [&](vk::RenderPass pass, vk::Framebuffer framebuffer) {
        cmd.beginRenderPass(
            {
                .renderPass = pass,
                .framebuffer = framebuffer,
                .renderArea = {.extent = extent},
            },
            vk::SubpassContents::eInline, dl);
        cmd.setViewport(0, viewport, dl);
        cmd.setScissor(0, vk::Rect2D{.extent = extent}, dl);
    };
    const Scene::CommandRange stone_commands = Within(header, header.stones);
    // None after a frame that made no copy of the scene, as the game.
    const bool stones_shown = stone_commands.count != 0 && scene_copy_valid;
    if (Ssao::Runs(header)) {
        MarkStep(cmd, Step::OcclusionBlend);
        begin(shade_pass, scene_turns[scene_turn].shade_framebuffer);
        if (fog) {
            Ssao::BindApply(cmd, header, sky_layout);
            DrawSky(cmd, packet, sky_occlusion[Ssao::Half()]);
        } else {
            Ssao::RecordApply(cmd, header);
        }
        cmd.endRenderPass(dl);
    }
    const bool dof = header.dof != 0;
    MarkStep(cmd, Step::Clouds);
    begin(dof                         ? overlay_first_pass
          : ReadsDepthBetween(header) ? overlay_pass
                                      : kept_overlay_pass,
          scene_turns[scene_turn].overlay_framebuffer);
    if (stones_shown) {
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, stones, dl);
        BindMeshes(cmd, packet, constants, stones_read);
        DrawCommands(cmd, packet, stone_commands);
    }
    // Half the size takes three passes more and a blend over the whole scene, which cost more than
    // a few effects at the full one. From one measure to the other, so that it does not flicker.
    takes_half = header.half_effects != 0 &&
                 header.effect_screens > (takes_half ? HalfScreensEnd : HalfScreens);
    // Whether the pass that is open leaves the depth to be read; whether the half target is the
    // one drawn into, whether something there covers the ink contours' source, how often it was,
    // and whether its depth is the scene's.
    bool leaves_depth_read = dof;
    bool at_half = false;
    bool half_inked = false;
    u32 half_times = 0;
    bool half_depth_made = false;
    const auto depth_from = [&](vk::ImageLayout from, vk::ImageLayout to) {
        constexpr vk::PipelineStageFlags stages = vk::PipelineStageFlagBits::eFragmentShader |
                                                  vk::PipelineStageFlagBits::eEarlyFragmentTests |
                                                  vk::PipelineStageFlagBits::eLateFragmentTests;
        const vk::ImageMemoryBarrier barrier{
            .srcAccessMask = vk::AccessFlagBits::eDepthStencilAttachmentWrite,
            .dstAccessMask = vk::AccessFlagBits::eShaderRead |
                             vk::AccessFlagBits::eDepthStencilAttachmentRead |
                             vk::AccessFlagBits::eDepthStencilAttachmentWrite,
            .oldLayout = from,
            .newLayout = to,
            .image = depth.image,
            .subresourceRange = {vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1},
        };
        cmd.pipelineBarrier(stages, stages, {}, {}, {}, barrier, dl);
    };
    constexpr auto depth_read = vk::ImageLayout::eDepthStencilReadOnlyOptimal;
    constexpr auto depth_drawn = vk::ImageLayout::eDepthStencilAttachmentOptimal;
    // Goes on at half the scene's size, if it can.
    const auto to_half = [&] {
        if (at_half) {
            return true;
        }
        if (!takes_half || half_times == MaxHalfTimes || !CreateHalfTargets()) {
            return false;
        }
        at_half = true;
        half_inked = false;
        half_times++;
        cmd.endRenderPass(dl);
        if (!half_depth_made) {
            half_depth_made = true;
            MarkStep(cmd, Step::HalfDepth);
            if (!std::exchange(leaves_depth_read, true)) {
                depth_from(depth_drawn, depth_read);
            }
            RecordFiltered(cmd, half_depth_pass, half_depth_framebuffer, half_extent, half_depths,
                           half_sets[0]);
        }
        if (std::exchange(leaves_depth_read, false)) {
            depth_from(depth_read, depth_drawn);
        }
        MarkStep(cmd, Step::HalfEffects);
        const std::array clear{
            vk::ClearValue{vk::ClearColorValue{std::array{0.0f, 0.0f, 0.0f, 1.0f}}},
            vk::ClearValue{},
            vk::ClearValue{vk::ClearColorValue{std::array{0.0f, 0.0f, 0.0f, 1.0f}}},
        };
        cmd.beginRenderPass(
            {
                .renderPass = half_pass,
                .framebuffer = half_framebuffer,
                .renderArea = {.extent = half_extent},
                .clearValueCount = static_cast<u32>(clear.size()),
                .pClearValues = clear.data(),
            },
            vk::SubpassContents::eInline, dl);
        cmd.setViewport(0,
                        vk::Viewport{viewport.x * 0.5f, viewport.y * 0.5f, viewport.width * 0.5f,
                                     viewport.height * 0.5f, viewport.minDepth, viewport.maxDepth},
                        dl);
        cmd.setScissor(0, vk::Rect2D{.extent = half_extent}, dl);
        BindMeshes(cmd, packet, constants);
        return true;
    };
    // Blends what drew at half the scene's size over it and goes on there.
    const auto to_full = [&] {
        if (!std::exchange(at_half, false)) {
            return;
        }
        cmd.endRenderPass(dl);
        MarkStep(cmd, Step::HalfBlend);
        begin(overlay_resume_pass, scene_turns[scene_turn].overlay_framebuffer);
        cmd.setViewport(0,
                        vk::Viewport{.width = static_cast<float>(extent.width),
                                     .height = static_cast<float>(extent.height),
                                     .maxDepth = 1.0f},
                        dl);
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, half_apply, dl);
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, post_layout, 0, half_sets[1], {},
                               dl);
        cmd.draw(3, 1, 0, 0, dl);
        if (half_inked && (header.composite & Scene::CompositeContour) != 0) {
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, half_ink_apply, dl);
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, post_layout, 0, half_sets[2],
                                   {}, dl);
            cmd.draw(3, 1, 0, 0, dl);
        }
        MarkStep(cmd, Step::Effects);
        cmd.setViewport(0, viewport, dl);
        BindMeshes(cmd, packet, constants);
    };
    if (sky && !fog) {
        DrawSky(cmd, packet, sky_behind);
    }
    const Scene::CommandRange cloud_commands = Within(header, header.clouds);
    if (cloud_commands.count != 0) {
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, clouds, dl);
        BindMeshes(cmd, packet, constants);
        DrawCommands(cmd, packet, cloud_commands);
    }
    const bool effect_draws = header.commands > header.queue_commands || header.veins.count != 0 ||
                              header.enemy_veins.count != 0 || header.blended.count != 0 ||
                              header.glasses.count != 0;
    const auto distort = [&](u32 part) {
        for (u32 mode = 0; mode < Scene::EffectDepthModes; mode++) {
            const Scene::CommandRange range = Within(header, header.distortions[part][mode]);
            if (range.count != 0) {
                half_depth_made = half_depth_made && !WritesDepth(mode);
                cmd.bindPipeline(vk::PipelineBindPoint::eGraphics,
                                 distortions[EffectPipeline(mode)], dl);
                DrawCommands(cmd, packet, range);
            }
        }
    };
    MarkStep(cmd, Step::Effects);
    if (effect_draws) {
        BindMeshes(cmd, packet, constants);
    }
    for (u32 l = 0; l < Scene::LateEffects; l++) {
        // The particles after the effects drawn after the transparents (FUN_00428de0's order).
        if (l == 2 && header.particle_draws != 0) {
            const bool half = Particles::FitHalf(packet) && to_half();
            if (!half) {
                to_full();
            }
            half_inked = true;
            Particles::Record(cmd, packet, Scene::ParticlePlain, half);
            if (header.effects[l].count != 0) {
                BindMeshes(cmd, packet, constants);
            }
        }
        // The distortion after the particles: the first items and particles with the frame
        // before's copy of the scene, when it made one; then the scene copied, the others with
        // this frame's. A frame that needs none makes no copy.
        if (l == 2) {
            // For the next frame it is left to that one, whose stones and first items can read this
            // scene itself: nothing draws over it after them.
            // shortcut: not from a scene of odd size, whose copy's texels are no means of four.
            scene_copy_waits = header.scene_copy != 0 && header.reads_copy == 0 &&
                               header.effects[l].count == 0 &&
                               (extent.width | extent.height) % 2 == 0;
            if (scene_copy_valid && header.distorts != 0) {
                to_full();
                BindMeshes(cmd, packet, constants, stones_read);
                for (u32 i = 0; i < header.first_distortion_draws; i++) {
                    distort(0);
                }
                Particles::Record(cmd, packet, Scene::ParticleDistortionBefore);
                BindMeshes(cmd, packet, constants);
            }
            if (header.scene_copy != 0 && !scene_copy_waits) {
                to_full();
                cmd.endRenderPass(dl);
                CopyScene(cmd);
                begin(overlay_resume_pass, scene_turns[scene_turn].overlay_framebuffer);
                BindMeshes(cmd, packet, constants);
                distort(1);
                distort(2);
                Particles::Record(cmd, packet, Scene::ParticleDistortion);
                BindMeshes(cmd, packet, constants);
            }
            scene_copy_valid = header.scene_copy != 0;
        }
        // The depth of field after the effects drawn after the clouds (FUN_00428de0's order).
        if (l == 1 && dof) {
            to_full();
            cmd.endRenderPass(dl);
            if (!std::exchange(leaves_depth_read, false)) {
                depth_from(depth_drawn, depth_read);
            }
            Dof::Record(cmd, header, Cull::FarthestWritten(), scene_turn);
            begin(overlay_second_pass, scene_turns[scene_turn].overlay_framebuffer);
            Dof::RecordApply(cmd, header);
            cmd.setViewport(0, viewport, dl);
            if (effect_draws) {
                BindMeshes(cmd, packet, constants);
            }
        }
        if (l == 1 && (header.blended.count != 0 || header.glasses.count != 0 ||
                       header.veins.count != 0 || header.enemy_veins.count != 0)) {
            to_full();
        }
        // The blended background items, the transparents' first draws.
        if (l == 1 && header.blended.count != 0) {
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, blended, dl);
            DrawCommands(cmd, packet, Within(header, header.blended));
        }
        if (l == 1 && header.glasses.count != 0) {
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, glasses, dl);
            DrawCommands(cmd, packet, Within(header, header.glasses));
        }
        // Kat's veins, which the transparents draw before the list after them.
        if (l == 1 && header.veins.count != 0) {
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics,
                             effects[EffectPipeline(Scene::VeinEffectState)], dl);
            DrawCommands(cmd, packet, Within(header, header.veins));
        }
        // The enemies' veins after hers, culled as hers when hers drew (FUN_00456540's culling).
        if (l == 1 && header.enemy_veins.count != 0) {
            cmd.bindPipeline(
                vk::PipelineBindPoint::eGraphics,
                effects[EffectPipeline(header.veins.count != 0 ? Scene::VeinEffectState
                                                               : Scene::EnemyVeinEffectState)],
                dl);
            DrawCommands(cmd, packet, Within(header, header.enemy_veins));
        }
        const Scene::CommandRange list = Within(header, header.effects[l]);
        for (u32 run = 0; run < list.count;) {
            const u8* const states =
                header.effect_states.data() + (list.first - header.queue_commands);
            const u32 state = states[run];
            u32 end = run + 1;
            while (end < list.count && EffectPipeline(states[end]) == EffectPipeline(state) &&
                   FitsHalf(states[end]) == FitsHalf(state)) {
                end++;
            }
            const bool half = FitsHalf(state) && to_half();
            if (!half) {
                to_full();
                half_depth_made = half_depth_made && !WritesDepth(state);
            }
            half_inked = half_inked ||
                         (half && HalfEffects[state / Scene::EffectDepthModes]->ink_share != 0.0f);
            const u32 pipeline = EffectPipeline(state);
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics,
                             half ? half_effects[pipeline] : effects[pipeline], dl);
            DrawEffectRun(cmd, packet, pipeline, {list.first + run, end - run});
            run = end;
        }
    }
    to_full();
    cmd.endRenderPass(dl);
    MarkStep(cmd, Step::Count);
}

// An effect list's commands of one state, whose pipeline is bound.
void Thread::DrawEffectRun(vk::CommandBuffer cmd, const SceneRing::Packet& packet, u32 pipeline,
                           Scene::CommandRange range) {
    if (pipeline >= EffectPipelines) {
        DrawStaged(cmd, packet, range);
    } else {
        DrawCommands(cmd, packet, range);
    }
}

// An effect list's commands, each run of one state with its pipeline.
void Thread::DrawEffects(vk::CommandBuffer cmd, const SceneRing::Packet& packet,
                         Scene::CommandRange commands,
                         const std::array<vk::Pipeline, ListPipelines>& pipelines) {
    const Scene::Header& header = *packet.header;
    const auto pipeline = [&](u32 command) {
        return EffectPipeline(header.effect_states[command - header.queue_commands]);
    };
    for (u32 run = 0; run < commands.count;) {
        const u32 first = commands.first + run;
        u32 end = run + 1;
        while (end < commands.count && pipeline(commands.first + end) == pipeline(first)) {
            end++;
        }
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipelines[pipeline(first)], d.dispatch);
        DrawEffectRun(cmd, packet, pipeline(first), {first, end - run});
        run = end;
    }
}

// The effects after the anti-aliasing (FUN_006768a0) over the finished scene.
void Thread::RecordLate(vk::CommandBuffer cmd, const SceneRing::Packet& packet,
                        const Constants& constants) {
    const auto& dl = d.dispatch;
    const Scene::Header& header = *packet.header;
    const Scene::CommandRange commands = Within(header, header.effects[Scene::LateEffects]);
    if (commands.count == 0) {
        return;
    }
    const vk::Extent2D extent = scene_extent;
    cmd.beginRenderPass(
        {
            .renderPass = late_pass,
            .framebuffer = late_framebuffer,
            .renderArea = {.extent = extent},
        },
        vk::SubpassContents::eInline, dl);
    cmd.setViewport(0, SceneViewport(), dl);
    cmd.setScissor(0, vk::Rect2D{.extent = extent}, dl);
    BindMeshes(cmd, packet, constants);
    DrawEffects(cmd, packet, commands, late_effects);
    cmd.endRenderPass(dl);
}

// True if it made the generated picture, which shows before the frame's own.
bool Thread::Record(vk::CommandBuffer cmd, u32 slot_index, u32 image, std::optional<u32> generated,
                    const SceneRing::Packet& packet) {
    const auto& dl = d.dispatch;
    const Scene::Header& header = *packet.header;
    (void)cmd.begin({.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit}, dl);
    queued_draws = 0;
    steps = &slots[slot_index].steps;
    steps->clear();
    if (timestamps) {
        first_stamp = SlotStamps * slot_index;
        cmd.resetQueryPool(timestamps, first_stamp, SlotStamps, dl);
    }
    Mark(cmd, CrashCatcher::Part::Uploads);
    if (delay_iterations != 0) {
        RecordDelay(cmd, delay_iterations);
    }
    const u64 drawn = frame - repeats;
    const u64 done = std::max(completed, repeats) - repeats;
    Meshes::Upload(cmd, slot_index, drawn, done);
    Textures::Upload(cmd, slot_index, drawn, done, SceneRing::ListsOf(packet.slot).queued_textures);
    if (!held_frame_valid) {
        ClearToBlack(cmd, held_frame.image);
        held_frame_valid = true;
    }
    if (!scene_copy_cleared) {
        ClearToBlack(cmd, scene_copy.image);
        scene_copy_cleared = true;
    }
    // A frame of the 2D pass alone. The game clears nothing for it: the first one after a scene or
    // its captured frame, as at a teleport's end, keeps that under it. Later ones have black, which
    // a page may leave free.
    const bool alone = header.screen_only != 0;
    const u32 cover = Screen::Cover(packet);
    const bool keeps = alone && screen_drawn && scene_drawn && header.screen_held == 0;
    // A temporal upscaler and a generated frame follow the scene from one frame to the next.
    follows = generated.has_value() || (Upscaler::Active() && !Upscaler::Spatial());
    // The finished scene is not needed under a page that covers it, unless they read it, nor any of
    // an empty one (the title's).
    const bool unread = !alone && header.capture == 0;
    const bool hidden = unread && cover != 0 && !follows;
    const bool empty = unread && ShowsNothing(header);
    // The window's image takes the picture itself, unless something else reads it (a capture, a
    // screenshot, frame generation) or the late effects draw over a scene of the window's size.
    const bool direct =
        (alone ? cover != 0 || !keeps
               : hidden || empty || finished_target.image ||
                     Within(header, header.effects[Scene::LateEffects]).count == 0) &&
        header.capture == 0 && !FrameGeneration::Active() && swapchain->SrgbView(image) &&
        picture.extent == swapchain->Extent() && slot_count > 1 && !Screenshot::Wanted() &&
        Screen::CanRepeat(packet);
    const vk::Framebuffer window = direct ? Framebuffer(image, true) : vk::Framebuffer{};
    only_in_window = direct ? std::optional{packet} : std::nullopt;
    if (Motion::Wanted() && !alone && (empty || !follows)) {
        Motion::Forget();
    }
    if (empty) {
        Exposure::Black(slot_index, header.exposure_result, packet.frame, header.exposure[0]);
        scene_copy_valid = false;
    }
    if (!alone && !empty) {
        RecordScene(cmd, slot_index, packet, window, hidden);
    } else if (cover != 0 || !keeps) {
        gain_valid = false;
        if (cover == 0) {
            RecordBlank(cmd, window);
        }
    }
    scene_drawn = header.screen_only == 0 || header.screen_held != 0;
    Mark(cmd, CrashCatcher::Part::Screen);
    // The generated frame is made from two scenes on end, and the 2D pass's drawing stays in place
    // over it. Any other frame shows alone.
    const bool interpolates = generated && !empty && header.screen_only == 0 &&
                              header.screen_held == 0 && header.capture == 0;
    const vk::Image source = window_hdr ? encoded.image : screen_target.image;
    if (interpolates) {
        if (window_hdr) {
            RecordEncoded(cmd);
        }
        FrameGeneration::CopyHudless(cmd, source);
    } else {
        FrameGeneration::Reset();
    }
    Screen::Record(cmd, packet, direct, direct ? window : screen_load_framebuffer, picture.extent,
                   gain_valid, cover);
    // ImGui's windows (prompts, notices) over the window.
    Mark(cmd, CrashCatcher::Part::Windows);
    ImGuiRelay::Update(cmd, frame, completed);
    if (!direct) {
        RecordScreenshot(cmd, slot_index);
    }
    Mark(cmd, CrashCatcher::Part::Present);
    if (interpolates && window_hdr) {
        RecordEncoded(cmd);
    }
    const bool made =
        interpolates && FrameGeneration::Record(cmd, frame, completed, source, camera);
    if (made) {
        RecordPresent(cmd, *generated, true);
        generated_frames++;
    }
    if (direct) {
        const vk::Extent2D extent = swapchain->Extent();
        cmd.beginRenderPass(
            {
                .renderPass = windows_pass,
                .framebuffer = Framebuffer(image),
                .renderArea = {.extent = extent},
            },
            vk::SubpassContents::eInline, dl);
        ImGuiRelay::Record(cmd, extent);
        cmd.endRenderPass(dl);
    } else {
        RecordPresent(cmd, image);
    }
    Mark(cmd, CrashCatcher::Part::End);
    (void)cmd.end(dl);
    return made;
}

// The picture on screen again, under the overlays of now.
void Thread::RecordAgain(vk::CommandBuffer cmd, u32 slot_index, u32 image) {
    (void)cmd.begin({.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit}, d.dispatch);
    ImGuiRelay::Update(cmd, frame, completed);
    RecordScreenshot(cmd, slot_index);
    FrameGeneration::Reset();
    RecordPresent(cmd, image);
    (void)cmd.end(d.dispatch);
}

// The cascade whose layer stays as the frame before drew it, if one does, which the scene's shaders
// then look into from here. The two far ones, which take the most casters, are so drawn every
// other frame. If culls is true, the frame leaves casters out (Casters) and draws those that such a
// layer lacks.
std::optional<Casters::Kept> Thread::KeepCascade(const SceneRing::Packet& packet, bool culls) {
    const Scene::Header& header = *packet.header;
    const u64 now = frame - repeats;
    const auto lookup = [&](u32 c) {
        return CascadeLookup{header.character_shadow, header.cascade_texture[c]};
    };
    std::optional<Casters::Kept> kept;
    const auto drawn = [&](u32 c) {
        return c < header.cascades && ((header.cascades_with_casters >> c) & 1) != 0 &&
               !(kept && kept->cascade == c);
    };
    // The game shows a captured frame for minutes: it keeps nothing.
    const bool may_keep =
        SceneRing::far_cascades_kept && !header.far_caster_moved && header.capture == 0;
    for (u32 c = Scene::MaxCascades - 1; c >= 2 && may_keep && !kept; c--) {
        if (!drawn(c) || drawn_cascades[c].kept_by != now || (drawn_cascades[c].culled && !culls)) {
            continue;
        }
        const float sides = static_cast<float>(shadow_map.extent.width);
        if (const auto through = LookThrough(
                lookup(c), drawn_cascades[c].lookup,
                std::min(static_cast<float>(header.shadow_size) / sides, 1.0f), 1.0f / sides)) {
            auto& constants = *reinterpret_cast<Scene::FrameConstants*>(
                ring.mapped + packet.offset + header.layout.frame);
            constants.cascade_texture[c] = (*through)[0];
            constants.kept_turn = (*through)[1];
            constants.kept_cascade = c;
            kept = {c, drawn_cascades[c].culled, drawn_cascades[c].view, (*through)[0],
                    (*through)[1]};
        }
    }
    for (u32 c = 0; c < Scene::MaxCascades; c++) {
        if (drawn(c)) {
            drawn_cascades[c] = {
                lookup(c), {header.light_view_proj, header.cascade_crops[c]}, culls, now + 1};
        }
    }
    return kept;
}

// Whole layers: a lookup just past the part in use finds light. All at once: AMD's driver clears
// single layers of an image by writing all their texels.
void Thread::ClearShadows(vk::CommandBuffer cmd) {
    const auto& dl = d.dispatch;
    const vk::ClearValue clear{.depthStencil = vk::ClearDepthStencilValue{.depth = 1.0f}};
    const vk::Rect2D layer{.extent = shadow_map.extent};
    cmd.beginRenderPass(
        {
            .renderPass = shadow_clear_passes[half_shadows],
            .framebuffer = shadow_clear_framebuffer,
            .renderArea = layer,
            .clearValueCount = 1,
            .pClearValues = &clear,
        },
        vk::SubpassContents::eInline, dl);
    cmd.endRenderPass(dl);
    const vk::MemoryBarrier cleared{
        .srcAccessMask = vk::AccessFlagBits::eDepthStencilAttachmentWrite,
        .dstAccessMask = vk::AccessFlagBits::eDepthStencilAttachmentRead |
                         vk::AccessFlagBits::eDepthStencilAttachmentWrite,
    };
    constexpr vk::PipelineStageFlags tests = vk::PipelineStageFlagBits::eEarlyFragmentTests |
                                             vk::PipelineStageFlagBits::eLateFragmentTests;
    cmd.pipelineBarrier(tests, tests, {}, cleared, {}, {}, dl);
}

// Records the depth of the frame's casters into each cascade from begin to end that the frame's
// shadow pass draws, but the one kept unless it lacks some. If culled is true, by what Casters left
// of their commands.
void Thread::RecordShadows(vk::CommandBuffer cmd, const SceneRing::Packet& packet, u32 begin,
                           u32 end, const std::optional<Casters::Kept>& kept, bool culled) {
    const auto& dl = d.dispatch;
    const Scene::Header& header = *packet.header;
    const vk::ClearValue clear{.depthStencil = vk::ClearDepthStencilValue{.depth = 1.0f}};
    const u32 size = std::min(header.shadow_size, shadow_map.extent.width);
    const vk::Viewport viewport{
        .y = static_cast<float>(size),
        .width = static_cast<float>(size),
        .height = -static_cast<float>(size),
        .maxDepth = 1.0f,
    };
    const vk::Rect2D layer{.extent = shadow_map.extent};
    const vk::Rect2D area{.extent = {size, size}};
    const Scene::Layout& where = header.layout;
    const std::array buffers{Meshes::VertexBuffer(), Meshes::VertexBuffer(),
                             Meshes::VertexBuffer()};
    const std::array<vk::DeviceSize, 3> offsets{0, Meshes::AttributesOffset(),
                                                Meshes::SurfacesOffset()};
    const std::array sets{Textures::Set(), frame_set};
    const std::array<u32, 4> frame_offsets{static_cast<u32>(packet.offset + where.frame),
                                           static_cast<u32>(packet.offset + where.bones),
                                           static_cast<u32>(packet.offset + where.pixels),
                                           static_cast<u32>(packet.offset + where.caster_draws)};
    for (u32 c = begin; c < end; c++) {
        if (culled) {
            Casters::Finish(cmd, c);
        }
        // The mesh pass reads no layer of a cascade without casters.
        const bool keep = kept && kept->cascade == c;
        if (((header.cascades_with_casters >> c) & 1) == 0 || (keep && !kept->lacks)) {
            continue;
        }
        MarkStep(cmd, static_cast<Step>(static_cast<u32>(Step::FirstCascade) + c));
        // An image of its own is not cleared yet.
        const bool own = c >= 2 && far_shadow_maps[c - 2].image && !keep;
        cmd.beginRenderPass(
            {
                .renderPass = (own ? shadow_clear_passes : shadow_passes)[half_shadows],
                .framebuffer = shadow_framebuffers[c],
                .renderArea = own ? layer : area,
                .clearValueCount = 1,
                .pClearValues = &clear,
            },
            vk::SubpassContents::eInline, dl);
        cmd.setViewport(0, viewport, dl);
        cmd.setScissor(0, area, dl);
        // The game's polygon offset: an offset of 1 and the frame's scale by the slope.
        cmd.setDepthBias(1.0f, 0.0f, header.caster_slope_bias, dl);
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, layout, 0, sets, frame_offsets,
                               dl);
        cmd.bindVertexBuffers(0, buffers, offsets, dl);
        cmd.bindIndexBuffer(Meshes::IndexBuffer(), 0, vk::IndexType::eUint16, dl);
        const Constants constants{.matrix =
                                      keep ? kept->view.light_view_proj : header.light_view_proj,
                                  .eye = keep ? kept->view.crop : header.cascade_crops[c]};
        cmd.pushConstants(layout, vk::ShaderStageFlagBits::eVertex, 0, sizeof(constants),
                          &constants, dl);
        const u32 solid = header.solid_casters[c];
        const vk::Buffer buffer = culled ? Casters::Commands() : ring.buffer;
        const u64 commands =
            (culled ? 0 : packet.offset + where.caster_commands) + c * where.cascade_commands_bytes;
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, solid_shadows[half_shadows], dl);
        // Mostly DrawTriangles draws them all, and the GPU need not read their commands. Intel's
        // driver for Windows needs DrawIndirect's care.
        if (culled && d.draw_indirect_count && !empty_draws.buffer) {
            cmd.drawIndexedIndirectCount(buffer, commands, Casters::Counts(),
                                         Casters::CountOffset(c), solid, sizeof(Scene::DrawCommand),
                                         dl);
        } else {
            DrawIndirect(cmd, commands, {0, solid}, buffer);
        }
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, shadows[half_shadows], dl);
        DrawIndirect(cmd, commands, {solid, header.cascade_commands[c] - solid}, buffer);
        if (culled) {
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, placed_shadows[half_shadows], dl);
            Casters::DrawTriangles(cmd, c);
        }
        cmd.endRenderPass(dl);
    }
    MarkStep(cmd, Step::Count);
}

// The depths the scene reads: that of its own solid draws, what it hides left out of the frame's
// commands, then the shadow maps'. They wait together for the frame before.
void Thread::RecordDepths(vk::CommandBuffer cmd, u32 slot_index, const SceneRing::Packet& packet,
                          const Constants& constants) {
    const auto& dl = d.dispatch;
    const Scene::Header& header = *packet.header;
    const std::array maps{shadow_map.image, far_shadow_maps[0].image, far_shadow_maps[1].image};
    if (!shadow_layout_set) {
        // Layers no frame drew stay readable by the mesh pass.
        shadow_layout_set = true;
        for (const vk::Image map : maps) {
            if (!map) {
                continue;
            }
            const vk::ImageMemoryBarrier barrier{
                .dstAccessMask = vk::AccessFlagBits::eShaderRead,
                .oldLayout = vk::ImageLayout::eUndefined,
                .newLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
                .image = map,
                .subresourceRange = {vk::ImageAspectFlagBits::eDepth, 0, 1, 0,
                                     vk::RemainingArrayLayers},
            };
            cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTopOfPipe,
                                vk::PipelineStageFlagBits::eFragmentShader, {}, {}, {}, barrier,
                                dl);
        }
    }
    constexpr vk::PipelineStageFlags tests = vk::PipelineStageFlagBits::eEarlyFragmentTests |
                                             vk::PipelineStageFlagBits::eLateFragmentTests;
    constexpr auto write = vk::AccessFlagBits::eDepthStencilAttachmentWrite;
    std::array<vk::ImageMemoryBarrier, 1 + maps.size()> barriers;
    barriers[0] = {
        .srcAccessMask = write,
        .dstAccessMask = vk::AccessFlagBits::eDepthStencilAttachmentRead | write,
        .oldLayout = vk::ImageLayout::eUndefined,
        .newLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
        .image = depth.image,
        .subresourceRange = {vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1},
    };
    const bool culls = Casters::Runs(header);
    const std::optional<Casters::Kept> kept = KeepCascade(packet, culls);
    both_far += !kept && (header.cascades_with_casters >> 2) == 3 ? 1 : 0;
    u32 count = 1;
    for (u32 i = 0; i < maps.size() && header.cascades_with_casters != 0; i++) {
        const bool keep = i != 0 && kept && kept->cascade == i + 1;
        // The map kept, a far cascade's, stays readable unless it takes more casters.
        if (maps[i] && (!keep || kept->lacks)) {
            barriers[count] = barriers[0];
            barriers[count].image = maps[i];
            barriers[count].oldLayout =
                keep ? vk::ImageLayout::eShaderReadOnlyOptimal : vk::ImageLayout::eUndefined;
            barriers[count++].subresourceRange.layerCount = vk::RemainingArrayLayers;
        }
    }
    cmd.pipelineBarrier(tests | vk::PipelineStageFlagBits::eFragmentShader |
                            vk::PipelineStageFlagBits::eComputeShader,
                        tests, {}, 0, nullptr, 0, nullptr, count, barriers.data(), dl);
    Mark(cmd, CrashCatcher::Part::Depth);
    const vk::ClearValue clear{.depthStencil = vk::ClearDepthStencilValue{.depth = 1.0f}};
    const vk::Rect2D area{.extent = scene_extent};
    cmd.beginRenderPass(
        {
            .renderPass = depth_pass,
            .framebuffer = depth_framebuffer,
            .renderArea = area,
            .clearValueCount = 1,
            .pClearValues = &clear,
        },
        vk::SubpassContents::eInline, dl);
    if (header.commands != 0) {
        cmd.setViewport(0, SceneViewport(), dl);
        cmd.setScissor(0, area, dl);
        BindMeshes(cmd, packet, constants);
        MarkStep(cmd, Step::Occluders);
        // The occluders first (FUN_00673c90), into depth alone; then the solid draws' depth, so
        // that only the pixels in front take their colours.
        const u64 solid_commands = packet.offset + header.layout.solid_commands;
        const u32 first_other = header.layout.size.draws - header.other_solids;
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, solid_depths[1], dl);
        DrawIndirect(cmd, packet.offset + header.layout.commands, Within(header, header.occluders));
        MarkStep(cmd, Step::SolidDepths);
        DrawIndirect(cmd, solid_commands, {first_other, header.other_solids});
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, solid_depths[0], dl);
        DrawIndirect(cmd, solid_commands, {0, header.culled_solids});
        const std::vector<u8>& states = SceneRing::ListsOf(packet.slot).states;
        for (u32 i = 0; CutsFirst(header) && i < header.queue_commands; i++) {
            if ((states[i] & SceneRing::DepthFirst) != 0) {
                cmd.bindPipeline(vk::PipelineBindPoint::eGraphics,
                                 cut_depths[states[i] & SceneRing::CullsBack], dl);
                DrawCommands(cmd, packet, {i, 1});
            }
        }
    }
    cmd.endRenderPass(dl);
    // Some drivers rewrite a whole depth image here, before a shader may read it.
    MarkStep(cmd, Step::DepthHandover);
    for (vk::ImageMemoryBarrier& barrier : std::span{barriers}.first(count)) {
        barrier.srcAccessMask = write;
        barrier.dstAccessMask = vk::AccessFlagBits::eShaderRead;
        barrier.oldLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal;
        barrier.newLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
    }
    barriers[0].newLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal;
    // The culling alone reads the scene's before its pass, which waits for its writes itself.
    if (culls) {
        Casters::Clear(cmd);
    }
    if (ReadsDepthBefore(header)) {
        // And for the programs of the frame before, whose data it writes anew.
        const vk::MemoryBarrier cleared{
            .srcAccessMask = vk::AccessFlagBits::eShaderWrite | vk::AccessFlagBits::eTransferWrite,
            .dstAccessMask = vk::AccessFlagBits::eShaderRead | vk::AccessFlagBits::eShaderWrite,
        };
        cmd.pipelineBarrier(
            tests | vk::PipelineStageFlagBits::eVertexShader |
                vk::PipelineStageFlagBits::eComputeShader | vk::PipelineStageFlagBits::eTransfer,
            vk::PipelineStageFlagBits::eFragmentShader | vk::PipelineStageFlagBits::eComputeShader,
            {}, cleared, {}, barriers[0], dl);
    }
    MarkStep(cmd, Step::Count);
    Mark(cmd, CrashCatcher::Part::Culling);
    if (header.cascades_with_casters != 0) {
        ClearShadows(cmd);
    }
    // The culling mostly waits for memory: the GPU draws the cascade that needs none of it
    // meanwhile.
    const u32 before = std::min(header.cascades, Casters::FirstCascade);
    RecordShadows(cmd, packet, 0, before, {}, false);
    Cull::Record(cmd, slot_index, packet, ring, culls);
    if (culls) {
        const float sides = static_cast<float>(shadow_map.extent.width);
        Casters::Record(cmd, slot_index, packet, ring, scene_extent,
                        std::min(static_cast<float>(header.shadow_size) / sides, 1.0f), kept);
    }
    Mark(cmd, CrashCatcher::Part::Shadows);
    RecordShadows(cmd, packet, before, header.cascades, kept, culls);
    if (count != 1) {
        cmd.pipelineBarrier(tests, vk::PipelineStageFlagBits::eFragmentShader, {}, 0, nullptr, 0,
                            nullptr, count - 1, barriers.data() + 1, dl);
    }
}

// The 3D frame: its shadows, the sky's target, the scene, the passes over it, the bloom and the
// composite, into the screen's target or, scaled, into the framebuffer of the window's image. The
// game reads the exposure's measure of a hidden one too, but nothing its finished scene.
void Thread::RecordScene(vk::CommandBuffer cmd, u32 slot_index, const SceneRing::Packet& packet,
                         vk::Framebuffer window, bool hidden) {
    const auto& dl = d.dispatch;
    const Scene::Header& header = *packet.header;
    const vk::Extent2D extent = scene_extent;
    const Constants constants{.matrix = header.clip_to_world, .eye = header.eye};
    const bool fog = header.sky_pass == (Scene::SkyPass | Scene::SkyFog);
    auto& frame_constants = *reinterpret_cast<Scene::FrameConstants*>(ring.mapped + packet.offset +
                                                                      header.layout.frame);
    frame_constants.pixel = {1.0f / extent.width, 1.0f / extent.height};
    frame_constants.clear_colour = header.clear_colour;
    frame_constants.fog = fog;
    if (follows) {
        camera = Motion::Begin(header);
    }
    if (Upscaler::Active()) {
        Upscaler::BeginFrame(frame, completed, camera);
    }
    const vk::Viewport viewport = SceneViewport();
    const auto begin = [&](vk::RenderPass pass, vk::Framebuffer framebuffer,
                           std::span<const vk::ClearValue> clear) {
        cmd.beginRenderPass(
            {
                .renderPass = pass,
                .framebuffer = framebuffer,
                .renderArea = {.extent = extent},
                .clearValueCount = static_cast<u32>(clear.size()),
                .pClearValues = clear.data(),
            },
            vk::SubpassContents::eInline, dl);
        cmd.setViewport(0, viewport, dl);
        cmd.setScissor(0, vk::Rect2D{.extent = extent}, dl);
    };
    stones_read = frame_set;
    if (std::exchange(scene_copy_waits, false) && scene_copy_valid) {
        if (header.reads_copy != 0) {
            CopyScene(cmd);
        } else if (header.scene_copy != 0) {
            stones_read = scene_turns[scene_turn].stone_set;
            scene_turn ^= 1;
        }
    }
    RecordDepths(cmd, slot_index, packet, constants);
    PointSplit(slot_index);
    Mark(cmd, CrashCatcher::Part::Sky);
    if (!sky_cleared) {
        RecordSkyTarget(cmd, packet, constants);
    }
    Mark(cmd, CrashCatcher::Part::Scene);
    // The game's clear colour, alpha 0 as its clear pass writes; no character.
    const std::array clear{
        vk::ClearValue{vk::ClearColorValue{std::array<float, 4>{
            header.clear_colour[0], header.clear_colour[1], header.clear_colour[2], 0.0f}}},
        vk::ClearValue{vk::ClearColorValue{std::array<float, 4>{}}},
    };
    begin(render_passes[ReadsDepthBefore(header)][ReadsDepthBetween(header)],
          scene_turns[scene_turn].scene_framebuffer, clear);
    if (header.commands != 0) {
        BindMeshes(cmd, packet, constants);
        // The commands in order but the sky's, the clouds' and the distortion items', which passes
        // of their own draw.
        struct Apart {
            Scene::CommandRange range;
            vk::Pipeline pipeline;
        };
        constexpr size_t Distortions = std::tuple_size_v<decltype(header.distortions)>;
        constexpr size_t Others = 13 + Distortions * Scene::EffectDepthModes;
        std::array<Apart, Others + Scene::MaxSolidRuns> apart{{
            {Within(header, header.occluders), {}},
            {Within(header, header.stones), {}},
            {Within(header, header.sky), {}},
            {Within(header, header.clouds), {}},
            {Within(header, header.blended), {}},
            {Within(header, header.glasses), {}},
            {Within(header, header.veins), {}},
            {Within(header, header.enemy_veins), {}},
            {Within(header, header.enemies), enemies},
            {Within(header, header.enemy_contours), enemy_contours},
            {Within(header, header.contours), split_contours[0]},
            {Within(header, header.leaves), leaves},
            {Within(header, header.stand_ins), stand_ins},
        }};
        size_t next_apart = 13;
        for (const auto& part : header.distortions) {
            for (const Scene::CommandRange range : part) {
                apart[next_apart++] = {Within(header, range), {}};
            }
        }
        for (u32 i = 0; i < header.solid_runs; i++) {
            const Scene::SolidRun& run = header.solids[i];
            apart[next_apart++] = {Within(header, run.range),
                                   run.main ? main_solids[run.lit * 2 + run.culled]
                                            : solids[run.culled]};
        }
        std::ranges::sort(apart, {}, [](const Apart& a) { return a.range.first; });
        u32 next = 0;
        for (const Apart& a : apart) {
            if (a.range.count == 0) {
                continue;
            }
            MarkStep(cmd, Step::Others);
            DrawMeshes(cmd, packet, {next, a.range.first - next});
            if (a.pipeline) {
                MarkStep(cmd, std::ranges::contains(main_solids, a.pipeline) ? Step::Walls
                              : std::ranges::contains(solids, a.pipeline)    ? Step::Solids
                              : a.pipeline == leaves                         ? Step::Leaves
                              : a.pipeline == stand_ins                      ? Step::StandIns
                                                                             : Step::Shells);
                cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, a.pipeline, dl);
                if (a.pipeline == split_contours[0]) {
                    DrawContours(cmd, packet, a.range);
                } else if (a.pipeline == stand_ins ||
                           std::ranges::contains(main_solids, a.pipeline)) {
                    DrawIndirect(cmd, packet.offset + header.layout.commands, a.range);
                } else if (a.pipeline == enemies || a.pipeline == enemy_contours) {
                    DrawStaged(cmd, packet, a.range);
                } else {
                    DrawCommands(cmd, packet, a.range);
                }
            }
            next = a.range.first + a.range.count;
        }
        MarkStep(cmd, Step::Others);
        DrawMeshes(cmd, packet, {next, header.queue_commands - next});
        MarkStep(cmd, Step::Count);
    }
    if (debug_lines) {
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, lines, dl);
        cmd.bindVertexBuffers(0, ring.buffer, packet.offset, dl);
        Constants line_constants{.matrix = header.view_proj, .eye = header.eye, .kind = 0};
        cmd.pushConstants(layout, vk::ShaderStageFlagBits::eVertex, 0, sizeof(line_constants),
                          &line_constants, dl);
        cmd.draw(GridVertices, 1, 0, 0, dl);
        if (header.markers != 0) {
            line_constants.kind = 1;
            cmd.pushConstants(layout, vk::ShaderStageFlagBits::eVertex, 0, sizeof(line_constants),
                              &line_constants, dl);
            cmd.draw(CrossVertices, header.markers, 0, 0, dl);
        }
    }
    if (fog) {
        DrawSky(cmd, packet, sky_far);
    }
    cmd.endRenderPass(dl);
    Mark(cmd, CrashCatcher::Part::Occlusion);
    Ssao::Record(cmd, header, [&](Ssao::Stage stage) {
        MarkStep(cmd, static_cast<Step>(static_cast<u32>(Step::OcclusionLevels) +
                                        static_cast<u32>(stage)));
    });
    MarkStep(cmd, Step::Count);
    Mark(cmd, CrashCatcher::Part::Overlay);
    RecordOverlay(cmd, packet, constants);
    MarkStep(cmd, Step::SkyTarget);
    RecordSkyTarget(cmd, packet, constants);
    Mark(cmd, CrashCatcher::Part::Bloom);
    RecordBloom(cmd, slot_index, packet);
    Mark(cmd, CrashCatcher::Part::Composite);
    gain_valid = window_hdr && gain.image && !hidden;
    if (hidden) {
        return;
    }
    RecordComposite(cmd, packet, window);
    Mark(cmd, CrashCatcher::Part::Late);
    RecordLate(cmd, packet, constants);
    if (gain_valid) {
        RecordGain(cmd, packet);
    }
    if (follows) {
        // The depth as the last pass over the scene left it, for the motion and its readers.
        const vk::ImageMemoryBarrier read{
            .srcAccessMask = vk::AccessFlagBits::eDepthStencilAttachmentWrite,
            .dstAccessMask = vk::AccessFlagBits::eShaderRead,
            .oldLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal,
            .newLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal,
            .image = depth.image,
            .subresourceRange = {vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1},
        };
        cmd.pipelineBarrier(vk::PipelineStageFlagBits::eEarlyFragmentTests |
                                vk::PipelineStageFlagBits::eLateFragmentTests,
                            vk::PipelineStageFlagBits::eFragmentShader |
                                vk::PipelineStageFlagBits::eComputeShader,
                            {}, {}, {}, read, dl);
        Motion::Record(cmd, slot_index, packet, ring.buffer, Upscaler::Jitter());
    }
    const bool upscales = Upscaler::Active();
    const vk::Extent2D upscaled = upscales ? output_extent : scene_extent;
    // Where present.frag's SCALE takes one tap.
    scaled =
        upscaled.width <= 2 * picture.extent.width && upscaled.height <= 2 * picture.extent.height
            ? ScaleOnce
            : ScaleTaps;
    scaled_set = upscales ? upscaled_set : scale_set;
    if (upscales) {
        sharpening = Upscaler::Sharpening();
        const bool filters =
            picture.extent == upscaled && (sharpening > 0.0f || Upscaler::Spatial());
        Upscaler::Record(cmd, sharpening, filters);
        if (filters) {
            scaled = sharpening > 0.0f ? ScaleSharpen : ScaleEasu;
            scaled_set = sharpening > 0.0f ? unsharpened_set : scale_set;
        }
    }
    if (finished_target.image) {
        RecordScaled(cmd, picture.extent, window);
    }
    if (header.capture != 0 && held_frame.extent == picture.extent) {
        CopyHeldFrame(cmd);
    }
}

// Clears a colour image to black, from the undefined layout to the shader-read one.
void Thread::ClearToBlack(vk::CommandBuffer cmd, vk::Image image) {
    const auto& dl = d.dispatch;
    const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
    const vk::ImageMemoryBarrier to_clear{
        .dstAccessMask = vk::AccessFlagBits::eTransferWrite,
        .oldLayout = vk::ImageLayout::eUndefined,
        .newLayout = vk::ImageLayout::eTransferDstOptimal,
        .image = image,
        .subresourceRange = range,
    };
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTopOfPipe, vk::PipelineStageFlagBits::eTransfer,
                        {}, {}, {}, to_clear, dl);
    cmd.clearColorImage(image, vk::ImageLayout::eTransferDstOptimal,
                        vk::ClearColorValue{std::array<float, 4>{0.0f, 0.0f, 0.0f, 1.0f}}, range,
                        dl);
    const vk::ImageMemoryBarrier to_read{
        .srcAccessMask = vk::AccessFlagBits::eTransferWrite,
        .dstAccessMask = vk::AccessFlagBits::eShaderRead,
        .oldLayout = vk::ImageLayout::eTransferDstOptimal,
        .newLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
        .image = image,
        .subresourceRange = range,
    };
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer,
                        vk::PipelineStageFlagBits::eFragmentShader, {}, {}, {}, to_read, dl);
}

// The scene's colour into its half-size copy, each of the copy's texels the mean of the four
// under it, as the game draws the scene into its half-size target (FUN_00428de0, its +0xfcf8).
// Both are in the shader-read layout before and after.
void Thread::CopyScene(vk::CommandBuffer cmd) {
    const auto& dl = d.dispatch;
    const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
    const auto read_only = vk::ImageLayout::eShaderReadOnlyOptimal;
    // After the pass that wrote the scene's colour, and the draws that read the copy.
    const std::array before{
        vk::ImageMemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eColorAttachmentWrite,
            .dstAccessMask = vk::AccessFlagBits::eTransferRead,
            .oldLayout = read_only,
            .newLayout = vk::ImageLayout::eTransferSrcOptimal,
            .image = scene_turns[scene_turn].colour.image,
            .subresourceRange = range,
        },
        vk::ImageMemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eShaderRead,
            .dstAccessMask = vk::AccessFlagBits::eTransferWrite,
            .oldLayout = read_only,
            .newLayout = vk::ImageLayout::eTransferDstOptimal,
            .image = scene_copy.image,
            .subresourceRange = range,
        },
    };
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eColorAttachmentOutput |
                            vk::PipelineStageFlagBits::eFragmentShader,
                        vk::PipelineStageFlagBits::eTransfer, {}, {}, {}, before, dl);
    const vk::ImageSubresourceLayers layers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
    const vk::Extent2D extent = scene_extent;
    const auto corner = [](u32 width, u32 height) {
        return vk::Offset3D{static_cast<s32>(width), static_cast<s32>(height), 1};
    };
    cmd.blitImage(
        scene_turns[scene_turn].colour.image, vk::ImageLayout::eTransferSrcOptimal,
        scene_copy.image, vk::ImageLayout::eTransferDstOptimal,
        vk::ImageBlit{
            .srcSubresource = layers,
            .srcOffsets = std::array{vk::Offset3D{}, corner(extent.width, extent.height)},
            .dstSubresource = layers,
            .dstOffsets = std::array{vk::Offset3D{}, corner(std::max(extent.width / 2, 1u),
                                                            std::max(extent.height / 2, 1u))},
        },
        vk::Filter::eLinear, dl);
    // Before the pass goes on over the scene's colour, and its draws read the copy.
    const std::array after{
        vk::ImageMemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eTransferRead,
            .dstAccessMask = vk::AccessFlagBits::eColorAttachmentRead |
                             vk::AccessFlagBits::eColorAttachmentWrite |
                             vk::AccessFlagBits::eShaderRead,
            .oldLayout = vk::ImageLayout::eTransferSrcOptimal,
            .newLayout = read_only,
            .image = scene_turns[scene_turn].colour.image,
            .subresourceRange = range,
        },
        vk::ImageMemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eTransferWrite,
            .dstAccessMask = vk::AccessFlagBits::eShaderRead,
            .oldLayout = vk::ImageLayout::eTransferDstOptimal,
            .newLayout = read_only,
            .image = scene_copy.image,
            .subresourceRange = range,
        },
    };
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer,
                        vk::PipelineStageFlagBits::eColorAttachmentOutput |
                            vk::PipelineStageFlagBits::eFragmentShader,
                        {}, {}, {}, after, dl);
}

// Copies the screen's target, as the captured frame left it, into the held frame. Both are in the
// shader-read layout before and after.
void Thread::CopyHeldFrame(vk::CommandBuffer cmd) {
    const auto& dl = d.dispatch;
    const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
    const auto read_only = vk::ImageLayout::eShaderReadOnlyOptimal;
    // After the passes that wrote the screen's target, and the draws that read the held frame.
    const std::array before{
        vk::ImageMemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eColorAttachmentWrite,
            .dstAccessMask = vk::AccessFlagBits::eTransferRead,
            .oldLayout = read_only,
            .newLayout = vk::ImageLayout::eTransferSrcOptimal,
            .image = screen_target.image,
            .subresourceRange = range,
        },
        vk::ImageMemoryBarrier{
            .dstAccessMask = vk::AccessFlagBits::eTransferWrite,
            .oldLayout = read_only,
            .newLayout = vk::ImageLayout::eTransferDstOptimal,
            .image = held_frame.image,
            .subresourceRange = range,
        },
    };
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eColorAttachmentOutput |
                            vk::PipelineStageFlagBits::eFragmentShader,
                        vk::PipelineStageFlagBits::eTransfer, {}, {}, {}, before, dl);
    const vk::ImageSubresourceLayers layers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
    const vk::Extent2D extent = picture.extent;
    cmd.copyImage(screen_target.image, vk::ImageLayout::eTransferSrcOptimal, held_frame.image,
                  vk::ImageLayout::eTransferDstOptimal,
                  vk::ImageCopy{.srcSubresource = layers,
                                .dstSubresource = layers,
                                .extent = {extent.width, extent.height, 1}},
                  dl);
    // Before the 2D pass draws over the screen's target and reads the held frame, and the present
    // reads the screen's target.
    const std::array after{
        vk::ImageMemoryBarrier{
            .dstAccessMask = vk::AccessFlagBits::eColorAttachmentRead |
                             vk::AccessFlagBits::eColorAttachmentWrite |
                             vk::AccessFlagBits::eShaderRead,
            .oldLayout = vk::ImageLayout::eTransferSrcOptimal,
            .newLayout = read_only,
            .image = screen_target.image,
            .subresourceRange = range,
        },
        vk::ImageMemoryBarrier{
            .srcAccessMask = vk::AccessFlagBits::eTransferWrite,
            .dstAccessMask = vk::AccessFlagBits::eShaderRead,
            .oldLayout = vk::ImageLayout::eTransferDstOptimal,
            .newLayout = read_only,
            .image = held_frame.image,
            .subresourceRange = range,
        },
    };
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer,
                        vk::PipelineStageFlagBits::eColorAttachmentOutput |
                            vk::PipelineStageFlagBits::eFragmentShader,
                        {}, {}, {}, after, dl);
}

// Inside a render pass of extent: its colour black.
void Thread::ClearAttachment(vk::CommandBuffer cmd, vk::Extent2D extent) {
    const vk::ClearAttachment clear{
        .aspectMask = vk::ImageAspectFlagBits::eColor,
        .colorAttachment = 0,
        .clearValue = vk::ClearValue{vk::ClearColorValue{std::array<float, 4>{0, 0, 0, 1}}},
    };
    cmd.clearAttachments(clear, vk::ClearRect{.rect = {.extent = extent}, .layerCount = 1},
                         d.dispatch);
}

// Whether the 3D frame is black all over: an empty scene, as the title's, cleared to black.
bool Thread::ShowsNothing(const Scene::Header& header) const {
    return header.commands == 0 && header.particle_draws == 0 && header.sky_pass == 0 &&
           header.cascades_with_casters == 0 && header.scene_copy == 0 && !debug_lines &&
           header.clear_colour == std::array<float, 3>{};
}

// Clears the screen's target, or the framebuffer of the window's image, to black.
void Thread::RecordBlank(vk::CommandBuffer cmd, vk::Framebuffer window) {
    const auto& dl = d.dispatch;
    const vk::Extent2D extent = picture.extent;
    cmd.beginRenderPass(
        {
            .renderPass = window ? Screen::WindowPass(true) : post_pass,
            .framebuffer = window ? window : screen_framebuffer,
            .renderArea = {.extent = extent},
        },
        vk::SubpassContents::eInline, dl);
    ClearAttachment(cmd, extent);
    cmd.endRenderPass(dl);
}

// Copies the game's picture, without this port's windows, when a screenshot is asked for.
void Thread::RecordScreenshot(vk::CommandBuffer cmd, u32 slot_index) {
    if (screenshot_slot != MaxSlots) {
        return;
    }
    if (!Screenshot::Take()) {
        return;
    }
    const vk::Extent2D extent = screen_target.extent;
    const u64 bytes = extent.width * extent.height * 4ull;
    if (screenshot.size < bytes) {
        memory->Destroy(screenshot);
        screenshot =
            memory->CreateBuffer(bytes, vk::BufferUsageFlagBits::eTransferDst, Placement::Readback);
        if (screenshot.mapped == nullptr) {
            LOG_ERROR(Render_Vulkan, "GRRport: no memory for a screenshot of {}x{}", extent.width,
                      extent.height);
            return;
        }
    }
    const auto& dl = d.dispatch;
    vk::ImageMemoryBarrier barrier{
        .srcAccessMask = vk::AccessFlagBits::eColorAttachmentWrite,
        .dstAccessMask = vk::AccessFlagBits::eTransferRead,
        .oldLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
        .newLayout = vk::ImageLayout::eTransferSrcOptimal,
        .image = screen_target.image,
        .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
    };
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eColorAttachmentOutput,
                        vk::PipelineStageFlagBits::eTransfer, {}, {}, {}, barrier, dl);
    cmd.copyImageToBuffer(screen_target.image, vk::ImageLayout::eTransferSrcOptimal,
                          screenshot.buffer,
                          vk::BufferImageCopy{
                              .imageSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
                              .imageExtent = {extent.width, extent.height, 1},
                          },
                          dl);
    std::swap(barrier.oldLayout, barrier.newLayout);
    barrier.srcAccessMask = {};
    barrier.dstAccessMask = vk::AccessFlagBits::eShaderRead;
    const vk::MemoryBarrier read{
        .srcAccessMask = vk::AccessFlagBits::eTransferWrite,
        .dstAccessMask = vk::AccessFlagBits::eHostRead,
    };
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer,
                        vk::PipelineStageFlagBits::eFragmentShader |
                            vk::PipelineStageFlagBits::eHost,
                        {}, read, {}, barrier, dl);
    screenshot_extent = extent;
    screenshot_slot = slot_index;
}

// Draws the screen's target as an HDR window shows it.
void Thread::DrawHdr(vk::CommandBuffer cmd, vk::Pipeline pipeline) {
    const auto& dl = d.dispatch;
    // Without a gain image the second set is the screen's target, which goes unread.
    const std::array sets{present_set, gain_valid ? gain_set : present_set};
    const PresentConstants constants{.white = hdr_white, .has_world = gain_valid ? 1u : 0u};
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, present_hdr_layout, 0, sets, {}, dl);
    cmd.pushConstants(present_hdr_layout, vk::ShaderStageFlagBits::eFragment, 0, sizeof(constants),
                      &constants, dl);
    cmd.draw(3, 1, 0, 0, dl);
}

// Draws the screen's target into encoded, once the scene is in it and again after the 2D pass.
void Thread::RecordEncoded(vk::CommandBuffer cmd) {
    const auto& dl = d.dispatch;
    const vk::Extent2D extent = encoded.extent;
    cmd.beginRenderPass(
        {
            .renderPass = gain_pass,
            .framebuffer = encoded_framebuffer,
            .renderArea = {.extent = extent},
        },
        vk::SubpassContents::eInline, dl);
    cmd.setViewport(0,
                    vk::Viewport{
                        .width = static_cast<float>(extent.width),
                        .height = static_cast<float>(extent.height),
                        .maxDepth = 1.0f,
                    },
                    dl);
    cmd.setScissor(0, vk::Rect2D{.extent = extent}, dl);
    DrawHdr(cmd, encode);
    cmd.endRenderPass(dl);
}

// The screen's target into the window, encoded as sRGB, or as HDR10 with the scene's gain; or the
// generated frame's picture, which only an SDR window shows.
void Thread::RecordPresent(vk::CommandBuffer cmd, u32 image, bool generated) {
    const auto& dl = d.dispatch;
    const vk::Extent2D extent = swapchain->Extent();
    cmd.beginRenderPass(
        {
            .renderPass = composite_pass,
            .framebuffer = Framebuffer(image),
            .renderArea = {.extent = extent},
        },
        vk::SubpassContents::eInline, dl);
    if (picture.extent != extent) {
        ClearAttachment(cmd, extent);
    }
    const vk::Viewport viewport{
        .x = static_cast<float>(picture.offset.x),
        .y = static_cast<float>(picture.offset.y),
        .width = static_cast<float>(picture.extent.width),
        .height = static_cast<float>(picture.extent.height),
        .maxDepth = 1.0f,
    };
    cmd.setViewport(0, viewport, dl);
    cmd.setScissor(0, picture, dl);
    if (window_hdr && !generated) {
        DrawHdr(cmd, present);
    } else {
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, window_hdr ? present_generated : present,
                         dl);
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, post_layout, 0,
                               generated ? generated_set : present_set, {}, dl);
        cmd.draw(3, 1, 0, 0, dl);
    }
    ImGuiRelay::Record(cmd, extent);
    cmd.endRenderPass(dl);
    if (FrameGeneration::Active()) {
        FrameGeneration::ReleasePicture(cmd, image);
    }
}

// Whether each of to pixels lies on at most four of from texels along an axis.
constexpr bool OnFourTexels(u32 from, u32 to) {
    return from - std::gcd(from, to) <= 3 * to;
}

// The bloom (FUN_00670e20), every frame so its targets are always ready to read: the scene times
// the exposure averaged a quarter across and a quarter down, then the blurs across and down.
void Thread::RecordBloom(vk::CommandBuffer cmd, u32 slot_index, const SceneRing::Packet& packet) {
    const auto& dl = d.dispatch;
    const Scene::Header& header = *packet.header;
    const auto pass = [&](u32 target, const Image& image, vk::Pipeline pipeline, u32 source,
                          const BloomConstants& constants) {
        cmd.beginRenderPass(
            {
                .renderPass = bloom_pass,
                .framebuffer = bloom_framebuffers[target],
                .renderArea = {.extent = image.extent},
            },
            vk::SubpassContents::eInline, dl);
        const vk::Viewport viewport{
            .width = static_cast<float>(image.extent.width),
            .height = static_cast<float>(image.extent.height),
            .maxDepth = 1.0f,
        };
        cmd.setViewport(0, viewport, dl);
        cmd.setScissor(0, vk::Rect2D{.extent = image.extent}, dl);
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline, dl);
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, post_layout, 0, post_sets[source],
                               {}, dl);
        cmd.pushConstants(post_layout, vk::ShaderStageFlagBits::eFragment, 0, sizeof(constants),
                          &constants, dl);
        cmd.draw(3, 1, 0, 0, dl);
        cmd.endRenderPass(dl);
    };
    const float exposure = header.exposure[1];
    MarkStep(cmd, Step::BloomDown);
    const u32 scene = scene_turn == 0 ? 0 : 4;
    const std::array<float, 2> spans{static_cast<float>(scene_extent.width) / bloom.extent.width,
                                     static_cast<float>(scene_extent.height) / bloom.extent.height};
    if (OnFourTexels(scene_extent.width, bloom.extent.width) &&
        OnFourTexels(scene_extent.height, bloom.extent.height)) {
        pass(1, bloom, bloom_down_once, scene,
             {.texel = {1.0f / scene_extent.width, 1.0f / scene_extent.height},
              .step = spans,
              .scale = exposure});
    } else {
        pass(0, bloom_across, bloom_down_across, scene, {.scale = exposure, .span = spans[0]});
        pass(1, bloom, bloom_down, 1, {.scale = 1.0f, .span = spans[1]});
    }
    // The auto exposure's measure of the down-sample, before the blurs (FUN_00670e20's order).
    MarkStep(cmd, Step::Exposure);
    Exposure::Record(cmd, slot_index, header.exposure_result, packet.frame, header.exposure[0]);
    MarkStep(cmd, Step::BloomBlurs);
    // The game's turns are a blur across and one down each, which may change places: two turns are
    // one of blurs twice as strong.
    const std::array<float, 2> texel{1.0f / bloom.extent.width, 1.0f / bloom.extent.height};
    for (u32 left = header.bloom_blurs; left != 0; left -= std::min(left, 2u)) {
        const vk::Pipeline blur = left != 1 ? bloom_blur_twice : bloom_blur;
        pass(2, bloom_blurred, blur, 2, {.texel = texel, .step = {texel[0], 0.0f}});
        pass(1, bloom, blur, 3, {.texel = texel, .step = {0.0f, texel[1]}});
    }
    MarkStep(cmd, Step::Count);
}

void Thread::PushComposite(vk::CommandBuffer cmd, vk::PipelineLayout pushed,
                           const SceneRing::Packet& packet) {
    const Scene::Header& header = *packet.header;
    const auto& c = header.composite_constants;
    const auto on = [&](u32 variant) { return (header.composite & variant) != 0; };
    const float after = c[0][0];
    const vk::Extent2D extent = scene_extent;
    CompositeConstants constants{
        .ink = c[1],
        .strength = c[0][2],
        .tone = c[3][0],
        .before = c[0][1],
        .after = after,
        .character = c[3][2] * after,
        .curve = (on(Scene::CompositeExposure) ? c[3][3] : 1.0f) * after,
        .texel = {1.0f / extent.width, 1.0f / extent.height},
        .reach = extent.height / 1080.0f,
        .peak = hdr_peak,
    };
    if (!on(Scene::CompositeContour)) {
        constants.ink[3] = 0.0f;
    }
    if (on(Scene::CompositeBloom)) {
        constants.glow = c[2];
    }
    // Each column of the correction adds the same to the two other channels.
    for (u32 i = 0; i < 3; i++) {
        const float shared = c[4 + i][(i + 1) % 3];
        constants.shared_light[i] = c[3][1] * shared;
        constants.own_light[i] = c[3][1] * (c[4 + i][i] - shared);
    }
    cmd.pushConstants(pushed, vk::ShaderStageFlagBits::eFragment, 0, sizeof(constants), &constants,
                      d.dispatch);
}

// The composite (FUN_00672380): the scene, its ink contours, bloom, exposure, tone and correction,
// into the finished scene, or into the anti-aliasing's source when the frame runs it. A window
// takes the finished scene of its size itself.
void Thread::RecordComposite(vk::CommandBuffer cmd, const SceneRing::Packet& packet,
                             vk::Framebuffer window) {
    const auto& dl = d.dispatch;
    const vk::Extent2D extent = scene_extent;
    const bool direct = window && !finished_target.image;
    const vk::RenderPass pass = direct ? Screen::WindowPass(true) : post_pass;
    const vk::Framebuffer finished = direct ? window : finished_framebuffer;
    // A temporal upscaler smooths the edges itself.
    const bool post = packet.header->post_aa != 0 && (!Upscaler::Active() || Upscaler::Spatial());
    cmd.beginRenderPass(
        {
            .renderPass = post ? post_pass : pass,
            .framebuffer = post ? post_framebuffer : finished,
            .renderArea = {.extent = extent},
        },
        vk::SubpassContents::eInline, dl);
    const vk::Viewport viewport{
        .width = static_cast<float>(extent.width),
        .height = static_cast<float>(extent.height),
        .maxDepth = 1.0f,
    };
    cmd.setViewport(0, viewport, dl);
    cmd.setScissor(0, vk::Rect2D{.extent = extent}, dl);
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics,
                     (post     ? composite_post
                      : direct ? composite_window
                               : composite)[extent.height > 1080],
                     dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, composite_layout, 0,
                           scene_turns[scene_turn].composite_set, {}, dl);
    PushComposite(cmd, composite_layout, packet);
    cmd.draw(3, 1, 0, 0, dl);
    cmd.endRenderPass(dl);
    if (post) {
        RecordFiltered(cmd, pass, finished, extent, direct ? anti_aliasing_window : anti_aliasing,
                       anti_aliasing_set);
    }
}

// For an HDR window: the finished scene and the gain of its light, which the present gives to what
// the 2D pass leaves of it.
void Thread::RecordGain(vk::CommandBuffer cmd, const SceneRing::Packet& packet) {
    const auto& dl = d.dispatch;
    const vk::Extent2D extent = scene_extent;
    cmd.beginRenderPass(
        {
            .renderPass = gain_pass,
            .framebuffer = gain_framebuffer,
            .renderArea = {.extent = extent},
        },
        vk::SubpassContents::eInline, dl);
    const vk::Viewport viewport{
        .width = static_cast<float>(extent.width),
        .height = static_cast<float>(extent.height),
        .maxDepth = 1.0f,
    };
    cmd.setViewport(0, viewport, dl);
    cmd.setScissor(0, vk::Rect2D{.extent = extent}, dl);
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, gain_pipeline, dl);
    // The scale's set reads the finished scene, whether it has a target of its own or not.
    const std::array sets{scene_turns[scene_turn].composite_set, scale_set};
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, gain_layout, 0, sets, {}, dl);
    PushComposite(cmd, gain_layout, packet);
    cmd.draw(3, 1, 0, 0, dl);
    cmd.endRenderPass(dl);
}

// The anti-aliasing (FUN_00650cb0) or the scale: source over a framebuffer of extent.
void Thread::RecordFiltered(vk::CommandBuffer cmd, vk::RenderPass pass, vk::Framebuffer framebuffer,
                            vk::Extent2D extent, vk::Pipeline pipeline, vk::DescriptorSet source) {
    const auto& dl = d.dispatch;
    cmd.beginRenderPass(
        {
            .renderPass = pass,
            .framebuffer = framebuffer,
            .renderArea = {.extent = extent},
        },
        vk::SubpassContents::eInline, dl);
    const vk::Viewport viewport{
        .width = static_cast<float>(extent.width),
        .height = static_cast<float>(extent.height),
        .maxDepth = 1.0f,
    };
    cmd.setViewport(0, viewport, dl);
    cmd.setScissor(0, vk::Rect2D{.extent = extent}, dl);
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, post_layout, 0, source, {}, dl);
    cmd.draw(3, 1, 0, 0, dl);
    cmd.endRenderPass(dl);
}

// Outside a render pass: the GPU begins a part of the frame.
void Thread::Mark(vk::CommandBuffer cmd, CrashCatcher::Part part) {
    using enum CrashCatcher::Part;
    CrashCatcher::Mark(d, cmd, part);
    if (timestamps && (part == Uploads || part == Sky || part == End || frame % PartsEvery == 0)) {
        cmd.writeTimestamp(part == Uploads ? vk::PipelineStageFlagBits::eTopOfPipe
                                           : vk::PipelineStageFlagBits::eBottomOfPipe,
                           timestamps, first_stamp + static_cast<u32>(part), d.dispatch);
    }
}

void Thread::MarkStep(vk::CommandBuffer cmd, Step step) {
    if (timestamps && frame % PartsEvery == 0 && steps->size() < StepStamps) {
        cmd.writeTimestamp(vk::PipelineStageFlagBits::eBottomOfPipe, timestamps,
                           first_stamp + Timestamps + static_cast<u32>(steps->size()), d.dispatch);
        steps->push_back(step);
    }
}

void Thread::ReadTimes(u32 slot_index) {
    Slot& slot = slots[slot_index];
    const s64 before = std::exchange(last_ticks, 0);
    if (!slot.timed) {
        return;
    }
    slot.timed = false;
    struct Stamp {
        s64 ticks;
        u64 written;
    };
    std::array<Stamp, Timestamps> stamps{};
    // Not ready is the answer for a frame without some of its parts.
    (void)d.device.getQueryPoolResults(
        timestamps, SlotStamps * slot_index, Timestamps, sizeof(stamps), stamps.data(),
        sizeof(Stamp), vk::QueryResultFlagBits::e64 | vk::QueryResultFlagBits::eWithAvailability,
        d.dispatch);
    const auto ms = [&](const Stamp& from, const Stamp& to) {
        return static_cast<double>(to.ticks - from.ticks) * d.timestamp_period * 1e-6;
    };
    // The GPU's counter may start over within a frame.
    if (stamps.front().written == 0 || stamps.back().written == 0 ||
        stamps.back().ticks < stamps.front().ticks) {
        return;
    }
    gpu_ms += ms(stamps.front(), stamps.back());
    timed++;
    last_ticks = stamps.back().ticks;
    if (before != 0 && stamps.front().ticks > before) {
        between_ms += ms(Stamp{before, 1}, stamps.front());
    }
    if (const Stamp& sky = stamps[static_cast<u32>(CrashCatcher::Part::Sky)]; sky.written != 0) {
        before_scene_ms += ms(stamps.front(), sky);
    }
    if (stamps[static_cast<u32>(CrashCatcher::Part::Screen)].written == 0) {
        return;
    }
    parts_timed++;
    u32 part = 0;
    for (u32 next = 1; next < Timestamps; next++) {
        if (stamps[next].written != 0) {
            part_ms[part] += ms(stamps[part], stamps[next]);
            part = next;
        }
    }
    std::array<Stamp, StepStamps> inner{};
    if (slot.steps.empty() ||
        d.device.getQueryPoolResults(
            timestamps, SlotStamps * slot_index + Timestamps, static_cast<u32>(slot.steps.size()),
            sizeof(inner), inner.data(), sizeof(Stamp),
            vk::QueryResultFlagBits::e64 | vk::QueryResultFlagBits::eWithAvailability,
            d.dispatch) != vk::Result::eSuccess) {
        return;
    }
    for (size_t i = 0; i + 1 < slot.steps.size(); i++) {
        if (slot.steps[i] != Step::Count) {
            step_ms[static_cast<u32>(slot.steps[i])] += ms(inner[i], inner[i + 1]);
        }
    }
}

// Presents the frame's image, or has frame generation show the frame's pictures. False when the
// swapchain needs creating.
bool Thread::Show(const Slot& slot, u32 image, std::optional<u32> generated,
                  const LowLatency::Frame& input) {
    if (FrameGeneration::Active()) {
        FrameGeneration::HandPresents(*swapchain, slot.done, generated, image, input);
        return true;
    }
    LowLatency::BeforePresent(input);
    const bool current = swapchain->Present(d.queue, image, LowLatency::PresentId(input));
    LowLatency::AfterPresent(input);
    return current;
}

// Draws the packet, or without one shows the last picture again. False when the window took no
// picture: the packet's slot is still held.
// Waits for the slot's last frame. The log tells of a long one at once: Windows may reset the GPU
// much later, or freeze with it.
void Thread::Await(const Slot& slot) {
    constexpr u64 Second = 1'000'000'000;
    const auto start = std::chrono::steady_clock::now();
    vk::Result result = d.device.waitForFences(slot.done, true, Second, d.dispatch);
    if (result == vk::Result::eSuccess) {
        return;
    }
    LOG_WARNING(Render_Vulkan, "GRRport: the GPU is not done with frame {} after a second: {}",
                slot.frame, vk::to_string(result));
    Common::Log::Flush();
    result = d.device.waitForFences(slot.done, true, UINT64_MAX, d.dispatch);
    const std::chrono::duration<double> took = std::chrono::steady_clock::now() - start;
    LOG_WARNING(Render_Vulkan, "GRRport: the wait for frame {} took {:.1f} s: {}", slot.frame,
                took.count(), vk::to_string(result));
}

bool Thread::Frame(const SceneRing::Packet& packet) {
    const bool again = packet.header == nullptr;
    if (again && !screen_drawn) {
        return false;
    }
    const auto start = std::chrono::steady_clock::now();
    const auto& dl = d.dispatch;
    const u32 slot_index = next_slot;
    next_slot = (next_slot + 1) % slot_count;
    Slot& slot = slots[slot_index];
    // The picture goes on being shown, or stays under a frame of the 2D pass alone (Record), or its
    // packet is about to be given back.
    if (only_in_window && (again || slot.scene == only_in_window->slot ||
                           (packet.header->screen_only != 0 && packet.header->screen_held == 0 &&
                            scene_drawn && Screen::Cover(packet) == 0))) {
        KeepPicture();
    }
    Await(slot);
    Ms waited = std::chrono::steady_clock::now() - start;
    completed = std::max(completed, slot.frame);
    if (slot.scene != SceneRing::Slots) {
        SceneRing::Release(slot.scene);
        slot.scene = SceneRing::Slots;
    }
    if (screenshot_slot == slot_index) {
        screenshot_slot = MaxSlots;
        const auto [width, height] = screenshot_extent;
        std::vector<u8> pixels(screenshot.mapped, screenshot.mapped + width * height * 4ull);
        std::thread(&Screenshot::Save, std::move(pixels), width, height).detach();
    }
    ReadTimes(slot_index);
    // The later frame's too if it is done, after this one's: the game waits for them.
    for (u32 i = 0; i < slot_count; i++) {
        const u32 other = (slot_index + i) % slot_count;
        if (d.device.getFenceStatus(slots[other].done, dl) != vk::Result::eSuccess) {
            break;
        }
        Exposure::Complete(other);
    }

    const Window::Size size = Window::PixelSize();
    const vk::Extent2D extent = swapchain->Extent();
    const auto [width, height] = again ? std::array<u16, 2>{} : packet.header->screen_size;
    if (width != 0 && height != 0 && vk::Extent2D{width, height} != game_extent) {
        game_extent = output_extent = vk::Extent2D{width, height};
    }
    if (!again) {
        // Another quality, or an upscaler that turned itself off, takes another size.
        scene_extent = Upscaler::RenderExtent(output_extent);
    }
    const auto unfit = [&] {
        return !again && (depth.extent != scene_extent || screen_target.extent != picture.extent ||
                          window_hdr != static_cast<bool>(gain.image));
    };
    const bool resized = !present || swapchain->Stale() || size.width != extent.width ||
                         size.height != extent.height || unfit();
    u32 image = 0;
    // A new swapchain of another size or of HDR's other state needs other targets: the next
    // frame's.
    if (size.width == 0 || size.height == 0 ||
        (resized ? !Recreate(again) : swapchain->Outdated() && (!Recreate(true) || unfit()))) {
        return false;
    }
    if (const std::pair wanted{Settings::LiveGraphics().anisotropic_filtering, Upscaler::LodBias()};
        wanted != filtering && WaitIdle() == vk::Result::eSuccess) {
        filtering = wanted;
        Textures::SetFiltering(filtering.first, filtering.second);
    }
    // A frame without shadows leaves their maps as they are, unless the player turned shadows off.
    const bool keeps = again || (packet.header->cascades == 0 &&
                                 Settings::LiveGraphics().shadows != Settings::Quality::Off);
    if (const u32 sides = keeps && (again || shadow_map.image)
                              ? shadow_sides
                              : Scene::ShadowSides(packet.header->shadow_size);
        sides != shadow_sides && WaitIdle() == vk::Result::eSuccess && !SizeShadows(sides)) {
        return false;
    }
    if (const bool half = !again && packet.header->ssao == Scene::HalfSsao;
        !again && packet.header->ssao != 0 && half != Ssao::Half() &&
        WaitIdle() == vk::Result::eSuccess) {
        Ssao::DestroyTargets();
        if (!Ssao::CreateTargets(scene_extent, depth.view, half)) {
            return false;
        }
    }
    // A change of the picture's size leaves the held frame as it is until the next capture: the
    // game captures once, and a menu or a comic shows it for minutes.
    if (!again && packet.header->capture != 0 && held_frame.extent != picture.extent &&
        WaitIdle() == vk::Result::eSuccess) {
        // Its 2D draws may show the held frame.
        if (only_in_window) {
            KeepPicture();
        }
        CreateHeldFrame();
    }
    const auto acquiring = std::chrono::steady_clock::now();
    // With frame generation the frame takes none of the window's images: it is drawn into the
    // slot's pictures, the generated frame's first.
    const bool copied = FrameGeneration::Active();
    std::optional<u32> generated;
    if (copied && FrameGeneration::Made()) {
        generated = slot_index * 2;
    }
    Vblank::SetTwoPresents(generated.has_value());
    if (copied) {
        image = slot_index * 2 + 1;
        FrameGeneration::WaitPresents(slot.done);
    } else if (!swapchain->Acquire(slot.acquired, nullptr, image)) {
        Recreate(true);
        return false;
    }
    waited += std::chrono::steady_clock::now() - acquiring;
    (void)d.device.resetFences(slot.done, dl);
    frame++;
    if (again) {
        repeats++;
        RecordAgain(slot.cmd, slot_index, image);
        generated.reset();
    } else {
        if (!Record(slot.cmd, slot_index, image, generated, packet)) {
            generated.reset();
        }
        screen_drawn = true;
    }
    const u32 images = copied ? 0 : 1;
    const vk::PipelineStageFlags wait_stage = vk::PipelineStageFlagBits::eColorAttachmentOutput;
    const vk::Semaphore rendered = copied ? vk::Semaphore{} : swapchain->Rendered(image);
    const LowLatency::Frame input = again ? LowLatency::Frame{} : LowLatency::FrameOf(packet.frame);
    const vk::LatencySubmissionPresentIdNV latency{.presentID = LowLatency::PresentId(input)};
    const vk::SubmitInfo submit{
        .pNext = latency.presentID != 0 ? &latency : nullptr,
        .waitSemaphoreCount = images,
        .pWaitSemaphores = &slot.acquired,
        .pWaitDstStageMask = &wait_stage,
        .commandBufferCount = 1,
        .pCommandBuffers = &slot.cmd,
        .signalSemaphoreCount = images,
        .pSignalSemaphores = &rendered,
    };
    const vk::Result result = [&] {
        const auto lock = d.LockQueue();
        return d.queue.submit(submit, slot.done, dl);
    }();
    if (result != vk::Result::eSuccess) {
        LOG_ERROR(Render_Vulkan, "GRRport: the renderer's submit failed: {}",
                  vk::to_string(result));
        // Any failed submit leaves the slot's fence unsignalled: the next wait on it never ends.
        lost = true;
        only_in_window.reset();
        if (!again) {
            SceneRing::Release(packet.slot);
        }
        return true;
    }
    LowLatency::Submitted(input);
    slot.scene = packet.slot;
    slot.frame = frame;
    slot.timed = timestamps && !again;
    const auto showing = std::chrono::steady_clock::now();
    const bool shown = Show(slot, image, generated, input);
    if (copied) {
        waited += std::chrono::steady_clock::now() - showing;
    }
    if (!shown) {
        Recreate(true);
    }
    if (serial) {
        const auto lock = d.LockQueue();
        (void)d.queue.waitIdle(dl);
    }
    if (again) {
        return true;
    }
    markers = packet.header->markers;
    draws = packet.header->draws;
    commands = packet.header->commands;
    cpu += std::chrono::steady_clock::now() - start;
    wait += waited;
    capture_ms += packet.header->capture_ms;
    frames++;
    return true;
}

void Thread::PublishStats() {
    const auto now = std::chrono::steady_clock::now();
    const double seconds = std::chrono::duration<double>(now - published.time).count();
    if (seconds < 0.5 || frames == published.frames) {
        return;
    }
    const double drawn = frames - published.frames;
    const u32 made = generated_frames - published.generated;
    const u32 measured = timed - published.timed;
    const Ms waited = wait - published.wait;
    const u32 game_frames = DebugState.GetFrameNum();
    FrameStats::Publish({
        .fps = (drawn + made) / seconds,
        .game_fps = (game_frames - published.game_frames) / seconds,
        .gpu_ms = measured != 0 ? (gpu_ms - published.gpu_ms) / measured : 0.0,
        .render_ms = (cpu - published.cpu - waited).count() / drawn,
        .wait_ms = waited.count() / drawn,
        .capture_ms = (capture_ms - published.capture_ms) / drawn,
    });
    published = {now, game_frames, frames, generated_frames, timed, cpu, wait, gpu_ms, capture_ms};
}

// RTSS opens only the display adapter that the renderer draws on.
void Thread::KeepOverlayOff() const {
    const vk::PhysicalDeviceProperties gpu = d.gpu.getProperties(d.dispatch);
    KeepOverlayOffOtherAdapters(gpu.vendorID, gpu.deviceID);
}

void Thread::Report() {
    LOG_INFO(Render_Vulkan,
             "GRRport: renderer: {} frames drawn, {} generated, {} captured frames not drawn, {} "
             "captures skipped for want of a slot; render thread {:.3f} ms, GPU {:.3f} ms per "
             "frame, {:.3f} ms of it before the scene, and {:.3f} ms without our work up to the "
             "next frame's; {} mesh draws by {} commands in 1 indirect draw, {} item crosses",
             frames, generated_frames, not_drawn, SceneRing::Skipped(), cpu.count() / frames,
             timed != 0 ? gpu_ms / timed : 0.0, timed != 0 ? before_scene_ms / timed : 0.0,
             timed != 0 ? between_ms / timed : 0.0, draws, commands, markers);
    std::string parts;
    for (u32 i = 0; i + 1 < Timestamps && parts_timed != 0; i++) {
        parts += fmt::format("{}{} {:.2f}", i != 0 ? ", " : "",
                             CrashCatcher::Name(static_cast<CrashCatcher::Part>(i)),
                             part_ms[i] / parts_timed);
    }
    LOG_INFO(Render_Vulkan, "GRRport: GPU ms by part, in {} frames: {}", parts_timed, parts);
    parts.clear();
    for (size_t i = 0; i < StepNames.size() && parts_timed != 0; i++) {
        parts +=
            fmt::format("{}{} {:.2f}", i != 0 ? ", " : "", StepNames[i], step_ms[i] / parts_timed);
    }
    LOG_INFO(Render_Vulkan,
             "GRRport: GPU ms within the parts: {}; both far shadow maps drawn in {} of {} frames",
             parts, both_far, frames);
    LOG_INFO(Render_Vulkan, "GRRport: {}", LowLatency::Report());
    if (FrameGeneration::Active()) {
        FrameGeneration::Report();
    }
    // An overlay can enter the process after the renderer started.
    KeepOverlayOff();
    const Meshes::Stats m = Meshes::TakeStats();
    memory->Refresh(frame);
    constexpr double Mb = 1.0 / (1 << 20);
    LOG_INFO(Render_Vulkan,
             "GRRport: meshes: {} resident ({:.1f} of {} MB of positions, {:.1f} of {} MB of "
             "indices), {} "
             "uploaded since the last report ({:.1f} MB), {} waiting ({:.1f} MB); not taken: {} "
             "without data, {} in other formats, {} with bad indices, {} without room, {} with a "
             "resident serial, {} without texture coordinates, {} without normals, {} "
             "with colours in other formats (drawn white); {} padding indices; {} skinned, {} "
             "drawn without their skin; renderer memory {:.0f} MB",
             m.resident, m.vertex_bytes * Mb, m.vertex_pool_bytes >> 20, m.index_bytes * Mb,
             m.index_pool_bytes >> 20, m.uploaded, m.uploaded_bytes * Mb, m.waiting,
             m.waiting_bytes * Mb, m.no_data, m.other_format, m.bad_indices, m.no_room,
             m.collisions, m.no_texcoord, m.no_normal, m.other_colour, m.padding, m.skinned,
             m.bad_skin, memory->DeviceBudget().own * Mb);
    const Textures::Stats t = Textures::TakeStats();
    LOG_INFO(Render_Vulkan,
             "GRRport: textures: {} of {} resident ({:.1f} MB of images), {} uploaded since the "
             "last "
             "report ({:.1f} MB), {} waiting ({:.1f} MB); not taken: {} without memory, {} not 2D, "
             "{} in other formats or tilings, {} past their memory, {} without room, {} with a "
             "resident serial; {} copies of run-time textures after {} checks; {} movie frames in "
             "{:.2f} ms each, {:.2f} at most; quality {} for a limit of {} MB, {} without their "
             "first levels ({:.1f} MB in system memory)",
             t.resident, t.descriptors - 1, t.image_bytes * Mb, t.uploaded, t.uploaded_bytes * Mb,
             t.waiting, t.waiting_bytes * Mb, t.no_data, t.not_2d, t.unsupported, t.past_memory,
             t.no_room, t.collisions, t.runtime_copies, t.runtime_checks, t.movie_frames,
             t.movie_ms / std::max(t.movie_frames, 1u), t.longest_movie_ms, t.quality,
             t.limit_bytes >> 20, t.reduced, t.saved_bytes * Mb);
    frames = generated_frames = 0;
    not_drawn = 0;
    cpu = wait = {};
    gpu_ms = before_scene_ms = between_ms = capture_ms = 0.0;
    part_ms = {};
    step_ms = {};
    both_far = 0;
    timed = parts_timed = 0;
    published = {.time = std::chrono::steady_clock::now(), .game_frames = DebugState.GetFrameNum()};
}

void Thread::Run() {
    Common::SetCurrentThreadName("GRRport Render");
    const bool ready = StartError::Run([this] { return Init(); }, start_step);
    g_starting = false;
    g_starting.notify_all();
    if (!ready) {
        Window::Fail("The game could not start its graphics. Update your graphics driver. The log "
                     "names what is missing.");
        return;
    }
    LogOverlays();
    KeepOverlayOff();
    u64 seen = 0;
    while (!lost) {
        // The newest scene is taken once the GPU has room for it, not before, and frame generation
        // has copied what the GPU is done with: the scene would age in that wait.
        Await(slots[next_slot]);
        for (u32 i = 0; i < slot_count; i++) {
            const vk::Fence done = slots[(next_slot + i) % slot_count].done;
            if (d.device.getFenceStatus(done, d.dispatch) == vk::Result::eSuccess) {
                FrameGeneration::WaitPresents(done);
            }
        }
        SceneRing::Packet packet;
        LowLatency::BeforeTake();
        const bool taken = SceneRing::Take(seen, packet);
        LowLatency::AfterTake();
        if (!taken) {
            // Paused with F9 the game publishes nothing.
            Frame({.slot = SceneRing::Slots});
            continue;
        }
        not_drawn += packet.frame - seen - 1;
        seen = packet.frame;
        // Read before Frame, which may hand the slot back.
        const Scene::Header& header = *packet.header;
        const Scene::Capacities wanted =
            header.layout.size == ring_layout.size ? Wanted(header) : ring_layout.size;
        // A frame that found a room full is not drawn once the ring has grown: the frame before
        // stays on screen, and the next frames have the room. A captured one is drawn as it is.
        if (header.full != 0 && header.capture == 0 && GrowRing(wanted)) {
            SceneRing::Release(packet.slot);
            continue;
        }
        // The game captures a frame once: that one waits until the window, minimised, is back.
        bool drawn = Frame(packet);
        while (!drawn && !lost && header.capture != 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            drawn = Frame(packet);
        }
        if (!drawn) {
            SceneRing::Release(packet.slot);
        }
        GrowRing(wanted);
        PublishStats();
        if (frames >= ReportFrames) {
            Report();
        }
    }
    CrashCatcher::Report(d);
    Window::Fail("The graphics card stopped responding, so the game has to close. Progress since "
                 "the last save is lost.");
}

} // namespace

void WaitUntilReady() {
    g_starting.wait(true);
}

void Start() {
    g_starting = true;
    std::thread([] {
        static Thread thread;
        thread.Run();
    }).detach();
}

} // namespace GrrPort::Grr::Renderer
