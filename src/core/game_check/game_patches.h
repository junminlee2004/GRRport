// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <string>
#include <string_view>
#include <vector>

#include "common/types.h"

// Which of the built-in Gravity Rush Remastered patches apply. The launcher's settings decide for
// every patch, whatever the patch file's isEnabled flags say.
namespace GrrPort::GamePatches {

/// Keeps the game at its 60 fps speed at any other frame rate; FrameRateLua adds its Lua half.
inline constexpr std::string_view HighFrameRatePatch = "High frame rate fixes (READ NOTES)";

struct FrameRate {
    u32 fps;
    /// The patch for this rate, empty for the game's own 60.
    std::string_view patch;
};

/// Each rate's patch runs with the vblank at that rate: the game draws a frame per vblank.
inline constexpr std::array FrameRates{
    FrameRate{30, HighFrameRatePatch},
    FrameRate{40, HighFrameRatePatch},
    FrameRate{60, ""},
    FrameRate{90, HighFrameRatePatch},
    FrameRate{120, HighFrameRatePatch},
    FrameRate{144, HighFrameRatePatch},
    FrameRate{165, HighFrameRatePatch},
    FrameRate{180, HighFrameRatePatch},
    FrameRate{240, HighFrameRatePatch},
    FrameRate{360, HighFrameRatePatch},
    FrameRate{480, HighFrameRatePatch},
    FrameRate{500, HighFrameRatePatch},
    FrameRate{720, HighFrameRatePatch},
    FrameRate{1000, HighFrameRatePatch},
};

/// The game's own rate, which the launcher starts on.
inline constexpr u32 OwnFrameRate = 60;

struct Aspect {
    std::string_view name;
    /// The category of the aspect's resolution patches, one for each render size but the game's
    /// own 16:9 1080p.
    std::string_view category;
    float ratio;
};

inline constexpr std::array Aspects{
    Aspect{"16:9", "Resolution/No upscaling/16:9", 16.0f / 9.0f},
    Aspect{"4:3", "Resolution/No upscaling/4:3", 4.0f / 3.0f},
    Aspect{"3:2", "Resolution/No upscaling/3:2", 3.0f / 2.0f},
    Aspect{"16:10", "Resolution/No upscaling/16:10", 16.0f / 10.0f},
    Aspect{"21:10", "Resolution/No upscaling/Ultrawide 21:10", 21.0f / 10.0f},
    Aspect{"21:9", "Resolution/No upscaling/Ultrawide 21:9", 7.0f / 3.0f},
    Aspect{"2.39:1", "Resolution/No upscaling/Ultrawide 2.39:1", 2.39f},
    Aspect{"32:10", "Resolution/No upscaling/Super ultrawide 32:10", 32.0f / 10.0f},
    Aspect{"32:9", "Resolution/No upscaling/Super ultrawide 32:9", 32.0f / 9.0f},
};

struct RenderSize {
    std::string_view name;
    /// The height of the size's patches for 16:9 and the wider aspects.
    u32 lines;
    /// The width of the size's 16:9 patch, which the narrower aspects' patches keep.
    u32 columns;
};

inline constexpr std::array RenderSizes{
    RenderSize{"544p", 544, 968},    RenderSize{"720p", 720, 1280},   RenderSize{"900p", 900, 1600},
    RenderSize{"1080p", 1080, 1920}, RenderSize{"1440p", 1440, 2560}, RenderSize{"4K", 2160, 3840},
    RenderSize{"5K", 2880, 5120},    RenderSize{"8K", 4320, 7680},
};

/// The render size setting that takes NearestSize to the monitor at each start.
inline constexpr std::string_view AutomaticSize = "auto";

/// The render size whose picture of the aspect is nearest in height to the one that fills a
/// monitor of width x height pixels.
const RenderSize& NearestSize(std::string_view aspect, u32 width, u32 height);

struct Picture {
    u32 width;
    u32 height;
};

/// The picture the game draws at the aspect and render size named.
Picture PictureOf(std::string_view aspect, const std::string& size);

/// Online play is always on, with these servers, whatever the config files say.
inline constexpr std::string_view ShadNetServer = "srv.shadps4.net:31313";
inline constexpr std::string_view ShadNetWebApiServer = "http://srv.shadps4.net:31315";
inline constexpr int P2pPort = 3658;
inline constexpr std::string_view ShadNetSignUp = "https://shadps4.net/shadnet/register/";
inline constexpr std::string_view ShadNetTrophies = "https://shadnet.shadps4.net/#/trophies";

struct Extra {
    std::string name;
    /// The patch file's own flag.
    bool listed_on;
};

/// The patches the Cheats & extras tab lists, in the patch file's order: all but the frame rate
/// and resolution patches.
std::vector<Extra> Extras();

/// Whether the built-in patch named name, of category category, applies. listed_on is its flag in
/// the patch file.
bool IsEnabled(std::string_view name, std::string_view category, bool listed_on);

/// After the game's own settings load: sets the vblank to the chosen frame rate's, raises the
/// extra direct memory to what the chosen resolution's patch needs, and turns online play on.
void ApplySettings();

} // namespace GrrPort::GamePatches
