// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <atomic>
#include <cmath>

#include "core/game_check/game_patches.h"
#include "graphics/grrport/vblank.h"

namespace GrrPort::Vblank {

namespace {

// How far the monitor's rate may be from the frame rate's, as a share of it.
constexpr double Tolerance = 0.01;

std::atomic<double> g_refresh_rate{0.0};
std::atomic<bool> g_synced{false};
std::atomic<bool> g_two_presents{false};

} // namespace

void SetRefreshRate(double rate) {
    g_refresh_rate.store(rate, std::memory_order_relaxed);
}

void SetSynced(bool synced) {
    g_synced.store(synced, std::memory_order_relaxed);
}

void SetTwoPresents(bool two) {
    g_two_presents.store(two, std::memory_order_relaxed);
}

std::chrono::nanoseconds Period(u32 frame_rate) {
    double rate = frame_rate;
    const double refresh = g_refresh_rate.load(std::memory_order_relaxed);
    // At its own rate the game's scripts count frames: at 59.8 Hz the subtitles of a 3 minute movie
    // would end 0.6 s behind its sound. The frame rate patch of the others counts time.
    if (frame_rate != GamePatches::OwnFrameRate && refresh > 0.0 &&
        g_synced.load(std::memory_order_relaxed)) {
        // Two presents a frame leave the renderer every other refresh. A whole number of the game's
        // frames for each of its own keeps them evenly apart.
        const double drawn = refresh / 2.0;
        if (g_two_presents.load(std::memory_order_relaxed) && rate > drawn) {
            rate = drawn * std::floor(rate / drawn + Tolerance);
        }
        // The monitor shows a frame for a whole number of refreshes, or a whole number of frames
        // fall in one refresh.
        const double followed = refresh >= rate ? refresh / std::round(refresh / rate)
                                                : refresh * std::round(rate / refresh);
        if (std::abs(followed - rate) <= rate * Tolerance) {
            rate = followed;
        }
    }
    return std::chrono::nanoseconds{std::llround(1e9 / rate)};
}

} // namespace GrrPort::Vblank
