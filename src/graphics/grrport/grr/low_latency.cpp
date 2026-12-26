// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <shared_mutex>
#include <utility>

#include <fmt/format.h>

#include "common/logging/log.h"
#include "common/memory_patcher.h"
#include "common/thread.h"
#include "core/game_check/game_patches.h"
#include "core/port_settings.h"
#include "graphics/grrport/gpu_features.h"
#include "graphics/grrport/grr/low_latency.h"
#include "graphics/grrport/hooks.h"

namespace GrrPort::Grr::LowLatency {

namespace {

using Clock = std::chrono::steady_clock;
using Mode = Settings::LowLatency;

// The semaphore FUN_005f8ef0, the main thread's loop, waits on for its DrawThread (FUN_00400780) to
// end a frame.
constexpr u64 DrawSemaphore = 0x21787c8;

// Universal: the delay leaves the frames this much of their wait for the draw thread, which the
// changes in their own lengths take up. It follows the least of the last SlackFrames frames.
constexpr Clock::duration Margin = std::chrono::microseconds{1500};
constexpr u32 SlackFrames = 8;

// A vblank, or the driver's sleep, that takes longer than this lets the frame start anyway.
constexpr std::chrono::milliseconds LongestWait{100};

// A GPU that shares its memory with the CPU: the game's frames nobody would see take a good part of
// the memory's speed from the ones it draws. While it is the slower side, the game makes the GPU's
// time for a frame, the middle of the last TurnFrames, in steps of at most its own 1/60 s, the last
// of them ready when the render thread takes the next scene. The steps are even, as the game counts
// each frame by the mean of its last 32.
constexpr double LongestStep = 1.0 / 60.0;
constexpr Clock::duration TurnMargin = std::chrono::milliseconds{4};
constexpr u32 TurnFrames = 8;

const Device* g_device = nullptr;
std::atomic<Mode> g_mode{Mode::Off};

vk::PhysicalDevicePresentIdFeaturesKHR g_present_id{.presentId = true};
vk::PhysicalDeviceAntiLagFeaturesAMD g_anti_lag{.antiLag = true};

// Reflex's sleep and markers name the swapchain, which the render thread replaces.
std::shared_mutex g_swapchain_mutex;
vk::SwapchainKHR g_swapchain;
vk::Semaphore g_sleep;
u64 g_sleep_value = 0;

// The vblanks that took a flip, which the frames' starts wait for.
std::mutex g_vblank_mutex;
std::condition_variable g_vblank_cv;
u64 g_vblanks = 0;

// The render thread's turns: when it last took a scene, whether it waits for one, whether the last
// was only 2D, how long the last ones kept it, and how long the game's last frames took from their
// input to their scene.
std::atomic<bool> g_takes_turns{false};
std::mutex g_turn_mutex;
std::condition_variable g_turn_cv;
Clock::time_point g_took = Clock::now();
bool g_idle = true;
bool g_loading = true;
std::array<Clock::duration, TurnFrames> g_busy{};
std::array<Clock::duration, TurnFrames> g_lead{};
u32 g_turn = 0;
u32 g_scene = 0;

// The game's main thread's own. g_slack holds the waits that Universal's delay could have taken.
thread_local bool t_main = false;
bool g_started = false;
u64 g_started_vblank = 0;
Frame g_frame;
double g_steps = 1.0;
Clock::time_point g_planned;
bool g_waiting = false;
Clock::time_point g_wait_start;
Clock::duration g_delay{};
std::array<Clock::duration, SlackFrames> g_slack{};
u32 g_slack_next = 0;

// The frame the main thread hands to the draw thread, which it gives no other until that ends.
std::mutex g_frames_mutex;
Frame g_handed;
// The frames of the scenes the draw thread published, with the scenes' numbers.
std::array<std::pair<u64, Frame>, 16> g_published{};

// The last frame the render thread drew.
u64 g_drawn = 0;

// For the report: frames, and their times in nanoseconds.
std::atomic<u64> g_starts{0};
Clock::time_point g_reported = Clock::now();
std::atomic<u64> g_vblank_ns{0};
std::atomic<u64> g_sleep_ns{0};
std::atomic<u64> g_draw_ns{0};
std::atomic<u64> g_presents{0};
std::atomic<u64> g_input_ns{0};

u64 Nanoseconds(Clock::duration duration) {
    return static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(duration).count());
}

bool IsDrawSemaphore(u32 semaphore) {
    return MemoryPatcher::g_eboot_address != 0 &&
           semaphore == *reinterpret_cast<const u32*>(MemoryPatcher::g_eboot_address +
                                                      DrawSemaphore - Hooks::CodeBase);
}

Mode Current() {
    return g_mode.load(std::memory_order_relaxed);
}

void Marker(vk::LatencyMarkerNV marker, u64 frame) {
    if (frame == 0 || Current() != Mode::Reflex) {
        return;
    }
    std::shared_lock lock{g_swapchain_mutex};
    if (g_swapchain) {
        g_device->device.setLatencyMarkerNV(g_swapchain, {.presentID = frame, .marker = marker},
                                            g_device->dispatch);
    }
}

// The driver signals the semaphore when the frame should start.
void ReflexSleep() {
    std::shared_lock lock{g_swapchain_mutex};
    if (!g_swapchain) {
        return;
    }
    const u64 value = ++g_sleep_value;
    if (g_device->device.latencySleepNV(g_swapchain, {.signalSemaphore = g_sleep, .value = value},
                                        g_device->dispatch) != vk::Result::eSuccess) {
        return;
    }
    const vk::SemaphoreWaitInfo wait{
        .semaphoreCount = 1,
        .pSemaphores = &g_sleep,
        .pValues = &value,
    };
    (void)g_device->device.waitSemaphores(wait, Nanoseconds(LongestWait), g_device->dispatch);
}

void AntiLag(vk::AntiLagStageAMD stage, u64 frame) {
    const vk::AntiLagPresentationInfoAMD presentation{.stage = stage, .frameIndex = frame};
    g_device->device.antiLagUpdateAMD(
        {.mode = vk::AntiLagModeAMD::eOn, .maxFPS = 0, .pPresentationInfo = &presentation},
        g_device->dispatch);
}

// The rank-th shortest of the last frames' times. A stall, which puts two of them out of line, does
// not decide.
Clock::duration Ranked(std::array<Clock::duration, TurnFrames> times, u32 rank) {
    std::ranges::nth_element(times, times.begin() + rank);
    return times[rank];
}

// The main thread holds the frame it is about to start for its step, unless the render thread
// waits.
void AwaitTurn() {
    using Seconds = std::chrono::duration<double>;
    const Clock::time_point start = Clock::now();
    {
        std::unique_lock lock{g_turn_mutex};
        const double busy = Seconds{Ranked(g_busy, TurnFrames / 2)}.count();
        // Fewer steps only well below the limit, so that their number does not swing at it.
        if (busy > g_steps * LongestStep || busy < (g_steps - 1) * LongestStep * 0.9) {
            g_steps = std::max(1.0, std::ceil(busy / LongestStep));
        }
        const double step = busy / g_steps;
        // The game loads by the frame: those of its loading screens go on at once.
        if (step > 0.0 && !g_loading) {
            // From the time meant for the last frame: threads wake a little late.
            g_planned = std::max(g_planned, start - std::chrono::microseconds{16'667});
            const Seconds due{g_took - g_planned + Ranked(g_busy, 2) -
                              Ranked(g_lead, TurnFrames - 3) - TurnMargin};
            // How far a step on is from the due time, or from one a number of steps from it. Far
            // off, as after a stall, it is made up for at once, else by quarters.
            const double off = std::remainder(step - due.count(), step);
            const Seconds wait{step - (std::abs(off) > step / 4.0 ? off : off / 4.0)};
            g_planned += std::chrono::duration_cast<Clock::duration>(wait);
            g_turn_cv.wait_until(lock, g_planned, [] { return g_idle; });
            g_planned = std::min(g_planned, Clock::now());
        }
    }
    g_sleep_ns.fetch_add(Nanoseconds(Clock::now() - start), std::memory_order_relaxed);
}

// The main thread starts a frame at a vblank that took a flip since the last start, or at once when
// one did, then sleeps as the mode does. Without low latency it only notes the time.
void StartFrame(bool input) {
    g_started = true;
    const Mode mode = Current();
    if (g_takes_turns) {
        AwaitTurn();
    }
    if (mode != Mode::Off) {
        const Clock::time_point start = Clock::now();
        {
            std::unique_lock lock{g_vblank_mutex};
            g_vblank_cv.wait_for(lock, LongestWait, [] { return g_vblanks != g_started_vblank; });
            g_started_vblank = g_vblanks;
        }
        const Clock::time_point vblank = Clock::now();
        if (mode == Mode::Universal && g_delay > Clock::duration::zero()) {
            Common::AccurateSleep(std::chrono::duration_cast<std::chrono::nanoseconds>(g_delay),
                                  nullptr, false);
        } else if (mode == Mode::Reflex) {
            ReflexSleep();
        } else if (mode == Mode::AntiLag2) {
            AntiLag(vk::AntiLagStageAMD::eInput, g_frame.number + 1);
        }
        g_vblank_ns.fetch_add(Nanoseconds(vblank - start), std::memory_order_relaxed);
        g_sleep_ns.fetch_add(Nanoseconds(Clock::now() - vblank), std::memory_order_relaxed);
    }
    g_frame = {g_frame.number + 1, Clock::now()};
    Marker(vk::LatencyMarkerNV::eSimulationStart, g_frame.number);
    if (input) {
        Marker(vk::LatencyMarkerNV::eInputSample, g_frame.number);
    }
    g_starts.fetch_add(1, std::memory_order_relaxed);
}

// Universal: the frame waited for the draw thread; the next starts later by the least of the last
// frames' delays and waits, less the margin, within most of a frame.
void Follow(Clock::duration waited) {
    g_slack[g_slack_next] = g_delay + waited;
    g_slack_next = (g_slack_next + 1) % SlackFrames;
    const Clock::duration least = *std::ranges::min_element(g_slack);
    const u32 frame_rate = std::max(Settings::Get().game.frame_rate, 1u);
    const Clock::duration longest = std::chrono::duration_cast<Clock::duration>(
        std::chrono::nanoseconds{750'000'000 / frame_rate});
    g_delay = std::clamp(least - Margin, Clock::duration::zero(), longest);
}

const char* Name(Mode mode) {
    switch (mode) {
    case Mode::Reflex:
        return "NVIDIA Reflex";
    case Mode::AntiLag2:
        return "AMD Anti-Lag 2";
    case Mode::Universal:
        return "Universal";
    default:
        return "off";
    }
}

template <typename Features>
void Chain(vk::PhysicalDeviceFeatures2& features, Features& added) {
    added.pNext = features.pNext;
    features.pNext = &added;
}

} // namespace

void ExtendDevice(const Device& device, std::vector<const char*>& extensions,
                  vk::PhysicalDeviceFeatures2& features,
                  vk::PhysicalDeviceVulkan12Features& features12) {
    const Mode chosen = Settings::Get().graphics.low_latency;
    if (!RunsLowLatency(device.gpu, device.dispatch, chosen)) {
        LOG_WARNING(Render_Vulkan, "GRRport: low latency is off: the GPU lacks {}", Name(chosen));
        return;
    }
    if (chosen == Mode::Reflex) {
        extensions.push_back(VK_NV_LOW_LATENCY_2_EXTENSION_NAME);
        extensions.push_back(VK_KHR_PRESENT_ID_EXTENSION_NAME);
        features12.timelineSemaphore = true;
        Chain(features, g_present_id);
    } else if (chosen == Mode::AntiLag2) {
        extensions.push_back(VK_AMD_ANTI_LAG_EXTENSION_NAME);
        Chain(features, g_anti_lag);
    }
    g_mode = chosen;
}

void Start(const Device& device) {
    g_device = &device;
    if (Current() == Mode::Reflex) {
        const vk::SemaphoreTypeCreateInfo type{.semaphoreType = vk::SemaphoreType::eTimeline};
        const auto [result, semaphore] =
            device.device.createSemaphore({.pNext = &type}, nullptr, device.dispatch);
        if (result != vk::Result::eSuccess) {
            LOG_ERROR(Render_Vulkan, "GRRport: Reflex has no semaphore: {}", vk::to_string(result));
            g_mode = Mode::Off;
        }
        g_sleep = semaphore;
    }
    LOG_INFO(Render_Vulkan, "GRRport: low latency is {}", Name(Current()));
    // The drivers' modes pace the frames themselves, and at the game's own rate its scripts count
    // the frames.
    g_takes_turns = (Current() == Mode::Off || Current() == Mode::Universal) &&
                    PortSettings.GetVblankFrequency() > GamePatches::OwnFrameRate &&
                    device.gpu.getProperties(device.dispatch).deviceType ==
                        vk::PhysicalDeviceType::eIntegratedGpu;
}

bool On() {
    return Current() != Mode::Off;
}

bool TakesTurns() {
    return g_takes_turns;
}

void BeforeTake() {
    {
        std::scoped_lock lock{g_turn_mutex};
        g_busy[g_turn++ % g_busy.size()] = Clock::now() - g_took;
        g_idle = true;
    }
    g_turn_cv.notify_all();
}

void AfterTake() {
    {
        std::scoped_lock lock{g_turn_mutex};
        g_took = Clock::now();
        g_idle = false;
    }
    g_turn_cv.notify_all();
}

void OnFlipVblank() {
    if (!On()) {
        return;
    }
    {
        std::scoped_lock lock{g_vblank_mutex};
        g_vblanks++;
    }
    g_vblank_cv.notify_all();
}

void BeforeInput() {
    if (t_main && !g_started) {
        StartFrame(true);
    }
}

void BeforeWait(u32 semaphore) {
    if (!IsDrawSemaphore(semaphore)) {
        return;
    }
    t_main = true;
    // A frame that read no pad starts here, so that it waits for the vblank all the same.
    if (!g_started) {
        StartFrame(false);
    }
    g_started = false;
    g_waiting = true;
    g_wait_start = Clock::now();
}

void AfterWait(u32 semaphore) {
    if (!t_main || !g_waiting || !IsDrawSemaphore(semaphore)) {
        return;
    }
    g_waiting = false;
    const Clock::duration waited = Clock::now() - g_wait_start;
    g_draw_ns.fetch_add(Nanoseconds(waited), std::memory_order_relaxed);
    {
        std::scoped_lock lock{g_frames_mutex};
        g_handed = g_frame;
    }
    Marker(vk::LatencyMarkerNV::eSimulationEnd, g_frame.number);
    if (Current() == Mode::Universal) {
        Follow(waited);
    }
}

void Publishes(u64 frame, bool scene) {
    Frame handed;
    {
        std::scoped_lock lock{g_frames_mutex};
        handed = g_handed;
        g_published[frame % g_published.size()] = {frame, handed};
    }
    {
        std::scoped_lock lock{g_turn_mutex};
        g_lead[g_scene++ % g_lead.size()] = Clock::now() - handed.input;
        g_loading = !scene;
    }
    Marker(vk::LatencyMarkerNV::eRendersubmitStart, handed.number);
}

Frame FrameOf(u64 frame) {
    std::scoped_lock lock{g_frames_mutex};
    const auto& [published, game_frame] = g_published[frame % g_published.size()];
    // A present's id must be larger than the last one's.
    if (published != frame || game_frame.number <= g_drawn) {
        return {};
    }
    g_drawn = game_frame.number;
    return game_frame;
}

bool ReflexSwapchain() {
    return Current() == Mode::Reflex;
}

void SwapchainMade(vk::SwapchainKHR swapchain) {
    if (!ReflexSwapchain()) {
        return;
    }
    std::unique_lock lock{g_swapchain_mutex};
    g_swapchain = swapchain;
    const vk::Result result = g_device->device.setLatencySleepModeNV(
        swapchain, {.lowLatencyMode = true, .lowLatencyBoost = false, .minimumIntervalUs = 0},
        g_device->dispatch);
    if (result != vk::Result::eSuccess) {
        LOG_ERROR(Render_Vulkan, "GRRport: Reflex's sleep mode failed: {}", vk::to_string(result));
    }
}

void SwapchainGone() {
    std::unique_lock lock{g_swapchain_mutex};
    g_swapchain = nullptr;
}

u64 PresentId(const Frame& frame) {
    return ReflexSwapchain() ? frame.number : 0;
}

void Submitted(const Frame& frame) {
    Marker(vk::LatencyMarkerNV::eRendersubmitEnd, frame.number);
}

void BeforePresent(const Frame& frame) {
    if (frame.number == 0) {
        return;
    }
    Marker(vk::LatencyMarkerNV::ePresentStart, frame.number);
    if (Current() == Mode::AntiLag2) {
        AntiLag(vk::AntiLagStageAMD::ePresent, frame.number);
    }
}

void AfterPresent(const Frame& frame) {
    if (frame.number == 0) {
        return;
    }
    Marker(vk::LatencyMarkerNV::ePresentEnd, frame.number);
    g_presents.fetch_add(1, std::memory_order_relaxed);
    g_input_ns.fetch_add(Nanoseconds(Clock::now() - frame.input), std::memory_order_relaxed);
}

std::string Report() {
    const auto take = [](std::atomic<u64>& value) {
        return static_cast<double>(value.exchange(0, std::memory_order_relaxed));
    };
    const Clock::time_point now = Clock::now();
    const std::chrono::duration<double> since = now - std::exchange(g_reported, now);
    const double frames = std::max(take(g_starts), 1.0);
    const double starts = frames * 1e6;
    const double presents = std::max(take(g_presents), 1.0) * 1e6;
    const double vblank = take(g_vblank_ns);
    const double sleep = take(g_sleep_ns);
    const double draw = take(g_draw_ns);
    return fmt::format("low latency {}: {:.0f} of the game's frames a second, {:.2f} ms from a "
                       "frame's input to its present; the vblank {:.2f} ms, the sleep {:.2f} ms, "
                       "the draw thread {:.2f} ms",
                       Name(Current()), frames / since.count(), take(g_input_ns) / presents,
                       vblank / starts, sleep / starts, draw / starts);
}

} // namespace GrrPort::Grr::LowLatency
