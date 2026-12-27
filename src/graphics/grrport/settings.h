// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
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
    /// Leaning the pad steers a gravity slide, as the left stick does.
    bool slide_motion = false;
    /// The button prompts: "auto" shows those of the device used last, first those of player 1's
    /// pad, "playstation" the game's own, and "xbox", "switch", "steamdeck", "steamcontroller" and
    /// "keyboard" the pack of that name.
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
    Lowest,
    Off,
};

/// The upscaler. With one on, the scene draws at the render size over the quality's ratio and the
/// upscaler fills the render size.
enum class Upscaler : u32 {
    Off,
    Fsr3,
    Fsr4,
    Dlss,
    Xess,
    Sgsr2,
    Fsr1,
};

/// Whether the upscaler replaces the game's antialiasing. FSR 1 scales up the antialiased picture.
constexpr bool ReplacesAntialiasing(Upscaler upscaler) {
    return upscaler != Upscaler::Off && upscaler != Upscaler::Fsr1;
}

enum class UpscaleQuality : u32 {
    Native,
    Quality,
    Balanced,
    Performance,
    UltraPerformance,
};

/// The render size's width and height over the scene's for the quality.
constexpr float UpscaleRatio(UpscaleQuality quality) {
    constexpr float Ratios[] = {1.0f, 1.5f, 1.7f, 2.0f, 3.0f};
    return Ratios[static_cast<u32>(quality)];
}

/// The scene's size along a side of output pixels at ratio (UpscaleRatio): the output over the
/// ratio, rounded up if round_up is true, as XeSS takes it, else to the nearest, and at least 1.
inline u32 SceneSize(u32 output, float ratio, bool round_up) {
    const float exact = static_cast<float>(output) / ratio;
    return std::max(1u, static_cast<u32>(round_up ? std::ceil(exact) : std::round(exact)));
}

/// What makes the frame between each two of the game's. FSR 3.1.6 takes derivatives in compute
/// shaders; where the device lacks them, FSR 3.1.4 runs.
enum class FrameGeneration : u32 {
    Off,
    Fsr314,
    Fsr316,
};

/// How the game's frames keep their latency low. Each starts its frame at the vblank before the
/// game reads the pad; Reflex and Anti-Lag 2 add their drivers' sleep there, and Universal delays
/// the start by the time the last frames waited for the game's draw thread.
enum class LowLatency : u32 {
    Off,
    Reflex,
    AntiLag2,
    Universal,
};

/// The choices of Graphics::upscale_sharpening, from none, UpscaleSharpeningStep apart.
inline constexpr u32 UpscaleSharpeningStep = 5;
inline constexpr std::array<u32, 21> UpscaleSharpeningLevels{
    0, 5, 10, 15, 20, 25, 30, 35, 40, 45, 50, 55, 60, 65, 70, 75, 80, 85, 90, 95, 100};

/// The choices of Graphics::ambient_occlusion, in the order the launchers list them.
inline constexpr std::array<Quality, 3> OcclusionQualities{Quality::Original, Quality::Medium,
                                                           Quality::Off};
/// The choices of Graphics::anisotropic_filtering.
inline constexpr std::array<u32, 5> AnisotropyLevels{0, 2, 4, 8, 16};
/// The choices of Graphics::near_environment_detail and character_detail, within the range the
/// game's own debug menu gives them, and of object_distance.
inline constexpr std::array<u32, 7> DetailLevels{25, 50, 75, 100, 150, 200, 250};
/// The choices of Graphics::far_environment_detail: the game's own range first.
inline constexpr std::array<u32, 4> FarDetailLevels{100, 150, 200, 400};
/// The choices of Graphics::pedestrian_density, in the order the launchers list them.
inline constexpr std::array<Quality, 3> PedestrianDensities{Quality::Original, Quality::Low,
                                                            Quality::Lowest};
/// The choices of Graphics::field_of_view, from the narrowest.
inline constexpr std::array<u32, 15> FieldOfViewLevels{80,  85,  90,  95,  100, 105, 110, 115,
                                                       120, 125, 130, 135, 140, 145, 150};
/// The choices of Graphics::screen_shake.
inline constexpr std::array<u32, 11> ScreenShakeLevels{0, 10, 20, 30, 40, 50, 60, 70, 80, 90, 100};

/// What the renderer draws and how finely. Every one takes effect while the game runs, but for the
/// object distance, the pedestrian density, the upscaler, the frame generation and the low latency.
struct Graphics {
    /// The sun's shadow maps: Original 2048 texels a side, Medium 1536, Low 512, Lowest 128, High
    /// 4096 and Max 6144; Off draws none. Lowest also leaves out the shadows of small and distant
    /// objects.
    Quality shadows{Quality::Original};
    /// An OcclusionQualities entry: Medium computes it at half the scene's size.
    Quality ambient_occlusion{Quality::Original};
    bool depth_of_field{true};
    bool bloom{true};
    bool antialiasing{true};
    /// The world's ink lines and the contours of the characters and enemies.
    bool outlines{true};
    /// What bends the picture behind it: heat, shock waves and gravity fields. Without it their
    /// draws are left out.
    bool distortion{true};
    /// Particles and effects draw at half the scene's size and blend into it.
    bool half_resolution_particles{false};
    /// The scene's textures' anisotropic filtering, an AnisotropyLevels entry: 0 off, else the
    /// most samples.
    u32 anisotropic_filtering{16};
    /// How far the world's models and the characters keep their finer levels of detail, in percent
    /// of the game's distances, DetailLevels entries.
    u32 near_environment_detail{100};
    u32 character_detail{100};
    /// How far from a district its detailed models take over from the simple ones, in percent of
    /// the game's range, a FarDetailLevels entry. Districts take it as they load.
    u32 far_environment_detail{100};
    /// How far away the game shows people, props, their effects, gems and elevators, in percent of
    /// its distances, a DetailLevels entry. It takes effect at the next start.
    u32 object_distance{100};
    /// How many people each street has, a PedestrianDensities entry: Low half as many as the game,
    /// Lowest a quarter. It takes effect at the next start, as a street keeps the people it has.
    Quality pedestrian_density{Quality::Original};
    /// The field of view of the player's cameras, in percent of the game's own, a
    /// FieldOfViewLevels entry. Presets leave it.
    u32 field_of_view{100};
    /// How far the camera shakes, in percent of the game's own shake, a ScreenShakeLevels entry.
    /// The pad's rumble stays. Presets leave it.
    u32 screen_shake{100};
    /// The upscaler, which the renderer reads when it starts, and its quality. Presets leave them.
    Upscaler upscaler{Upscaler::Off};
    UpscaleQuality upscale_quality{UpscaleQuality::Quality};
    /// How strongly the upscaled picture is sharpened, in percent, an UpscaleSharpeningLevels
    /// entry. 0 leaves the upscaler's picture as it is. Presets leave it.
    u32 upscale_sharpening{0};
    /// The generated frames, which the window shows while it is SDR. The renderer reads it when it
    /// starts. Presets leave it.
    FrameGeneration frame_generation{FrameGeneration::Off};
    /// How the game keeps its latency low, which is off where the GPU lacks the mode. The renderer
    /// reads it when it starts. Presets leave it.
    LowLatency low_latency{LowLatency::Off};

    bool operator==(const Graphics&) const = default;
};

/// A quality preset of the launcher: the passes it sets.
struct Preset {
    std::string_view name;
    Quality shadows;
    Quality ambient_occlusion;
    bool depth_of_field;
    bool bloom;
    bool antialiasing;
    bool outlines;
    bool distortion;
    bool half_resolution_particles;
    u32 anisotropic_filtering;
    /// The distances, in percent of the game's.
    u32 near_environment_detail{100};
    u32 character_detail{100};
    u32 far_environment_detail{100};
    u32 object_distance{100};
    Quality pedestrian_density{Quality::Original};
    /// The aspect and render size the preset also sets, or empty to leave them.
    std::string_view aspect;
    std::string_view render_size;
    /// The device memory for textures, in MB, as Values has it: 0 takes what there is.
    u32 texture_streaming_mb{0};
    /// Also sets VSync off and the gyro fixes of a device held upright.
    bool handheld{false};
};

/// PS4 Original is the game's own.
inline constexpr std::array Presets{
    Preset{.name = "Lowest",
           .shadows = Quality::Off,
           .ambient_occlusion = Quality::Off,
           .depth_of_field = false,
           .bloom = false,
           .antialiasing = false,
           .outlines = false,
           .distortion = false,
           .half_resolution_particles = true,
           .anisotropic_filtering = 0,
           .near_environment_detail = 25,
           .character_detail = 25,
           .object_distance = 25,
           .pedestrian_density = Quality::Lowest,
           .texture_streaming_mb = 2048},
    Preset{.name = "Low",
           .shadows = Quality::Low,
           .ambient_occlusion = Quality::Medium,
           .depth_of_field = false,
           .bloom = true,
           .antialiasing = false,
           .outlines = true,
           .distortion = true,
           .half_resolution_particles = true,
           .anisotropic_filtering = 2,
           .near_environment_detail = 25,
           .character_detail = 25,
           .object_distance = 25,
           .pedestrian_density = Quality::Low,
           .texture_streaming_mb = 2048},
    Preset{.name = "Steam Deck",
           .shadows = Quality::Low,
           .ambient_occlusion = Quality::Medium,
           .depth_of_field = true,
           .bloom = true,
           .antialiasing = false,
           .outlines = true,
           .distortion = true,
           .half_resolution_particles = true,
           .anisotropic_filtering = 4,
           .near_environment_detail = 75,
           .aspect = "16:10",
           .render_size = "720p",
           .texture_streaming_mb = 4096,
           .handheld = true},
    Preset{.name = "Medium",
           .shadows = Quality::Medium,
           .ambient_occlusion = Quality::Medium,
           .depth_of_field = true,
           .bloom = true,
           .antialiasing = true,
           .outlines = true,
           .distortion = true,
           .half_resolution_particles = false,
           .anisotropic_filtering = 8},
    Preset{.name = "PS4 Original",
           .shadows = Quality::Original,
           .ambient_occlusion = Quality::Original,
           .depth_of_field = true,
           .bloom = true,
           .antialiasing = true,
           .outlines = true,
           .distortion = true,
           .half_resolution_particles = false,
           .anisotropic_filtering = 16},
    Preset{.name = "Max",
           .shadows = Quality::Max,
           .ambient_occlusion = Quality::Original,
           .depth_of_field = true,
           .bloom = true,
           .antialiasing = true,
           .outlines = true,
           .distortion = true,
           .half_resolution_particles = false,
           .anisotropic_filtering = 16,
           .near_environment_detail = DetailLevels.back(),
           .character_detail = DetailLevels.back(),
           .far_environment_detail = FarDetailLevels.back(),
           .object_distance = DetailLevels.back()},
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
    /// gives the process, or on an integrated GPU its share of RAM. With less, a discrete GPU's
    /// textures keep fewer mip levels; an integrated GPU's keep them all.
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
