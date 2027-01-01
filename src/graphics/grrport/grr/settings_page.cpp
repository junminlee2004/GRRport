// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <SDL3/SDL_events.h>

#include "common/logging/log.h"
#include "core/game_check/game_patches.h"
#include "core/prompt_packs/prompt_packs.h"
#include "core/recompiled/recompiled.h"
#include "graphics/grrport/gpu_features.h"
#include "graphics/grrport/grr/hud.h"
#include "graphics/grrport/grr/menu_mouse.h"
#include "graphics/grrport/grr/pause_menu.h"
#include "graphics/grrport/grr/screen.h"
#include "graphics/grrport/grr/settings_page.h"
#include "graphics/grrport/grr/settings_picture.h"
#include "graphics/grrport/grr/texts.h"
#include "graphics/grrport/hooks.h"
#include "graphics/grrport/settings.h"
#include "graphics/grrport/window.h"
#include "input/input_handler.h"

namespace GrrPort::Grr::SettingsPage {

namespace {

using Clock = std::chrono::steady_clock;
using Settings::Values;
using Texts::Prompt;
using Texts::Say;

// void FUN_00759ab0(page, int): a frame of the tab, which reads the pad, moves the selection
// through its seven rows and stores the option whose value changed.
constexpr Hooks::Entry PageFrame{0x759ab0, 6, Hooks::FramePrologue};
// int FUN_012c8700(view, key): asks a question each frame, 0 while it is open, 2 for yes and -2
// for no. The answer it returns while the question fades out is not the last one.
constexpr Hooks::Entry AskQuestion{0x12c8700, 6, Hooks::FramePrologue};
// int FUN_012b0790(view, key): the same for the questions of the PS Vita's menus.
constexpr Hooks::Entry AskVitaQuestion{0x12b0790, 6, Hooks::FramePrologue};

// void FUN_012c7fb0(view): draws a question. The view's bubbles are the objects at + 0x40, yes, and
// + 0x48, no.
constexpr Hooks::Entry DrawQuestion{0x12c7fb0, 6, Hooks::FramePrologue};
constexpr u64 NoBubble = 0x48;
// Which menus the game opens in play, 1 for the PS4's and 0 for the PS Vita's, as its launch switch
// -psvui sets it.
constexpr u64 MenuStyle = 0x19e82c8;

// The page's state, and its selected row of seven.
constexpr u64 PageState = 0x50;
constexpr s32 StateActive = 1;
constexpr u64 Selected = 0x230bba0;
constexpr u32 LastOwnRow = 6;
// The rows' states; a row that is marked plays its animation again.
constexpr u64 Rows = 0x230b8c0;
constexpr u64 RowBytes = 0x68;
constexpr u64 RowState = 0x4;
constexpr u64 RowType = 0x8;
constexpr u64 RowMark = 0x10;
// A slider's lowest value, what a push of the pad adds and its highest.
constexpr u64 RowValue = 0x14;
constexpr u64 RowLowest = 0x18;
constexpr u64 RowStep = 0x1c;
constexpr u64 RowHighest = 0x20;
constexpr s32 TypeSwitch = 0;
constexpr s32 SwitchedLeft = 1;
constexpr s32 StateSelecting = 1;
constexpr s32 StateSelected = 2;
constexpr s32 StateDeselecting = 3;

// void FUN_005974d0(name): plays one of the menus' sounds.
constexpr u64 PlaySound = 0x5974d0;

// The pad the menus read: its user, by the active player, and FUN_0040f490's state, whose word at
// + 4 holds the buttons pressed in this frame, after those held; the left stick is at + 0x6c.
constexpr u64 ActivePlayer = 0x22a34e4;
constexpr u64 PlayerUsers = 0x22ef900;
constexpr u64 PlayerBytes = 0x260;
constexpr u64 PadState = 0x40f490;
struct Pad {
    u32 held;
    u32 pressed;
    std::array<u8, 0x64> others;
    float x;
    float y;
};
static_assert(offsetof(Pad, x) == 0x6c);
constexpr u32 ButtonUp = 0x10;
constexpr u32 ButtonRight = 0x20;
constexpr u32 ButtonDown = 0x40;
constexpr u32 ButtonLeft = 0x80;
constexpr u32 ButtonR2 = 0x200;
constexpr u32 ButtonTriangle = 0x1000;
constexpr u32 Directions = ButtonUp | ButtonRight | ButtonDown | ButtonLeft;
// The bit of the button that confirms, which here sets the selected row to its default.
constexpr u64 ConfirmButton = 0x19e83b8;

// FUN_00605a10(menu, tab): whether the tab is open and takes the pad.
constexpr u64 Menu = 0x22da858;
constexpr u64 TakesPad = 0x605a10;
constexpr s32 SettingsTab = 3;
constexpr u64 MenuState = 0x50;
constexpr u64 MenuTab = 0x90;
constexpr u64 MenuNextTab = 0x94;
// While this flag of the menu's is set its script asks whether to leave for the title, and the tab
// ignores the pad. The tab sets it on triangle, but not where FUN_0040af50 returns 4.
constexpr char ReturnToTitle[] = "CodeTriggeredReturnToTitle";
constexpr char TitleQuestion[] = "conf_title";
constexpr char YesLabel[] = "yesno_yes";
constexpr char CancelMission[] = "CodeTriggeredCancelMission";
constexpr u64 GetFlag = 0x40ae20;
constexpr u64 SetFlag = 0x40ae60;
constexpr u64 Place = 0x40af50;
constexpr s32 PlaceWithoutTitle = 4;
constexpr s32 AnswerYes = 2;
constexpr s32 AnswerNo = -2;

// The tab's caption, for either confirm button.
constexpr std::string_view Caption = "map_screen_options_controls_";
constexpr std::string_view RestartNote = "Some changes take effect the next time the game starts.";
constexpr std::string_view RestartNotice = "Some settings will require a restart to take effect.";
// A key that starts with one of these is a text of the port's own, which follows, drawn from its
// left end or about its middle, and the game's texts that are laid out so.
constexpr std::string_view LeftText = "grrport:";
constexpr std::string_view MiddleText = "grrport|";
// Those of the PS Vita's options page: one of a switch's two words, and smaller white ones from
// the left end and up to the right one.
constexpr std::string_view SwitchText = "grrport#";
constexpr std::string_view SmallText = "grrport<";
constexpr std::string_view ValueText = "grrport>";
constexpr char LikeLeft[] = "option_cam_ud";
constexpr char LikeMiddle[] = "conf_title";
constexpr char LikeSwitch[] = "option_set_normal";

VAddr g_base = 0;

template <typename T>
T Load(u64 address) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
    return value;
}

u64 Data(u64 address) {
    return g_base + address - Hooks::CodeBase;
}

template <typename Result, typename... Arguments>
Result Call(u64 function, Arguments... arguments) {
    using Function = Result PS4_SYSV_ABI (*)(Arguments...);
    return Core::Recompiled::Call(reinterpret_cast<Function>(Data(function)), arguments...);
}

s32& RowField(u32 row, u64 field) {
    return *reinterpret_cast<s32*>(Data(Rows) + row * RowBytes + field);
}

// A row of the port's: its name, its choices from the left end of the slider, and the one that is
// the game's own. A row of two is a switch.
struct Row {
    std::string_view name;
    u32 count = 0;
    u32 original = 0;
    u32 (*get)(const Values& values) = nullptr;
    void (*set)(Values& values, u32 choice) = nullptr;
    // The choice's name; none for off and on.
    std::string (*choice)(u32 choice) = nullptr;
    // The change shows from the next start.
    bool restart = false;
    std::string_view tip = {};
    // The first choice's tip, where it has one of its own.
    std::string_view first_tip = {};

    bool IsSwitch() const {
        return count == 2;
    }
};

template <typename Array, typename Value>
constexpr u32 IndexIn(const Array& levels, const Value& value) {
    const auto found = std::ranges::find(levels, value);
    return static_cast<u32>(found != levels.end() ? found - levels.begin() : 0);
}

std::string Percent(u32 value) {
    if (value == 100) {
        return Say("PS4 Original");
    }
    return value == 0 ? Say("Off") : std::to_string(value) + "%";
}

template <bool Settings::Graphics::* Member>
constexpr Row GraphicsSwitch(std::string_view name, std::string_view tip) {
    return {name,
            2,
            1,
            [](const Values& v) -> u32 { return v.graphics.*Member; },
            [](Values& v, u32 choice) { v.graphics.*Member = choice != 0; },
            nullptr,
            false,
            tip};
}

// One of the HUD's parts, which the Cheats & Extras tab names the same.
template <Hud::Part Part>
Row HudSwitch(std::string_view tip) {
    return {Hud::Name(Part),
            2,
            1,
            [](const Values&) -> u32 { return Hud::Shown(Part); },
            [](Values& v, u32 choice) {
                Hud::Show(Part, choice != 0);
                v.game.extras[std::string(Hud::Name(Part))] = choice != 0;
            },
            nullptr,
            false,
            tip};
}

constexpr u32 PresetCount = static_cast<u32>(Settings::Presets.size());
constexpr std::array<Settings::Quality, 7> ShadowLevels{
    Settings::Quality::Off,    Settings::Quality::Lowest,   Settings::Quality::Low,
    Settings::Quality::Medium, Settings::Quality::Original, Settings::Quality::High,
    Settings::Quality::Max};
constexpr std::array<std::string_view, 7> ShadowNames{"Off",          "Lowest", "Low", "Medium",
                                                      "PS4 Original", "High",   "Max"};
constexpr std::array<Settings::Quality, 3> OcclusionLevels{
    Settings::Quality::Off, Settings::Quality::Medium, Settings::Quality::Original};
constexpr std::array<std::string_view, 3> OcclusionNames{"Off", "Half Resolution", "PS4 Original"};
constexpr std::array<Settings::Quality, 3> PedestrianLevels{
    Settings::Quality::Lowest, Settings::Quality::Low, Settings::Quality::Original};
constexpr std::array<std::string_view, 3> PedestrianNames{"Lowest", "Low", "PS4 Original"};
// In MB; 0 for the memory the driver gives.
constexpr std::array<u32, 14> StreamingSizes{0,    1024,  1536,  2048,  3072,  4096,  6144,
                                             8192, 10240, 11264, 12288, 16384, 24576, 32768};

// In the order of Settings::Upscaler, UpscaleQuality, FrameGeneration and LowLatency.
constexpr std::array<std::string_view, 7> UpscalerNames{"Off",  "FSR 3.1", "FSR 4", "DLSS",
                                                        "XeSS", "SGSR 2",  "FSR 1"};
constexpr std::array<std::string_view, 5> UpscaleQualityNames{"Native AA", "Quality", "Balanced",
                                                              "Performance", "Ultra Performance"};
constexpr std::array<std::string_view, 3> FrameGenerationNames{"Off", "FSR 3.1.4", "FSR 3.1.6"};
constexpr std::array<std::string_view, 4> LowLatencyNames{"Off", "NVIDIA Reflex", "AMD Anti-Lag 2",
                                                          "Universal"};

// The choices up to Last that the GPU runs. Install asks for them first, so that the look at the
// GPU does not stall play. A saved choice they lack shows as the first one, Off.
template <auto Last>
const std::vector<decltype(Last)>& Running() {
    using Choice = decltype(Last);
    static const std::vector<Choice> choices = [] {
        std::vector<Choice> found;
        for (u32 i = 0; i <= static_cast<u32>(Last); ++i) {
            if (DetectedGpu().Runs(static_cast<Choice>(i))) {
                found.push_back(static_cast<Choice>(i));
            }
        }
        return found;
    }();
    return choices;
}
constexpr auto Upscalers = Running<Settings::Upscaler::Fsr1>;
constexpr auto FrameGenerations = Running<Settings::FrameGeneration::Fsr316>;
constexpr auto LowLatencies = Running<Settings::LowLatency::Universal>;

std::vector<Row> MakeRows() {
    return std::vector<Row>{
        Row{"Menu Style", 2, 1, [](const Values& v) -> u32 { return v.game.vita_menus ? 0 : 1; },
            [](Values& v, u32 choice) { v.game.vita_menus = choice == 0; },
            [](u32 choice) { return Say(choice == 0 ? "Original" : "Remastered"); }, true,
            "Selects the menu UI style of the remastered version on PS4.",
            "Selects the menu UI style of the original version on PS Vita."},
        Row{"Gravity Slide Motion Steering", 2, 0,
            [](const Values& v) -> u32 { return v.game.slide_motion; },
            [](Values& v, u32 choice) { v.game.slide_motion = choice != 0; }, nullptr, false,
            "Leaning the controller steers a gravity slide, as the left stick does. It needs a "
            "controller with motion sensors."},
        Row{"Preset", PresetCount + 1, static_cast<u32>(Settings::MatchPreset(Settings::Values{})),
            [](const Values& v) { return static_cast<u32>(Settings::MatchPreset(v)); },
            [](Values& v, u32 choice) {
                if (choice >= PresetCount) {
                    return;
                }
                // The slider passes the handheld's preset, which sets more than the others do.
                static std::optional<Values> before;
                const size_t now = Settings::MatchPreset(v);
                if (before && now < PresetCount && Settings::Presets[now].handheld) {
                    v.game.aspect = before->game.aspect;
                    v.game.render_size = before->game.render_size;
                    v.display.vsync = before->display.vsync;
                }
                const Settings::Preset& preset = Settings::Presets[choice];
                before = preset.handheld ? std::optional{v} : std::nullopt;
                v = Settings::WithPreset(v, preset);
            },
            [](u32 choice) {
                return Say(choice < PresetCount ? Settings::Presets[choice].name : "Custom");
            },
            false,
            "Sets the graphics options below at once. Changing one of them makes it Custom."},
        Row{"Shadows", ShadowLevels.size(), IndexIn(ShadowLevels, Settings::Quality::Original),
            [](const Values& v) { return IndexIn(ShadowLevels, v.graphics.shadows); },
            [](Values& v, u32 choice) { v.graphics.shadows = ShadowLevels[choice]; },
            [](u32 choice) { return Say(ShadowNames[choice]); }, false,
            "How sharp and how far away the shadows are. Lower settings run faster. High and Max "
            "need "
            "more video memory."},
        Row{"Ambient Occlusion", OcclusionLevels.size(),
            IndexIn(OcclusionLevels, Settings::Quality::Original),
            [](const Values& v) { return IndexIn(OcclusionLevels, v.graphics.ambient_occlusion); },
            [](Values& v, u32 choice) { v.graphics.ambient_occlusion = OcclusionLevels[choice]; },
            [](u32 choice) { return Say(OcclusionNames[choice]); }, false,
            "Darkens corners and creases where little light gets in."},
        GraphicsSwitch<&Settings::Graphics::depth_of_field>(
            "Depth of Field", "Blurs what is far from the camera's focus."),
        GraphicsSwitch<&Settings::Graphics::bloom>(
            "Bloom", "Lets bright lights glow into what is around them."),
        GraphicsSwitch<&Settings::Graphics::antialiasing>("Anti-Aliasing", "Smooths jagged edges."),
        GraphicsSwitch<&Settings::Graphics::outlines>(
            "Outlines", "Draws dark lines around characters and buildings."),
        GraphicsSwitch<&Settings::Graphics::distortion>(
            "Distortion", "Bends the picture behind heat, shock waves and gravity fields."),
        Row{"Particles", 2, 1,
            [](const Values& v) -> u32 { return v.graphics.half_resolution_particles ? 0 : 1; },
            [](Values& v, u32 choice) { v.graphics.half_resolution_particles = choice == 0; },
            [](u32 choice) { return Say(choice == 0 ? "Half Resolution" : "Full Resolution"); },
            false,
            "Half resolution runs faster when many effects are on screen, but looks softer."},
        Row{"Anisotropic Filtering", Settings::AnisotropyLevels.size(),
            IndexIn(Settings::AnisotropyLevels, Settings::Graphics{}.anisotropic_filtering),
            [](const Values& v) {
                return IndexIn(Settings::AnisotropyLevels, v.graphics.anisotropic_filtering);
            },
            [](Values& v, u32 choice) {
                v.graphics.anisotropic_filtering = Settings::AnisotropyLevels[choice];
            },
            [](u32 choice) {
                const u32 level = Settings::AnisotropyLevels[choice];
                return level == 0 ? Say("Off") : std::to_string(level) + "x";
            },
            false, "Keeps textures sharp when seen at a slant."},
        Row{"Near Environment LOD Quality", Settings::DetailLevels.size(),
            IndexIn(Settings::DetailLevels, 100u),
            [](const Values& v) {
                return IndexIn(Settings::DetailLevels, v.graphics.near_environment_detail);
            },
            [](Values& v, u32 choice) {
                v.graphics.near_environment_detail = Settings::DetailLevels[choice];
            },
            [](u32 choice) { return Percent(Settings::DetailLevels[choice]); }, false,
            "How far away the detailed models are used. Lower settings run faster."},
        Row{"Far Environment LOD Quality", Settings::FarDetailLevels.size(),
            IndexIn(Settings::FarDetailLevels, 100u),
            [](const Values& v) {
                return IndexIn(Settings::FarDetailLevels, v.graphics.far_environment_detail);
            },
            [](Values& v, u32 choice) {
                v.graphics.far_environment_detail = Settings::FarDetailLevels[choice];
            },
            [](u32 choice) { return Percent(Settings::FarDetailLevels[choice]); }, true,
            "How far away distant districts show their detailed models in place of simple ones."},
        Row{"Character Detail", Settings::DetailLevels.size(),
            IndexIn(Settings::DetailLevels, 100u),
            [](const Values& v) {
                return IndexIn(Settings::DetailLevels, v.graphics.character_detail);
            },
            [](Values& v, u32 choice) {
                v.graphics.character_detail = Settings::DetailLevels[choice];
            },
            [](u32 choice) { return Percent(Settings::DetailLevels[choice]); }, false,
            "How far away the detailed models are used. Lower settings run faster."},
        Row{"Object Draw Distance", Settings::DetailLevels.size(),
            IndexIn(Settings::DetailLevels, 100u),
            [](const Values& v) {
                return IndexIn(Settings::DetailLevels, v.graphics.object_distance);
            },
            [](Values& v, u32 choice) {
                v.graphics.object_distance = Settings::DetailLevels[choice];
            },
            [](u32 choice) { return Percent(Settings::DetailLevels[choice]); }, true,
            "How far away people, props, gems and elevators are drawn."},
        Row{"Pedestrian Density", PedestrianLevels.size(),
            IndexIn(PedestrianLevels, Settings::Quality::Original),
            [](const Values& v) {
                return IndexIn(PedestrianLevels, v.graphics.pedestrian_density);
            },
            [](Values& v, u32 choice) { v.graphics.pedestrian_density = PedestrianLevels[choice]; },
            [](u32 choice) { return Say(PedestrianNames[choice]); }, true,
            "How many people walk the streets. Low halves the crowds, Lowest leaves a quarter."},
        Row{"Upscaler", static_cast<u32>(Upscalers().size()), 0,
            [](const Values& v) { return IndexIn(Upscalers(), v.graphics.upscaler); },
            [](Values& v, u32 choice) { v.graphics.upscaler = Upscalers()[choice]; },
            [](u32 choice) { return Say(UpscalerNames[static_cast<u32>(Upscalers()[choice])]); },
            true,
            "Draws the scene at a lower resolution and rebuilds a sharp picture at the render "
            "resolution. It replaces the anti-aliasing."},
        Row{"Upscaler Quality", UpscaleQualityNames.size(),
            static_cast<u32>(Settings::Graphics{}.upscale_quality),
            [](const Values& v) { return static_cast<u32>(v.graphics.upscale_quality); },
            [](Values& v, u32 choice) {
                v.graphics.upscale_quality = static_cast<Settings::UpscaleQuality>(choice);
            },
            [](u32 choice) { return Say(UpscaleQualityNames[choice]); }, false,
            "How much smaller than the render resolution the upscaler draws the scene. Native AA "
            "draws it at full size; Ultra Performance at a third, the fastest and softest."},
        Row{"Upscaler Sharpening", Settings::UpscaleSharpeningLevels.size(), 0,
            [](const Values& v) {
                return IndexIn(Settings::UpscaleSharpeningLevels, v.graphics.upscale_sharpening);
            },
            [](Values& v, u32 choice) {
                v.graphics.upscale_sharpening = Settings::UpscaleSharpeningLevels[choice];
            },
            [](u32 choice) {
                return choice == 0
                           ? Say("Off")
                           : std::to_string(Settings::UpscaleSharpeningLevels[choice]) + "%";
            },
            false, "Sharpens the upscaler's picture. Off leaves it as the upscaler made it."},
        Row{"Frame Generation", static_cast<u32>(FrameGenerations().size()), 0,
            [](const Values& v) {
                return IndexIn(FrameGenerations(), v.graphics.frame_generation);
            },
            [](Values& v, u32 choice) { v.graphics.frame_generation = FrameGenerations()[choice]; },
            [](u32 choice) {
                return Say(FrameGenerationNames[static_cast<u32>(FrameGenerations()[choice])]);
            },
            true,
            "Makes a frame between each two the game draws, for smoother motion, at the cost of a "
            "little more input delay."},
        Row{"Low Latency", static_cast<u32>(LowLatencies().size()), 0,
            [](const Values& v) { return IndexIn(LowLatencies(), v.graphics.low_latency); },
            [](Values& v, u32 choice) { v.graphics.low_latency = LowLatencies()[choice]; },
            [](u32 choice) {
                return Say(LowLatencyNames[static_cast<u32>(LowLatencies()[choice])]);
            },
            true,
            "Starts each frame as late as it can, so the picture shows your input sooner. "
            "Universal works on any graphics card."},
        Row{"Fullscreen", 2, 0, [](const Values&) -> u32 { return Window::IsFullscreen(); },
            [](Values& v, u32 choice) {
                v.display.fullscreen = choice != 0;
                SDL_Event event{.type = SDL_EVENT_TOGGLE_FULLSCREEN};
                SDL_PushEvent(&event);
            },
            nullptr, false, "Fills the whole screen instead of a window."},
        Row{"VSync", 2, 1,
            [](const Values& v) -> u32 { return v.display.vsync != Settings::VSync::Off; },
            [](Values& v, u32 choice) {
                v.display.vsync =
                    choice != 0 ? Settings::VSync::TripleBuffered : Settings::VSync::Off;
            },
            nullptr, false,
            "Shows whole frames only, in step with the monitor. Off shows them sooner, but the "
            "picture can tear."},
        Row{"Field of View", Settings::FieldOfViewLevels.size(),
            IndexIn(Settings::FieldOfViewLevels, 100u),
            [](const Values& v) {
                return IndexIn(Settings::FieldOfViewLevels, v.graphics.field_of_view);
            },
            [](Values& v, u32 choice) {
                v.graphics.field_of_view = Settings::FieldOfViewLevels[choice];
            },
            [](u32 choice) { return Percent(Settings::FieldOfViewLevels[choice]); }, false,
            "How much of the world the camera shows. Higher values show more to the sides."},
        Row{"Screen Shake", Settings::ScreenShakeLevels.size(),
            Settings::ScreenShakeLevels.size() - 1,
            [](const Values& v) {
                return IndexIn(Settings::ScreenShakeLevels, v.graphics.screen_shake);
            },
            [](Values& v, u32 choice) {
                v.graphics.screen_shake = Settings::ScreenShakeLevels[choice];
            },
            [](u32 choice) { return Percent(Settings::ScreenShakeLevels[choice]); }, false,
            "How strongly the camera shakes from hits and falls."},
        Row{"Render Resolution", GamePatches::RenderSizes.size() + 1, 4,
            [](const Values& v) -> u32 {
                const auto size = std::ranges::find(GamePatches::RenderSizes,
                                                    std::string_view{v.game.render_size},
                                                    &GamePatches::RenderSize::name);
                return size != GamePatches::RenderSizes.end()
                           ? static_cast<u32>(size - GamePatches::RenderSizes.begin()) + 1
                           : 0;
            },
            [](Values& v, u32 choice) {
                v.game.render_size = choice == 0 ? GamePatches::AutomaticSize
                                                 : GamePatches::RenderSizes[choice - 1].name;
            },
            [](u32 choice) {
                return choice == 0 ? Say("Automatic")
                                   : std::string(GamePatches::RenderSizes[choice - 1].name);
            },
            true, "How many pixels the game is drawn with. Automatic follows your monitor."},
        Row{"FPS Cap", GamePatches::FrameRates.size(), 2,
            [](const Values& v) -> u32 {
                const auto rate = std::ranges::find(GamePatches::FrameRates, v.game.frame_rate,
                                                    &GamePatches::FrameRate::fps);
                return rate != GamePatches::FrameRates.end()
                           ? static_cast<u32>(rate - GamePatches::FrameRates.begin())
                           : 0;
            },
            [](Values& v, u32 choice) { v.game.frame_rate = GamePatches::FrameRates[choice].fps; },
            [](u32 choice) { return std::to_string(GamePatches::FrameRates[choice].fps); }, true,
            "The most frames shown each second."},
        Row{"Aspect Ratio", GamePatches::Aspects.size(), 0,
            [](const Values& v) -> u32 {
                const auto aspect =
                    std::ranges::find(GamePatches::Aspects, std::string_view{v.game.aspect},
                                      &GamePatches::Aspect::name);
                return aspect != GamePatches::Aspects.end()
                           ? static_cast<u32>(aspect - GamePatches::Aspects.begin())
                           : 0;
            },
            [](Values& v, u32 choice) { v.game.aspect = GamePatches::Aspects[choice].name; },
            [](u32 choice) { return std::string(GamePatches::Aspects[choice].name); }, true,
            "The shape of the picture. Pick your monitor's."},
        Row{"Texture Streaming", StreamingSizes.size(), 0,
            [](const Values& v) { return IndexIn(StreamingSizes, v.texture_streaming_mb); },
            [](Values& v, u32 choice) { v.texture_streaming_mb = StreamingSizes[choice]; },
            [](u32 choice) {
                const u32 megabytes = StreamingSizes[choice];
                return megabytes == 0 ? Say("Auto")
                                      : std::to_string(megabytes / 1024) +
                                            (megabytes % 1024 != 0 ? ".5 GB" : " GB");
            },
            true, "How much video memory the textures may use."},
        Row{"HDR Peak Brightness", Settings::HdrPeakLevels.size(),
            IndexIn(Settings::HdrPeakLevels, Settings::Display{}.hdr_peak_nits),
            [](const Values& v) {
                return IndexIn(Settings::HdrPeakLevels, v.display.hdr_peak_nits);
            },
            [](Values& v, u32 choice) {
                v.display.hdr_peak_nits = Settings::HdrPeakLevels[choice];
            },
            [](u32 choice) { return std::to_string(Settings::HdrPeakLevels[choice]); }, true,
            "The brightest your HDR monitor can get, in nits. Only used with HDR."},
        Row{"HDR Paper White", Settings::HdrPaperWhiteLevels.size(),
            IndexIn(Settings::HdrPaperWhiteLevels, Settings::Display{}.hdr_paper_white_nits),
            [](const Values& v) {
                return IndexIn(Settings::HdrPaperWhiteLevels, v.display.hdr_paper_white_nits);
            },
            [](Values& v, u32 choice) {
                v.display.hdr_paper_white_nits = Settings::HdrPaperWhiteLevels[choice];
            },
            [](u32 choice) { return std::to_string(Settings::HdrPaperWhiteLevels[choice]); }, true,
            "How bright white is in HDR, in nits. Only used with HDR."},
        HudSwitch<Hud::Part::GravityMeter>("Shows how much gravity energy is left."),
        HudSwitch<Hud::Part::HealthBar>("Shows Kat's health."),
        HudSwitch<Hud::Part::Crosshair>("Shows the mark that gravity shifts aim at."),
    };
}

// The rows below the game's own, without one that the GPU leaves nothing to choose in.
const std::vector<Row>& OwnRows() {
    static const std::vector<Row> rows = [] {
        std::vector<Row> all = MakeRows();
        std::erase_if(all, [](const Row& row) { return row.count < 2; });
        return all;
    }();
    return rows;
}

using PageFrameFunction = void PS4_SYSV_ABI (*)(u64 page, s32 closing);
using AskQuestionFunction = s32 PS4_SYSV_ABI (*)(u64 view, const char* key);
using DrawQuestionFunction = void PS4_SYSV_ABI (*)(u64 view);

PageFrameFunction g_page_frame = nullptr;
AskQuestionFunction g_ask_question = nullptr;
AskQuestionFunction g_ask_vita_question = nullptr;
DrawQuestionFunction g_draw_question = nullptr;

// The game's thread: the port's row that is selected, none for one of the game's, how far down the
// list is scrolled and how far it goes, in the screen's rows.
std::optional<u32> g_row;
bool g_holds = false;
float g_scroll = 0.0f;
float g_scroll_to = 0.0f;
Clock::time_point g_last_frame;
// The direction held, and when it counts again.
u32 g_direction = 0;
Clock::time_point g_repeats;
// The mouse has moved the page or the selection: the page stays where it is until the pad selects a
// row that does not show.
bool g_stays = false;
// The row the mouse holds, and the value it gives one of the game's rows. Rows count from the
// game's first here, on through the port's.
std::optional<u32> g_grabbed;
struct Wish {
    u32 row;
    s32 value;
};
std::optional<Wish> g_wish;
// What the title's question asks: whether to leave for the title or the desktop, or nothing, as it
// tells that settings need a restart. It stays that until the next one, as an answered question
// fades out.
enum class Question { Title, Desktop, Notice };
std::atomic<Question> g_question{Question::Title};
bool g_answered = true;
// The choices of the rows that need a restart, as the game started and as they were last told of,
// and the buttons that leave the tab once the notice is read.
std::vector<u32> g_started;
std::vector<u32> g_told;
u32 g_leaving = 0;

void Select(u32 row) {
    u32& selected = *reinterpret_cast<u32*>(Data(Selected));
    RowField(selected, RowState) = StateDeselecting;
    RowField(row, RowState) = StateSelecting;
    for (const u32 changed : {selected, row}) {
        *reinterpret_cast<u8*>(&RowField(changed, RowMark)) = 1;
    }
    selected = row;
}

bool ReturningToTitle() {
    return Call<u8>(GetFlag, ReturnToTitle) != 0;
}

void AskDesktop() {
    if (!ReturningToTitle() && Call<s32>(Place) != PlaceWithoutTitle) {
        g_question = Question::Desktop;
        g_answered = false;
        Call<void>(SetFlag, ReturnToTitle, u32{1});
    }
}

// Whether the open tab takes the pad and the menu's script runs, which asks the question: not in
// the rankings and on the map without the other tabs, which open without that script.
bool CanAskInTab() {
    constexpr std::array<s32, 5> Tabs{0, 1, 2, SettingsTab, 5};
    const u64 menu = Load<u64>(Data(Menu));
    const s32 tab = Load<s32>(menu + MenuTab);
    return std::ranges::find(Tabs, tab) != Tabs.end() && Call<u8>(TakesPad, menu, tab) != 0 &&
           Call<u8>(GetFlag, CancelMission) == 0;
}

Pad& ReadPad() {
    const u32 player = Load<u32>(Data(ActivePlayer));
    const u32 user = Load<u32>(Data(PlayerUsers) + player * PlayerBytes);
    return *reinterpret_cast<Pad*>(Call<u64>(PadState, user));
}

// The direction to go in this frame, at once and then again and again while it is held.
u32 Direction(const Pad& pad, Clock::time_point now) {
    constexpr float Tilted = 0.5f;
    constexpr std::chrono::milliseconds First{450};
    constexpr std::chrono::milliseconds Next{90};
    u32 held = pad.held & Directions;
    held |= pad.x > Tilted ? ButtonRight : pad.x < -Tilted ? ButtonLeft : 0u;
    held |= pad.y > Tilted ? ButtonUp : pad.y < -Tilted ? ButtonDown : 0u;
    // One at a time, up and down first.
    const u32 one = held & (ButtonUp | ButtonDown) ? held & (ButtonUp | ButtonDown) : held;
    const u32 direction = one & (~one + 1);
    if (direction == 0 || (direction == g_direction && now < g_repeats)) {
        g_direction = direction;
        return 0;
    }
    g_repeats = now + (direction == g_direction ? Next : First);
    g_direction = direction;
    return direction;
}

using Colour = std::array<float, 4>;

// The boxes' colours are linear, about the square of what shows, and the texts' are not.
constexpr Colour Linear(float red, float green, float blue) {
    return {red * red, green * green, blue * blue, 1.0f};
}

constexpr Colour Ink{0.0f, 0.0f, 0.0f, 1.0f};
constexpr Colour White{1.0f, 1.0f, 1.0f, 1.0f};
constexpr Colour Paper = Linear(0.95f, 0.93f, 0.88f);
constexpr Colour Panel = Linear(0.17f, 0.09f, 0.26f);
constexpr Colour Band = Linear(0.32f, 0.17f, 0.46f);
// The band over the picture, which shows through it.
constexpr Colour ClearBand{0.1f, 0.1f, 0.1f, 0.3f};
constexpr Colour Grey = Linear(0.5f, 0.48f, 0.52f);
// What the page's panels lie on.
constexpr Colour Sheet = Linear(0.914f, 0.831f, 0.718f);

// The page's rows of the screen, how far down the port's list starts, and its rows' height.
constexpr float PageTop = 83.0f;
constexpr float PageBottom = 490.0f;
constexpr float PageHeight = PageBottom - PageTop;
constexpr float RowHeight = 40.0f;
constexpr float Margin = 5.0f;
constexpr float Border = 2.5f;
// The panels' sides, a switch's and a slider's of the port's rows, and the slider's knob.
constexpr float PanelLeft = 45.0f;
constexpr float PanelRight = 611.0f;
constexpr std::array<float, 3> SwitchSides{360.0f, 461.0f, 562.0f};
constexpr float SliderLeft = 340.0f;
constexpr float SliderRight = 470.0f;
constexpr float KnobWidth = 14.0f;
// The middles of the game's rows, and of a slider's knob at the lowest and the highest value, read
// off the picture; past the ends of its track are a minus and a plus.
constexpr std::array<float, LastOwnRow + 1> OwnMiddles{122.5f, 162.0f, 202.0f, 286.0f,
                                                       325.5f, 415.0f, 454.5f};
constexpr float OwnKnobLowest = 385.0f;
constexpr float OwnKnobHighest = 535.0f;
constexpr float OwnTrackLeft = 376.0f;
constexpr float OwnTrackRight = 543.0f;
constexpr float OwnSignWidth = 24.0f;

float ListHeight() {
    return static_cast<float>(OwnRows().size()) * RowHeight + 2 * Margin;
}

void DrawText(float x, float y, float size, const Colour& colour, std::string_view prefix,
              std::string_view text, bool outlined = true) {
    Texts::Draw(x - Screen::OwnTextShift, y, size, colour, std::string(prefix) + std::string(text),
                outlined);
}

void AddFramed(std::vector<Screen::Box>& boxes, std::array<float, 4> area, const Colour& colour) {
    boxes.push_back({area, Ink});
    boxes.push_back(
        {{area[0] + Border, area[1] + Border, area[2] - Border, area[3] - Border}, colour});
}

// Fills the box with the middle of the picture, which keeps its shape.
void ShowPicture(Screen::Box& box, const SettingsPicture::Picture& picture) {
    const auto& [left, top, right, bottom] = box.area;
    const float shape = (right - left) / (bottom - top) / picture.aspect;
    const float across = std::min(shape, 1.0f) / 2;
    const float down = std::min(1.0f / shape, 1.0f) / 2;
    box.texture = picture.descriptor;
    box.part = {0.5f - across, 0.5f - down, 0.5f + across, 0.5f + down};
}

// About how wide a character is, in its height.
float Width(u32 character) {
    if (character >= 0x1100) {
        return 1.0f;
    }
    return character == ' ' || std::string_view("iljtf.,:;'!|I()")
                                   .contains(static_cast<char>(character < 0x80 ? character : 'a'))
               ? 0.32f
               : 0.58f;
}

// How wide a text is in the screen's rows, at the size it has with a height of em.
float Measured(const std::string& text, float em) {
    float width = 0.0f;
    for (const char c : text) {
        const u8 lead = static_cast<u8>(c);
        width += (lead & 0xc0) == 0x80 ? 0.0f : Width(lead < 0xe0 ? lead : 0x3000u);
    }
    return width * em;
}

// Breaks a text at spaces, or between characters where the language has none, into lines of a
// width.
std::vector<std::string> Lines(const std::string& text, float width) {
    std::vector<std::string> lines(1);
    float used = 0.0f;
    size_t space = std::string::npos;
    float after_space = 0.0f;
    for (size_t i = 0; i < text.size();) {
        const u8 lead = static_cast<u8>(text[i]);
        const size_t bytes = std::min<size_t>(lead < 0xc0   ? 1
                                              : lead < 0xe0 ? 2
                                              : lead < 0xf0 ? 3
                                                            : 4,
                                              text.size() - i);
        const float wide = Width(bytes < 3 ? (bytes == 1 ? lead : 0x100u) : 0x3000u);
        std::string& line = lines.back();
        if (used + wide > width && !line.empty()) {
            std::string rest;
            // Japanese, Chinese and Thai have few spaces: they break where the line is full.
            if (bytes >= 3 && after_space > width / 2) {
                space = std::string::npos;
            }
            if (space != std::string::npos) {
                rest = line.substr(space + 1);
                line.resize(space);
            }
            used = space != std::string::npos ? after_space : 0.0f;
            space = std::string::npos;
            lines.push_back(std::move(rest));
        }
        if (lead == ' ') {
            space = lines.back().size();
            after_space = -wide;
        }
        lines.back().append(text, i, bytes);
        used += wide;
        after_space += wide;
        i += bytes;
    }
    return lines;
}

void DrawRow(std::vector<Screen::Box>& boxes, const Row& row, float top, bool selected,
             const Colour& band, const Values& values, u32 language) {
    constexpr float NameSize = 0.62f;
    constexpr float ChoiceSize = 0.52f;
    // A word's room in a switch, and a text's height in the screen's rows at size 1.
    constexpr float Em = 22.5f;
    constexpr float ChoiceRoom = SwitchSides[1] - SwitchSides[0] - 2 * Border - 4.0f;
    const float middle = top + RowHeight / 2;
    if (selected) {
        boxes.push_back({{PanelLeft + Border, top, PanelRight - Border, top + RowHeight}, band});
    }
    DrawText(60.0f, middle - 9.0f, NameSize, White, LeftText, Say(row.name, language));
    const u32 choice = row.get(values);
    if (row.IsSwitch()) {
        for (u32 i = 0; i < 2; i++) {
            const bool chosen = i == choice;
            AddFramed(boxes, {SwitchSides[i], middle - 12.0f, SwitchSides[i + 1], middle + 12.0f},
                      chosen ? White : Grey);
            const std::string word =
                row.choice != nullptr ? row.choice(i) : Say(i == 0 ? "Off" : "On", language);
            DrawText((SwitchSides[i] + SwitchSides[i + 1]) / 2, middle - 0.5f,
                     ChoiceSize * std::min(1.0f, ChoiceRoom / Measured(word, Em * ChoiceSize)), Ink,
                     MiddleText, word);
        }
        return;
    }
    boxes.push_back({{SliderLeft, middle - 3.0f, SliderRight, middle + 3.0f}, Ink});
    const float at = SliderLeft + (SliderRight - SliderLeft - KnobWidth) *
                                      static_cast<float>(choice) /
                                      static_cast<float>(row.count - 1);
    AddFramed(boxes, {at, middle - 10.0f, at + KnobWidth, middle + 10.0f},
              selected ? White : Paper);
    DrawText(540.0f, middle - 0.5f, ChoiceSize, White, MiddleText, row.choice(choice));
}

// Draws the port's rows below the game's page, what the selected one does beside them, and the
// scroll bar at the right of both.
void DrawPage(float scroll, bool bar) {
    std::vector<Screen::Box> boxes;
    const u32 language = Texts::Shown();
    if (scroll > 0.0f) {
        const float list = PageTop + PageHeight - scroll;
        boxes.push_back({{42.0f, list - Margin, 918.0f, PageBottom + Margin}, Sheet});
        AddFramed(boxes, {PanelLeft, list, PanelRight, list + ListHeight()}, Panel);
        const SettingsPicture::Picture picture = SettingsPicture::Find();
        if (picture.descriptor != 0) {
            ShowPicture(boxes.back(), picture);
        }
        const Colour& band = picture.descriptor != 0 ? ClearBand : Band;
        const Values values = Settings::Get();
        const std::vector<Row>& rows = OwnRows();
        for (u32 i = 0; i < rows.size(); i++) {
            const float top = list + Margin + static_cast<float>(i) * RowHeight;
            if (top < PageBottom && top + RowHeight > PageTop) {
                DrawRow(boxes, rows[i], top, g_row == i, band, values, language);
            }
        }
        // The tip slides in with the list and stays beside it.
        constexpr float TipLeft = 624.0f;
        constexpr float TipRight = 911.0f;
        constexpr float TitleSize = 0.66f;
        constexpr float TipSize = 0.56f;
        constexpr float LineHeight = 22.0f;
        const float card = std::max(list, PageTop);
        AddFramed(boxes, {TipLeft, card, TipRight, card + PageHeight}, Paper);
        const Row& row = rows[g_row.value_or(0)];
        float y = card + 16.0f;
        const auto write = [&](const std::string& text, float size) {
            // A text's height in the screen's rows at size 1.
            constexpr float Em = 22.5f;
            for (const std::string& line :
                 Lines(text, (TipRight - TipLeft - 32.0f) / (Em * size))) {
                DrawText(TipLeft + 16.0f, y, size, Ink, LeftText, line);
                y += LineHeight;
            }
        };
        write(Say(row.name, language), TitleSize);
        boxes.push_back({{TipLeft + 16.0f, y + 4.0f, TipRight - 16.0f, y + 6.0f}, Ink});
        y += 16.0f;
        const bool first = !row.first_tip.empty() && row.get(Settings::Get()) == 0;
        write(Say(first ? row.first_tip : row.tip, language), TipSize);
        if (row.restart) {
            y += LineHeight / 2;
            write(Say(RestartNote, language), TipSize);
        }
    }
    if (bar) {
        constexpr std::array<float, 4> Track{925.0f, PageTop + 2.0f, 934.0f, PageBottom - 2.0f};
        const float whole = PageHeight + ListHeight();
        const float inside = Track[3] - Track[1] - 2 * Border;
        const float at = Track[1] + Border + inside * scroll / whole;
        boxes.push_back({Track, Ink});
        boxes.push_back(
            {{Track[0] + Border, at, Track[2] - Border, at + inside * PageHeight / whole}, Paper});
    }
    if (!boxes.empty()) {
        Screen::ShowBoxes(scroll, std::move(boxes));
    }
}

void PlaySelect() {
    Call<void>(PlaySound, static_cast<const char*>("sys_select"));
}

void Choose(const Row& row, u32 choice) {
    Values values = Settings::Get();
    if (choice != row.get(values)) {
        PlaySelect();
        row.set(values, choice);
        Settings::Set(values);
    }
}

bool WithVitaMenus() {
    return Load<u8>(Data(MenuStyle)) == 0;
}

// The game keeps its row lit when the pad goes on to the port's.
bool OwnRowLit() {
    const s32 state = RowField(Load<u32>(Data(Selected)), RowState);
    return state == StateSelecting || state == StateSelected;
}

void SelectOwn(u32 row) {
    g_row.reset();
    if (WithVitaMenus()) {
        return;
    }
    if (Load<u32>(Data(Selected)) != row || !OwnRowLit()) {
        Select(row);
    }
}

constexpr u32 OwnRowCount = LastOwnRow + 1;

u32 AllRows() {
    return OwnRowCount + static_cast<u32>(OwnRows().size());
}

u32 SelectedOfAll() {
    return g_row ? OwnRowCount + *g_row : Load<u32>(Data(Selected));
}

// How far below the page's top a row starts and ends, however far the page is scrolled.
std::array<float, 2> Span(u32 row) {
    const float middle =
        row < OwnRowCount
            ? OwnMiddles[row] - PageTop
            : PageHeight + Margin + (static_cast<float>(row - OwnRowCount) + 0.5f) * RowHeight;
    return {middle - RowHeight / 2, middle + RowHeight / 2};
}

// The mouse's selection: only the row under it is lit.
void SelectOfAll(u32 row) {
    if (row == SelectedOfAll()) {
        return;
    }
    PlaySelect();
    g_wish.reset();
    if (row < OwnRowCount) {
        SelectOwn(row);
        return;
    }
    if (OwnRowLit()) {
        const u32 own = Load<u32>(Data(Selected));
        RowField(own, RowState) = StateDeselecting;
        *reinterpret_cast<u8*>(&RowField(own, RowMark)) = 1;
    }
    g_row = row - OwnRowCount;
}

// The mouse at x on the row it holds: sets a choice where it went down on one, and a slider as long
// as it is down. grabs is true as it goes down, and the row is let go when nothing there moves.
void SetWithMouse(u32 row, float x, bool grabs) {
    if (row >= OwnRowCount) {
        const Row& own = OwnRows()[row - OwnRowCount];
        if (own.IsSwitch()) {
            if (x >= SwitchSides.front() && x < SwitchSides.back()) {
                Choose(own, x < SwitchSides[1] ? 0 : 1);
            }
            g_grabbed.reset();
        } else if (own.count != 0 && (!grabs || (x >= SliderLeft - KnobWidth / 2 &&
                                                 x <= SliderRight + KnobWidth / 2))) {
            const float share =
                (x - SliderLeft - KnobWidth / 2) / (SliderRight - SliderLeft - KnobWidth);
            Choose(own, static_cast<u32>(std::lround(std::clamp(share, 0.0f, 1.0f) *
                                                     static_cast<float>(own.count - 1))));
        } else {
            g_grabbed.reset();
        }
        return;
    }
    if (RowField(row, RowType) == TypeSwitch) {
        if (x >= SwitchSides.front() && x < SwitchSides.back()) {
            g_wish = {row, x < SwitchSides[1] ? 1 : 0};
        }
        g_grabbed.reset();
        return;
    }
    const s32 lowest = RowField(row, RowLowest);
    const s32 highest = RowField(row, RowHighest);
    const s32 step = std::max(RowField(row, RowStep), 1);
    if (grabs && (x < OwnTrackLeft || x > OwnTrackRight)) {
        if (x >= OwnTrackLeft - OwnSignWidth && x <= OwnTrackRight + OwnSignWidth) {
            g_wish = {row, RowField(row, RowValue) + (x < OwnTrackLeft ? -step : step)};
            g_wish->value = std::clamp(g_wish->value, lowest, highest);
        }
        g_grabbed.reset();
        return;
    }
    const float share =
        std::clamp((x - OwnKnobLowest) / (OwnKnobHighest - OwnKnobLowest), 0.0f, 1.0f);
    const s32 steps = static_cast<s32>(
        std::lround(share * static_cast<float>(highest - lowest) / static_cast<float>(step)));
    g_wish = {row, std::min(lowest + steps * step, highest)};
}

// Takes the mouse: the wheel moves the page, the row under the mouse is selected, and the button
// sets what is under it.
void TakeMouse(const MenuMouse::State& mouse) {
    if (!mouse.held && !mouse.pressed) {
        g_grabbed.reset();
    }
    if (mouse.wheel != 0.0f) {
        constexpr float Notch = 2 * RowHeight;
        g_scroll_to = std::clamp(g_scroll_to - mouse.wheel * Notch, 0.0f, ListHeight());
        g_stays = true;
    }
    const bool scrolls = g_stays && g_scroll != g_scroll_to;
    if (!g_grabbed && (mouse.moved || mouse.pressed || mouse.wheel != 0.0f || scrolls)) {
        const float y = mouse.y - PageTop + g_scroll;
        std::optional<u32> under;
        if (mouse.x >= PanelLeft && mouse.x <= PanelRight && mouse.y >= PageTop &&
            mouse.y < PageBottom) {
            for (u32 row = 0; row < AllRows() && !under; row++) {
                const auto [top, bottom] = Span(row);
                if (y >= top && y < bottom) {
                    under = row;
                }
            }
        }
        if (under) {
            SelectOfAll(*under);
            g_stays = true;
            if (mouse.pressed) {
                g_grabbed = under;
                SetWithMouse(*under, mouse.x, true);
            }
        } else if (scrolls) {
            // The nearest row that will show whole.
            u32 row = SelectedOfAll();
            while (row > 0 && Span(row)[1] > g_scroll_to + PageHeight) {
                row--;
            }
            while (row + 1 < AllRows() && Span(row)[0] < g_scroll_to) {
                row++;
            }
            SelectOfAll(row);
        }
    } else if (g_grabbed) {
        SetWithMouse(*g_grabbed, mouse.x, false);
    }
}

// Runs the game's frame. A value the mouse gives the selected row goes in as a push of the pad to
// its side, with the slider's step as long as the way there.
void FrameWithWish(u64 page) {
    const u32 row = Load<u32>(Data(Selected));
    if (g_wish && (g_wish->row != row || RowField(row, RowValue) == g_wish->value)) {
        g_wish.reset();
    }
    if (!g_wish || RowField(row, RowState) != StateSelected) {
        Core::Recompiled::Call(g_page_frame, page, 0);
        return;
    }
    const bool slider = RowField(row, RowType) != TypeSwitch;
    const s32 way = g_wish->value - RowField(row, RowValue);
    const s32 step = RowField(row, RowStep);
    Pad& pad = ReadPad();
    const Pad read = pad;
    const u32 push = (way > 0) == slider ? ButtonRight : ButtonLeft;
    pad.held = (pad.held & ~Directions) | push;
    pad.pressed = (pad.pressed & ~Directions) | push;
    pad.x = pad.y = 0.0f;
    if (slider) {
        RowField(row, RowStep) = std::abs(way);
    }
    Core::Recompiled::Call(g_page_frame, page, 0);
    RowField(row, RowStep) = step;
    pad = read;
}

// Takes the pad while one of the port's rows is selected.
void MoveRow(const Pad& pad, bool reset, bool switched, Clock::time_point now) {
    const std::vector<Row>& rows = OwnRows();
    const u32 last = static_cast<u32>(rows.size()) - 1;
    const Row& row = rows[*g_row];
    const u32 direction = Direction(pad, now);
    if (direction == ButtonUp || direction == ButtonDown) {
        const bool down = direction == ButtonDown;
        PlaySelect();
        if (*g_row == (down ? last : 0)) {
            SelectOwn(down ? 0 : LastOwnRow);
        } else {
            *g_row += down ? 1 : -1;
        }
        return;
    }
    const u32 before = row.get(Settings::Get());
    u32 choice = before;
    if (reset) {
        choice = row.original;
    } else if (switched && row.IsSwitch()) {
        choice = 1 - before;
    } else if (switched && WithVitaMenus()) {
        PlaySelect();
        g_holds = !g_holds;
    } else if (WithVitaMenus() && !g_holds) {
        return;
    } else if (direction == ButtonLeft) {
        choice -= choice != 0 ? 1 : 0;
    } else if (direction == ButtonRight) {
        choice += choice + 1 < row.count ? 1 : 0;
    }
    Choose(row, choice);
}

void PS4_SYSV_ABI OnPageFrame(u64 page, s32 closing) {
    const Clock::time_point now = Clock::now();
    const float seconds = std::min(std::chrono::duration<float>(now - g_last_frame).count(), 0.05f);
    g_last_frame = now;
    const bool active = Load<s32>(page + PageState) == StateActive && closing == 0;
    const bool asking = ReturningToTitle();
    const bool takes_pad =
        active && !asking && Call<u8>(TakesPad, Load<u64>(Data(Menu)), SettingsTab) != 0;
    if (takes_pad) {
        TakeMouse(MenuMouse::Now());
    }
    const u32 with_mouse = SelectedOfAll();
    const u32 confirm = 1u << (Load<u32>(Data(ConfirmButton)) & 31);
    // What the keyboard asked for counts now or not at all.
    const bool switched = PauseMenu::Take(PauseMenu::Request::Switch) && takes_pad;
    const bool reset = PauseMenu::Take(PauseMenu::Request::Default) && takes_pad;
    const bool desktop = PauseMenu::Take(PauseMenu::Request::Desktop) && active;
    if (!active) {
        g_row.reset();
        g_stays = false;
        g_grabbed.reset();
        g_wish.reset();
        Core::Recompiled::Call(g_page_frame, page, closing);
    } else if (g_row) {
        // The game's rows get none of what moves through the port's.
        Pad& pad = ReadPad();
        const Pad read = pad;
        pad.held &= ~Directions;
        pad.pressed &= ~(Directions | confirm);
        pad.x = pad.y = 0.0f;
        Core::Recompiled::Call(g_page_frame, page, closing);
        pad = read;
        if (takes_pad) {
            MoveRow(read, reset || (read.pressed & confirm) != 0, switched, now);
        }
    } else {
        const u32 before = Load<u32>(Data(Selected));
        Pad& pad = ReadPad();
        const Pad read = pad;
        if (reset) {
            pad.pressed |= confirm;
        } else if (switched && RowField(before, RowType) == TypeSwitch) {
            const u32 other = RowField(before, RowValue) == SwitchedLeft ? ButtonRight : ButtonLeft;
            pad.held = pad.pressed = other;
            pad.x = pad.y = 0.0f;
        }
        FrameWithWish(page);
        pad = read;
        const u32 after = Load<u32>(Data(Selected));
        // Past either end of the game's rows the port's come.
        const bool down = before == LastOwnRow && after == 0;
        if (down || (before == 0 && after == LastOwnRow)) {
            Select(before);
            g_row = down ? 0 : static_cast<u32>(OwnRows().size()) - 1;
            Direction(read, now);
        }
    }
    if ((takes_pad && (ReadPad().pressed & ButtonR2) != 0) || (desktop && CanAskInTab())) {
        AskDesktop();
    }
    const bool with_pad = SelectedOfAll() != with_mouse;
    if (!g_row && (!g_stays || with_pad)) {
        g_scroll_to = 0.0f;
    } else if (g_stays && with_pad) {
        const auto [top, bottom] = Span(SelectedOfAll());
        g_scroll_to = std::clamp(g_scroll_to, std::max(bottom + Margin - PageHeight, 0.0f),
                                 std::min(top - Margin, ListHeight()));
    } else if (!g_stays) {
        const float middle = Margin + (static_cast<float>(*g_row) + 0.5f) * RowHeight;
        g_scroll_to =
            PageHeight + std::clamp(middle - PageHeight / 2, 0.0f, ListHeight() - PageHeight);
    }
    constexpr float Speed = 14.0f;
    g_scroll += (g_scroll_to - g_scroll) * (1.0f - std::exp(-Speed * seconds));
    if (std::abs(g_scroll_to - g_scroll) < 0.5f) {
        g_scroll = g_scroll_to;
    }
    // The page's frame runs under the menu's other tabs and the tutorials too.
    const u64 menu = Load<u64>(Data(Menu));
    if (Load<s32>(menu + MenuState) == StateActive && Load<s32>(menu + MenuTab) == SettingsTab &&
        Load<s32>(menu + MenuNextTab) == -1) {
        DrawPage(g_scroll, active);
    }
}

// The caption with the way to the desktop behind the one to the title, and with the menu's own
// keys where the keyboard's prompts show.
Texts::Record WithDesktop(const Texts::Record& own, u32 language) {
    constexpr std::string_view TitleIcon = "f";
    const bool keyboard = PromptPacks::HasMenuKeys();
    // The caption ends at the page's right side, and past this width by Width it leaves the left
    // one.
    constexpr float MostWidth = 41.0f;
    constexpr float IconWidth = 1.1f;
    std::vector<Prompt> prompts = Texts::PromptsOf(own);
    const auto title = std::ranges::find(prompts, TitleIcon, &Prompt::icon);
    if (title == prompts.end()) {
        return own;
    }
    const size_t at = title - prompts.begin();
    prompts.insert(title + 1, {"B", Say("Exit to Desktop", language)});
    if (keyboard) {
        // On the keyboard 2 sets a row to its default, and what confirms elsewhere switches it.
        const std::string confirm = PauseMenu::CrossConfirms() ? "h" : "e";
        for (Prompt& prompt : prompts) {
            prompt.icon = prompt.icon == confirm ? "2"
                          : prompt.icon == "B"   ? "4"
                                                 : std::string(1, PauseMenu::KeyOf(prompt.icon[0]));
        }
        // The game's word for what the confirming button does in its gallery.
        if (std::string select = Texts::LabelOf("gallery_screen_controls_cross", "e", language);
            !select.empty()) {
            prompts.push_back({std::string(1, PauseMenu::KeyOf(confirm[0])), std::move(select)});
        }
    }
    const auto wide = [&] {
        float width = 0.0f;
        for (const Prompt& prompt : prompts) {
            width += IconWidth + 3 * Width(' ') + Measured(prompt.label, 1.0f);
        }
        return width > MostWidth;
    };
    // The last is Select, which goes first when the rest leaves it no room.
    if (keyboard && wide() && prompts.back().icon != "2") {
        prompts.pop_back();
    }
    if (wide()) {
        prompts[at + 1].label = Say("Quit Game", language);
    }
    if (std::string title_label = Say("Exit to Title", language);
        wide() && title_label.size() < prompts[at].label.size()) {
        prompts[at].label = std::move(title_label);
    }
    // Set to Default and View Tutorials.
    if (wide()) {
        prompts.back().label = Say("Default", language);
    }
    if (wide()) {
        prompts[at + 2].label = Say("Tutorials", language);
    }
    return Texts::Caption(prompts, own);
}

const u8* FindText(std::string_view key, u32 language) {
    if (const bool left = key.starts_with(LeftText); left || key.starts_with(MiddleText)) {
        const u8* const like = Texts::Own(left ? LikeLeft : LikeMiddle, language);
        return like != nullptr ? Texts::Keep(Texts::Plain(std::string(key.substr(LeftText.size())),
                                                          Texts::Decode(like)))
                               : nullptr;
    }
    const bool small = key.starts_with(SmallText);
    if (const bool value = key.starts_with(ValueText);
        small || value || key.starts_with(SwitchText)) {
        const u8* const like = Texts::Own(LikeSwitch, language);
        if (like == nullptr) {
            return nullptr;
        }
        Texts::Record record =
            Texts::Plain(std::string(key.substr(SwitchText.size())), Texts::Decode(like));
        if (small || value) {
            // From the left end or up to the right one, in white.
            record.layout[0] = small ? 0 : 2;
            for (Texts::Run& run : record.runs) {
                run.look[0] = 0;
            }
        }
        return Texts::Keep(record);
    }
    const bool notice = g_question == Question::Notice && (key == TitleQuestion || key == YesLabel);
    const bool question = key == TitleQuestion && g_question == Question::Desktop;
    if (!notice && !question && !key.starts_with(Caption)) {
        return nullptr;
    }
    const u8* const own = Texts::Own(std::string(key).c_str(), language);
    if (own == nullptr) {
        return nullptr;
    }
    const Texts::Record record = Texts::Decode(own);
    if (notice) {
        return Texts::Keep(
            Texts::Plain(Say(key == YesLabel ? "OK" : RestartNotice, language), record));
    }
    if (question) {
        // The game's own second line, that progress which is not saved is lost, stays.
        const size_t line = record.text.find('\n');
        return Texts::Keep(
            Texts::Plain(Say("Are you sure you want to quit to desktop?", language) +
                             (line != std::string::npos ? record.text.substr(line) : ""),
                         record));
    }
    return Texts::Keep(WithDesktop(record, language));
}

s32 Ask(AskQuestionFunction ask, u64 view, const char* key) {
    static bool quitting = false;
    if (quitting) {
        return 0;
    }
    if (g_answered) {
        g_question = Question::Title;
    }
    const s32 answer = Core::Recompiled::Call(ask, view, key);
    if (answer != AnswerYes && answer != AnswerNo) {
        return answer;
    }
    g_answered = true;
    if (key == nullptr || std::string_view(key) != TitleQuestion) {
        return answer;
    }
    if (g_question == Question::Notice) {
        return AnswerNo;
    }
    if (g_question == Question::Desktop && answer == AnswerYes) {
        quitting = true;
        SDL_Event quit{.type = SDL_EVENT_QUIT};
        SDL_PushEvent(&quit);
        return 0;
    }
    return answer;
}

s32 PS4_SYSV_ABI OnAskQuestion(u64 view, const char* key) {
    return Ask(g_ask_question, view, key);
}

s32 PS4_SYSV_ABI OnAskVitaQuestion(u64 view, const char* key) {
    return Ask(g_ask_vita_question, view, key);
}

// Something the game draws that is ready and does not show.
s32 PS4_SYSV_ABI Nothing() {
    return 1;
}

// The notice has one answer.
void PS4_SYSV_ABI OnDrawQuestion(u64 view) {
    if (g_question != Question::Notice) {
        Core::Recompiled::Call(g_draw_question, view);
        return;
    }
    static const auto functions = [] {
        std::array<s32 PS4_SYSV_ABI (*)(), 0x40> table;
        table.fill(&Nothing);
        return table;
    }();
    static const void* const hidden = functions.data();
    const u64 bubble = Load<u64>(view + NoBubble);
    *reinterpret_cast<const void**>(view + NoBubble) = &hidden;
    Core::Recompiled::Call(g_draw_question, view);
    *reinterpret_cast<u64*>(view + NoBubble) = bubble;
}

std::vector<u32> RestartChoices() {
    std::vector<u32> choices;
    const Values values = Settings::Get();
    for (const Row& row : OwnRows()) {
        if (row.restart) {
            choices.push_back(row.get(values));
        }
    }
    return choices;
}

// Whether a row that needs a restart has changed since it was last told of, which this does.
bool NeedsNotice() {
    std::vector<u32> choices = RestartChoices();
    if (choices == g_told) {
        return false;
    }
    g_told = std::move(choices);
    return g_told != g_started;
}

// The PS Vita's options page, which the game shows in place of its own menu's tab when it is told
// to: a name above switches at the left and sliders at the right, with two bubbles below the
// switches. Past those the port's settings come up at the right, with what the selected one does in
// place of the switches.
namespace Vita {

// void FUN_005c4340(page), its frame, and void FUN_005c6080(page, still), which draws it and gives
// it the finger unless it is still.
constexpr Hooks::Entry Frame{0x5c4340, 6, Hooks::FramePrologue};
constexpr Hooks::Entry Draw{0x5c6080, 6, Hooks::FramePrologue};
// Whether it shows, whether it has loaded, the bubble that closes or resets it as it plays its
// part, and which was pressed.
constexpr u64 Shows = 0x5b;
constexpr u64 LoadState = 0x1a8;
constexpr s32 Loaded = 2;
constexpr u64 Playing = 0xf8;
constexpr u64 Pressed = 0x128;
constexpr u64 BubblePanels = 0x118;
constexpr u32 PressedBack = 1;
constexpr u32 PressedReset = 2;

using FrameFunction = void PS4_SYSV_ABI (*)(u64 page);
using DrawFunction = void PS4_SYSV_ABI (*)(u64 page, u8 still);
FrameFunction g_frame = nullptr;
DrawFunction g_draw = nullptr;

constexpr float Left = 503.0f;
constexpr float Right = 903.0f;
// Four rows show whole. The page's own are a little further apart.
constexpr float Step = PageHeight / 4;
// From a row's top to the middle of its control, and from there up to its name.
constexpr float Middle = 54.0f;
constexpr float NameUp = 47.65f;
// A row's plate, from the middle of its control.
constexpr float PlateUp = 53.0f;
constexpr float PlateDown = 27.0f;
constexpr float PlateLeft = 470.0f;
constexpr float PlateRight = 932.0f;
constexpr float Knob = 44.0f;
constexpr std::array<float, 4> Track{934.0f, PageTop + 2.0f, 943.0f, PageBottom - 2.0f};
// The bubbles, whose place the page's file gives.
constexpr std::array<float, 4> Back{62.0f, 336.0f, 322.0f, 394.0f};
constexpr std::array<float, 4> Reset{64.0f, 444.0f, 360.0f, 502.0f};
// What the page's comics colour the two plates with.
constexpr Colour Plain{1.0f, 1.0f, 1.0f, 1.0f};
constexpr Colour Dark{0.13321f, 0.13321f, 0.13321f, 1.0f};
constexpr Colour Blue{0.078057f, 0.35865f, 0.58597f, 1.0f};
constexpr Colour Lit = Linear(0.19f, 0.19f, 0.19f);
constexpr Colour Held = Linear(0.1f, 0.28f, 0.42f);
constexpr Colour Light = Linear(0.92f, 0.92f, 0.92f);

// Adds a plate with round corners. Its art is the right half of one, whose empty rows above and
// below are half of each border. scale is that of the corners.
void AddPlate(std::vector<Screen::Box>& boxes, u32 art, const std::array<float, 4>& area,
              const Colour& colour, float scale = 1.0f) {
    if (art == 0) {
        boxes.push_back({area, colour});
        return;
    }
    const auto& [left, top, right, bottom] = area;
    const std::array x{left - scale, left + 11 * scale, right - 11 * scale, right + scale};
    const std::array y{top - 6 * scale, top + 6 * scale, bottom - 6 * scale, bottom + 6 * scale};
    constexpr std::array u{0.984f, 0.5f, 0.5f, 0.984f};
    constexpr std::array v{0.0f, 0.5f, 0.5f, 1.0f};
    for (u32 row = 0; row < 3; row++) {
        for (u32 column = 0; column < 3; column++) {
            boxes.push_back({{x[column], y[row], x[column + 1], y[row + 1]},
                             colour,
                             art,
                             {u[column], v[row], u[column + 1], v[row + 1]},
                             true});
        }
    }
}

// Adds a slider's bar, of which ends has the right end round too.
void AddBar(std::vector<Screen::Box>& boxes, u32 art, float left, float right, float middle,
            const Colour& colour, bool ends) {
    if (art == 0) {
        boxes.push_back({{left, middle - 6.0f, right, middle + 6.0f}, colour});
        return;
    }
    constexpr float End = 22.0f;
    const float top = middle - 12.0f;
    const float bottom = middle + 12.0f;
    const float body = ends ? right - End : right;
    boxes.push_back({{left, top, left + End, bottom}, colour, art, {0.984f, 0, 0.082f, 1}, true});
    if (body > left + End) {
        boxes.push_back(
            {{left + End, top, body, bottom}, colour, art, {0.066f, 0, 0.066f, 1}, true});
    }
    if (ends) {
        boxes.push_back({{body, top, right, bottom}, colour, art, {0.082f, 0, 0.984f, 1}, true});
    }
}

// The plate behind the row that is selected.
void AddRowPlate(std::vector<Screen::Box>& boxes, u32 art, float left, float right, float middle) {
    AddPlate(boxes, art, {left, middle - PlateUp, right, middle + PlateDown}, g_holds ? Held : Lit,
             1.5f);
}

float Height() {
    return static_cast<float>(OwnRows().size()) * Step;
}

bool In(const std::array<float, 4>& area, const MenuMouse::State& mouse) {
    return mouse.x >= area[0] && mouse.x <= area[2] && mouse.y >= area[1] && mouse.y <= area[3];
}

// The notice that settings need a restart: the question of the PS Vita's menus with OK alone.
constexpr u64 OkQuestion = 0x22d9a80;
bool g_notice_shows = false;

// The plate behind the page's own slider or switch that the cursor is on.
void AddOwnPlate(std::vector<Screen::Box>& boxes, u32 art) {
    constexpr float First = 137.0f;
    constexpr float Apart = 113.2f;
    const auto cursor = MenuMouse::Pointed();
    if (!cursor) {
        return;
    }
    const bool switches = (*cursor)[0] < 470.0f;
    for (u32 i = 0; i < (switches ? 2u : 4u); i++) {
        const float middle = First + static_cast<float>(i) * Apart;
        if ((*cursor)[1] < middle - PlateUp || (*cursor)[1] > middle + PlateDown) {
            continue;
        }
        AddRowPlate(boxes, art, switches ? 44.0f : PlateLeft, switches ? 468.0f : PlateRight,
                    middle);
        break;
    }
    for (Screen::Box& box : boxes) {
        box.under = true;
    }
}

void DrawOwn(u32 language) {
    std::vector<Screen::Box> boxes;
    // The notice stands alone: the page's settings go off the screen's top.
    if (g_notice_shows) {
        Screen::ShowBoxes(PageHeight + Height(), {}, Screen::Menu::VitaOptions);
        return;
    }
    const auto [raised, sunken] = SettingsPicture::FindPlates();
    const Values values = Settings::Get();
    const std::vector<Row>& rows = OwnRows();
    // The heights of the page's two sizes of text.
    constexpr float Em = 22.5f;
    constexpr float SmallEm = 18.75f;
    if (g_scroll == 0.0f) {
        AddOwnPlate(boxes, raised);
    }
    for (u32 i = 0; i < rows.size(); i++) {
        const Row& row = rows[i];
        const float top = PageBottom - g_scroll + static_cast<float>(i) * Step;
        if (top >= PageBottom || top + Step <= PageTop) {
            continue;
        }
        const float middle = top + Middle;
        if (g_row == i) {
            AddRowPlate(boxes, raised, PlateLeft, PlateRight, middle);
        }
        const std::string name = Say(row.name, language);
        const u32 choice = row.get(values);
        const std::string value = row.IsSwitch() ? "" : row.choice(choice);
        const float room = Right - Left - (value.empty() ? 0.0f : Measured(value, SmallEm) + 16.0f);
        DrawText(Left, middle - NameUp, std::min(1.0f, room / Measured(name, Em)), White, LeftText,
                 name, false);
        if (row.IsSwitch()) {
            const float half = (Right - Left) / 2;
            const float from = Left + half * static_cast<float>(choice);
            AddPlate(boxes, sunken, {Left + 1.0f, middle - 16.0f, Right - 1.0f, middle + 16.0f},
                     Dark);
            AddPlate(boxes, raised,
                     {from + 1.0f, middle - 16.0f, from + half - 1.0f, middle + 16.0f}, Plain);
            for (u32 side = 0; side < 2; side++) {
                const std::string word = row.choice != nullptr
                                             ? row.choice(side)
                                             : Say(side == 0 ? "Off" : "On", language);
                DrawText(Left + half * (static_cast<float>(side) + 0.5f), middle,
                         std::min(1.0f, (half - 16.0f) / Measured(word, SmallEm)), White,
                         SwitchText, word, false);
            }
            continue;
        }
        const float at = Left + (Right - Left - Knob) * static_cast<float>(choice) /
                                    static_cast<float>(row.count - 1);
        AddBar(boxes, sunken, Left, Right, middle, Dark, true);
        AddBar(boxes, raised, Left, at + Knob / 2, middle, Blue, false);
        AddPlate(boxes, raised, {at + 1.0f, middle - 16.0f, at + Knob - 1.0f, middle + 16.0f},
                 Plain);
        // Less and more, as at the ends of the page's own.
        boxes.push_back({{478.0f, middle - 2.5f, 494.0f, middle + 2.5f}, White});
        boxes.push_back({{914.0f, middle - 2.5f, 930.0f, middle + 2.5f}, White});
        boxes.push_back({{919.5f, middle - 8.0f, 924.5f, middle + 8.0f}, White});
        DrawText(Right, middle - NameUp + 3.0f, 1.0f, White, ValueText, value, false);
    }
    if (g_scroll > 0.0f) {
        const Row& row = rows[g_row.value_or(0)];
        constexpr float TipLeft = 57.0f;
        constexpr float TipWidth = 400.0f;
        float y = PageTop + 6.0f + std::max(PageHeight - g_scroll, 0.0f);
        // It may reach the comic at the bottom left, before which the outline keeps it legible.
        const auto write = [&](const std::string& text, std::string_view prefix, float em,
                               float height) {
            for (const std::string& line : Lines(text, TipWidth / em)) {
                DrawText(TipLeft, y, 1.0f, White, prefix, line);
                y += height;
            }
        };
        write(Say(row.name, language), LeftText, Em, 30.0f);
        boxes.push_back({{TipLeft, y + 1.0f, TipLeft + TipWidth, y + 3.0f}, Light});
        y += 11.0f;
        const bool first = !row.first_tip.empty() && row.get(values) == 0;
        write(Say(first ? row.first_tip : row.tip, language), SmallText, SmallEm, 25.0f);
        if (row.restart) {
            y += 8.0f;
            write(Say(RestartNote, language), SmallText, SmallEm, 25.0f);
        }
    }
    const float whole = PageHeight + Height();
    const float inside = Track[3] - Track[1];
    const float at = Track[1] + inside * g_scroll / whole;
    constexpr float BarCorners = 0.4f;
    AddPlate(boxes, sunken, Track, Dark, BarCorners);
    AddPlate(boxes, raised, {Track[0], at, Track[2], at + inside * PageHeight / whole}, Plain,
             BarCorners);
    // Its boxes also clip the page's own, so that there is always something to scroll by.
    Screen::ShowBoxes(std::max(g_scroll, 0.001f), std::move(boxes), Screen::Menu::VitaOptions);
}

void SetWithMouse(const Row& row, float x) {
    if (row.IsSwitch()) {
        Choose(row, x < (Left + Right) / 2 ? 0 : 1);
        g_grabbed.reset();
        return;
    }
    const float share = std::clamp((x - Left - Knob / 2) / (Right - Left - Knob), 0.0f, 1.0f);
    Choose(row, static_cast<u32>(std::lround(share * static_cast<float>(row.count - 1))));
}

void TakeMouse(u64 page, const MenuMouse::State& mouse) {
    static bool bar = false;
    if (!mouse.held && !mouse.pressed) {
        g_grabbed.reset();
        bar = false;
    }
    bar |= mouse.pressed && mouse.x >= Track[0] - 2.0f && mouse.x <= Track[2] + 10.0f &&
           mouse.y >= Track[1] && mouse.y <= Track[3];
    if (mouse.wheel != 0.0f || bar) {
        const float whole = PageHeight + Height();
        const float to = bar ? (mouse.y - Track[1]) / (Track[3] - Track[1]) * whole - PageHeight / 2
                             : g_scroll_to - mouse.wheel * Step;
        g_scroll_to = std::clamp(to, 0.0f, Height());
        // The page's own controls take the finger where they are: they show whole or not at all.
        if (g_scroll_to < PageHeight) {
            const bool on = bar ? to >= PageHeight / 2 : mouse.wheel < 0.0f;
            g_scroll_to = on ? PageHeight : 0.0f;
        }
        g_stays = g_scroll_to != 0.0f;
        if (!g_stays) {
            g_row.reset();
        } else if (!g_row) {
            g_row = 0;
        }
    }
    if (g_grabbed) {
        SetWithMouse(OwnRows()[*g_grabbed], mouse.x);
        return;
    }
    if (bar || !g_row || !(mouse.moved || mouse.pressed || mouse.wheel != 0.0f)) {
        return;
    }
    const float list = PageBottom - g_scroll;
    const float under = (mouse.y - list) / Step;
    if (mouse.x >= PlateLeft && mouse.x <= PlateRight && mouse.y >= PageTop &&
        mouse.y < PageBottom && under >= 0.0f && under < static_cast<float>(OwnRows().size())) {
        const u32 row = static_cast<u32>(under);
        if (g_row != row) {
            PlaySelect();
            g_row = row;
        }
        g_stays = true;
        const Row& own = OwnRows()[row];
        if (!mouse.pressed ||
            std::abs(mouse.y - list - static_cast<float>(row) * Step - Middle) > 22.0f) {
            return;
        }
        if (mouse.x >= Left && mouse.x <= Right) {
            g_grabbed = row;
            SetWithMouse(own, mouse.x);
        } else if (!own.IsSwitch()) {
            // On the signs for less and more.
            const u32 choice = own.get(Settings::Get());
            Choose(own,
                   mouse.x < Left ? std::max(choice, 1u) - 1 : std::min(choice + 1, own.count - 1));
        }
    } else if (mouse.pressed && (In(Back, mouse) || In(Reset, mouse))) {
        *reinterpret_cast<u32*>(page + Pressed) |= In(Back, mouse) ? PressedBack : PressedReset;
    }
}

bool Active(u64 page) {
    return Load<u8>(page + Shows) != 0 && Load<s32>(page + LoadState) == Loaded &&
           Load<s32>(page + Playing) == -1;
}

void PS4_SYSV_ABI OnFrame(u64 page) {
    const Clock::time_point now = Clock::now();
    const float seconds = std::min(std::chrono::duration<float>(now - g_last_frame).count(), 0.05f);
    g_last_frame = now;
    const bool active = Active(page);
    const bool switched = PauseMenu::Take(PauseMenu::Request::Switch) && active;
    const bool reset = PauseMenu::Take(PauseMenu::Request::Default) && active;
    if (active && g_notice_shows) {
        const std::string key = std::string(MiddleText) + Say(RestartNotice, Texts::Shown());
        const s32 answer =
            Core::Recompiled::Call(g_ask_vita_question, Data(OkQuestion), key.c_str());
        if (answer == AnswerYes || answer == AnswerNo) {
            g_notice_shows = false;
            *reinterpret_cast<u32*>(page + Pressed) = PressedBack;
        }
    } else if (active) {
        const std::optional<u32> last = g_row;
        TakeMouse(page, MenuMouse::Now());
        const std::optional<u32> before = g_row;
        if (g_row) {
            const Pad& pad = ReadPad();
            const u32 confirm = 1u << (Load<u32>(Data(ConfirmButton)) & 31);
            // The confirming button switches here, as a tap does, or takes hold of a slider.
            MoveRow(pad, reset, switched || (pad.pressed & confirm) != 0, now);
        }
        g_holds = g_holds && g_row == last;
        if (g_row && g_row != before) {
            const float top = PageHeight + static_cast<float>(*g_row) * Step;
            g_scroll_to = std::clamp(g_scroll_to, top + Step - PageHeight, top);
            g_scroll_to = std::clamp(g_scroll_to, PageHeight, Height());
        } else if (!g_row) {
            g_scroll_to = 0.0f;
        }
        u32& pressed = *reinterpret_cast<u32*>(page + Pressed);
        if (g_row && ((pressed & PressedReset) != 0 || (ReadPad().pressed & ButtonTriangle) != 0)) {
            // Resets what shows: the port's settings, which leaves the page's own.
            pressed &= ~PressedReset;
            PlaySelect();
            Values values = Settings::Get();
            for (const Row& row : OwnRows()) {
                if (row.get(values) != row.original) {
                    row.set(values, row.original);
                }
            }
            Settings::Set(values);
        }
        if ((pressed & PressedBack) != 0 && NeedsNotice()) {
            pressed = 0;
            g_notice_shows = true;
        }
    }
    constexpr float Speed = 14.0f;
    g_scroll += (g_scroll_to - g_scroll) * (1.0f - std::exp(-Speed * seconds));
    if (std::abs(g_scroll_to - g_scroll) < 0.5f) {
        g_scroll = g_scroll_to;
    }
    Core::Recompiled::Call(g_frame, page);
    if (active) {
        DrawOwn(Texts::Shown());
    }
    if (!Active(page)) {
        // The frame that leaves the page is its last one. A row left selected would keep the mouse
        // from the menu after it.
        g_row.reset();
        g_holds = false;
        g_stays = false;
        g_grabbed.reset();
        g_scroll = g_scroll_to = 0.0f;
        g_notice_shows = false;
    }
}

void PS4_SYSV_ABI OnDraw(u64 page, u8 still) {
    // The game draws a bubble with the panel it hangs on, and none without. Its own questions take
    // the page's bubbles away too.
    auto& panels = *reinterpret_cast<std::array<u64, 2>*>(page + BubblePanels);
    const std::array<u64, 2> before = panels;
    if (g_notice_shows) {
        panels = {};
    }
    Core::Recompiled::Call(
        g_draw, page,
        still != 0 || !Active(page) || (g_scroll == 0.0f && !ShowsOwnRows()) ? still : u8{1});
    panels = before;
}

} // namespace Vita

template <typename Function>
bool Replace(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity, const Hooks::Entry& entry,
             Function target, Function& original) {
    const void* trampoline = nullptr;
    if (Hooks::Replace(module_base, entry, c, capacity, reinterpret_cast<const void*>(target),
                       &trampoline) != Hooks::Result::Hooked) {
        LOG_ERROR(Render_Vulkan, "GRRport: the Settings tab is not the expected code: {:#x}",
                  entry.address);
        return false;
    }
    original = reinterpret_cast<Function>(const_cast<void*>(trampoline));
    return true;
}

} // namespace

void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    g_base = module_base;
    if (Settings::Get().game.vita_menus) {
        *reinterpret_cast<u8*>(Data(MenuStyle)) = 0;
    }
    g_started = g_told = RestartChoices();
    // The page's frame last: it needs the question.
    if (Replace(module_base, c, capacity, DrawQuestion, &OnDrawQuestion, g_draw_question) &&
        Replace(module_base, c, capacity, AskQuestion, &OnAskQuestion, g_ask_question) &&
        Replace(module_base, c, capacity, AskVitaQuestion, &OnAskVitaQuestion,
                g_ask_vita_question) &&
        Replace(module_base, c, capacity, PageFrame, &OnPageFrame, g_page_frame) &&
        Replace(module_base, c, capacity, Vita::Draw, &Vita::OnDraw, Vita::g_draw) &&
        Replace(module_base, c, capacity, Vita::Frame, &Vita::OnFrame, Vita::g_frame)) {
        Texts::Add(&FindText);
        SettingsPicture::Load();
    }
}

void AskForDesktop(bool asks) {
    g_question = asks ? Question::Desktop : Question::Title;
    g_answered = !asks;
}

bool Notices(u32 buttons) {
    if (ReturningToTitle() || Call<s32>(Place) == PlaceWithoutTitle || !NeedsNotice()) {
        return false;
    }
    g_leaving = buttons;
    g_question = Question::Notice;
    g_answered = false;
    Call<void>(SetFlag, ReturnToTitle, u32{1});
    return true;
}

bool ShowsOwnRows() {
    return WithVitaMenus() && (g_row.has_value() || Vita::g_notice_shows);
}

void EnterOwnRows() {
    if (WithVitaMenus()) {
        g_row = 0;
        g_scroll_to = PageHeight;
    }
}

bool Holds() {
    return g_holds;
}

void Hold(bool holds) {
    g_holds = holds;
}

u32 Resumed() {
    // The menu leaves a tab only once the question is over.
    return g_leaving == 0 || ReturningToTitle() ? 0 : std::exchange(g_leaving, 0);
}

} // namespace GrrPort::Grr::SettingsPage
