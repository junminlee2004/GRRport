// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <map>
#include <optional>
#include <string>
#include <string_view>

#include "common/types.h"

// GRRport's own settings: how the renderer's window shows and which built-in patches apply. They
// are the GRRport section of the user folder's config.json.
namespace GrrPort::Settings {

enum class VSync : u32 {
    Off,
    DoubleBuffered,
    TripleBuffered,
};

struct Point {
    s32 x;
    s32 y;
};

struct Display {
    bool fullscreen{false};
    /// With fullscreen, switches the monitor to width x height at refresh_rate.
    bool exclusive{false};
    /// A point on the chosen monitor in desktop pixels, or none for the primary monitor.
    std::optional<Point> monitor;
    /// The window's size, or the display mode in exclusive fullscreen.
    u32 width{1280};
    u32 height{720};
    /// In Hz, 0 for the monitor's current rate.
    u32 refresh_rate{0};
    VSync vsync{VSync::TripleBuffered};
    /// HDR10 output where the window takes it: the game's white at hdr_paper_white_nits and its
    /// highlights brighter, up to hdr_peak_nits.
    bool hdr{false};
    u32 hdr_peak_nits{1000};
    u32 hdr_paper_white_nits{200};
};

/// The choices of Display::hdr_peak_nits and hdr_paper_white_nits.
inline constexpr std::array<u32, 7> HdrPeakLevels{400, 600, 800, 1000, 1500, 2000, 4000};
inline constexpr std::array<u32, 8> HdrPaperWhiteLevels{80, 100, 120, 150, 200, 250, 300, 400};

struct Game {
    /// Frames per second: 60 is the game's own rate, the others apply the frame rate patch.
    u32 frame_rate{60};
    /// "16:9", the game's own shape, or the aspect of the patch that reshapes the picture.
    std::string aspect{"16:9"};
    /// The size the game renders at, a GamePatches::RenderSizes name; "1080p" is the game's own.
    std::string render_size{"1080p"};
    /// Extras the player turned on or off, by patch name; the others keep the patch file's flag.
    std::map<std::string, bool> extras;
};

/// An integrated GPU's share of installed RAM when texture streaming takes the budget itself: the
/// RAM beyond what the game's process (a working set of about 4.2 GB) and the system keep, and
/// at least LeastRamShare.
inline constexpr u64 RamReserve = 6_GB;
inline constexpr u64 LeastRamShare = 1_GB;
constexpr u64 RamShare(u64 installed) {
    return installed > RamReserve + LeastRamShare ? installed - RamReserve : LeastRamShare;
}

struct Values {
    Display display;
    Game game;
    /// The device memory GRRport keeps its textures within, in MB; 0 takes the budget the driver
    /// gives the process, or on an integrated GPU its share of RAM. With less, textures keep
    /// fewer mip levels.
    u32 texture_streaming_mb{0};
};

/// Any thread: the settings, read from config.json on first use.
Values Get();

/// Any thread: stores the settings and writes them to config.json, keeping its other sections.
bool Set(const Values& values);

} // namespace GrrPort::Settings
