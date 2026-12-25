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
    /// If automatic_size is true, the window's size, or the display mode in exclusive fullscreen,
    /// is the monitor's desktop mode at each start (Window::DesktopSize); otherwise width x height.
    bool automatic_size{false};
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
    /// The renderer notes how far the GPU gets, for the log when it stops (CrashCatcher).
    bool gpu_crash_catcher{false};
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
    /// GamePatches::AutomaticSize takes the one nearest to the monitor at each start.
    std::string render_size{"1080p"};
    /// The PS Vita version's menus in play, which the PS4's still has.
    bool vita_menus = false;
    /// The button prompts: "auto" shows those of player 1's pad, "playstation" the game's own, and
    /// "xbox", "switch", "steamdeck", "steamcontroller" and "keyboard" the pack of that name.
    std::string button_prompts{"auto"};
    /// Extras the player turned on or off, by patch name; the others keep the patch file's flag.
    std::map<std::string, bool> extras;
};

/// A pass's quality: Original draws it as the game does, the lower ones cost less and show less,
/// and the higher ones the other way round.
enum class Quality : u32 {
    Max,
    High,
    Original,
    Medium,
    Low,
    Off,
};

/// The choices of Graphics::anisotropic_filtering.
inline constexpr std::array<u32, 5> AnisotropyLevels{0, 2, 4, 8, 16};
/// The choices of Graphics::detail_distance, within the range the game's own debug menu gives it.
inline constexpr std::array<u32, 7> DetailLevels{25, 50, 75, 100, 150, 200, 250};
/// The choices of Graphics::field_of_view, from the narrowest.
inline constexpr std::array<u32, 15> FieldOfViewLevels{80,  85,  90,  95,  100, 105, 110, 115,
                                                       120, 125, 130, 135, 140, 145, 150};
/// The choices of Graphics::screen_shake.
inline constexpr std::array<u32, 11> ScreenShakeLevels{0, 10, 20, 30, 40, 50, 60, 70, 80, 90, 100};

/// What the renderer draws and how finely. Every one takes effect while the game runs.
struct Graphics {
    /// The sun's shadow maps: Original 2048 texels a side, Medium 1536, Low 1024, High 4096 and Max
    /// 6144; Off draws none.
    Quality shadows{Quality::Original};
    bool ambient_occlusion{true};
    bool depth_of_field{true};
    bool bloom{true};
    bool antialiasing{true};
    /// The scene's textures' anisotropic filtering, an AnisotropyLevels entry: 0 off, else the
    /// most samples.
    u32 anisotropic_filtering{16};
    /// How far the models keep their finer levels of detail, in percent of the game's distances, a
    /// DetailLevels entry. Presets leave it.
    u32 detail_distance{100};
    /// The field of view of the player's cameras, in percent of the game's own, a
    /// FieldOfViewLevels entry. Presets leave it.
    u32 field_of_view{100};
    /// How far the camera shakes, in percent of the game's own shake, a ScreenShakeLevels entry.
    /// The pad's rumble stays. Presets leave it.
    u32 screen_shake{100};

    bool operator==(const Graphics&) const = default;
};

/// A quality preset of the launcher: the passes it sets.
struct Preset {
    std::string_view name;
    Quality shadows;
    bool ambient_occlusion;
    bool depth_of_field;
    bool bloom;
    bool antialiasing;
    u32 anisotropic_filtering;
    /// The aspect and render size the preset also sets, or empty to leave them.
    std::string_view aspect;
    std::string_view render_size;
    /// Also sets VSync off, the gyro fixes of a device held upright and the texture streaming
    /// budget of a Steam Deck.
    bool handheld{false};
};

/// The texture streaming budget of a handheld preset, in MB.
inline constexpr u32 HandheldStreaming = 4096;

/// From the cheapest to the game's own.
inline constexpr std::array Presets{
    Preset{.name = "Lowest",
           .shadows = Quality::Off,
           .ambient_occlusion = false,
           .depth_of_field = false,
           .bloom = false,
           .antialiasing = false,
           .anisotropic_filtering = 0},
    Preset{.name = "Low",
           .shadows = Quality::Low,
           .ambient_occlusion = false,
           .depth_of_field = false,
           .bloom = true,
           .antialiasing = false,
           .anisotropic_filtering = 2},
    Preset{.name = "Steam Deck",
           .shadows = Quality::Low,
           .ambient_occlusion = true,
           .depth_of_field = true,
           .bloom = true,
           .antialiasing = false,
           .anisotropic_filtering = 4,
           .aspect = "16:10",
           .render_size = "720p",
           .handheld = true},
    Preset{.name = "Medium",
           .shadows = Quality::Medium,
           .ambient_occlusion = true,
           .depth_of_field = true,
           .bloom = true,
           .antialiasing = true,
           .anisotropic_filtering = 8},
    Preset{.name = "PS4 Original",
           .shadows = Quality::Original,
           .ambient_occlusion = true,
           .depth_of_field = true,
           .bloom = true,
           .antialiasing = true,
           .anisotropic_filtering = 16},
};

inline constexpr u32 ProxyPortDefault = 1080;
/// The most characters the launcher's fields take: SOCKS5 carries each in at most 255 bytes.
inline constexpr size_t ProxyTextLongest = 255;

/// The SOCKS5 proxy online play connects through: the shadNet session and the game's web
/// requests. Without a host both connect directly.
struct Proxy {
    std::string host;
    /// 1 to 65535.
    u32 port{ProxyPortDefault};
    /// The account for a proxy that asks for one. Without a username none is offered.
    std::string username;
    std::string password;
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
    Graphics graphics;
    /// The device memory GRRport keeps its textures within, in MB; 0 takes the budget the driver
    /// gives the process, or on an integrated GPU its share of RAM. With less, textures keep
    /// fewer mip levels.
    u32 texture_streaming_mb{0};
    Proxy proxy;
};

/// The settings with the preset's own in place of theirs.
Values WithPreset(Values values, const Preset& preset);

/// The index in Presets of the preset the settings match, or Presets.size() for none.
size_t MatchPreset(const Values& values);

/// Any thread: the settings, read from config.json on first use.
Values Get();

/// Any thread, cheap enough for every frame: the graphics settings in use. A change of config.json
/// by another program, as the launcher beside a running game, is read within a second.
Graphics LiveGraphics();

/// Any thread, cheap enough for every frame: the VSync choice in use.
VSync LiveVSync();

/// Any thread: stores the settings and writes them to config.json, keeping its other sections.
bool Set(const Values& values);

/// The settings in use, with the keys config.json holds them under, on one line.
std::string Describe();

} // namespace GrrPort::Settings
