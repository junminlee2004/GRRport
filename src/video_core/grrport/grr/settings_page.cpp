// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <string>
#include <string_view>

#include <SDL3/SDL_events.h>

#include "common/logging/log.h"
#include "core/game_check/game_patches.h"
#include "input/input_handler.h"
#include "video_core/grrport/grr/hud.h"
#include "video_core/grrport/grr/screen.h"
#include "video_core/grrport/grr/settings_page.h"
#include "video_core/grrport/grr/texts.h"
#include "video_core/grrport/hooks.h"
#include "video_core/grrport/settings.h"
#include "video_core/grrport/window.h"

namespace GrrPort::Grr::SettingsPage {

namespace {

using Settings::Values;
using Texts::Say;

// void FUN_00759ab0(page, int): a frame of the tab, which reads the pad, moves the selection
// through its seven rows and stores the option whose value changed.
constexpr Hooks::Entry PageFrame{0x759ab0, 6, Hooks::FramePrologue};
// int FUN_012c8700(view, key): asks a question each frame, 0 while it is open, 2 for yes and -2
// for no.
constexpr Hooks::Entry AskQuestion{0x12c8700, 6, Hooks::FramePrologue};

// The page's state, and the clip that holds its rows' texts.
constexpr u64 PageState = 0x50;
constexpr u64 PageClip = 0x68;
constexpr s32 StateActive = 1;
constexpr s32 StateOpening = 4;
// The clip's slots that set the text key and the style of one of its texts, and that find a node
// by its name's hash and by its index; a node's opacity.
constexpr u64 ClipSetText = 0x50;
constexpr u64 ClipFindNode = 0xd8;
constexpr u64 ClipNode = 0xe0;
constexpr u64 NodeOpacity = 0xd0;
constexpr u64 HashOf = 0x5eb730;
// Each row's nodes by name: the row's band, and its choices or slider.
constexpr u64 RowNodes = 0x1ae5cd0;

// The seven rows: the first three switch between two choices, 1 the left one, and the others
// slide from least to most by a step. A row that is marked plays its animation again.
constexpr u64 Rows = 0x230b8c0;
constexpr u64 RowBytes = 0x68;
constexpr u64 RowState = 0x4;
constexpr u64 RowKind = 0x8;
constexpr u64 RowMark = 0x10;
constexpr u64 RowValue = 0x14;
constexpr u64 RowLeast = 0x18;
constexpr u64 RowStep = 0x1c;
constexpr u64 RowMost = 0x20;
constexpr s32 StateSelecting = 1;
constexpr s32 StateDeselecting = 3;
constexpr s32 KindSlider = 1;
// Neither a switch nor a slider: the game draws no slider's knob.
constexpr s32 KindNone = 2;
constexpr u64 Selected = 0x230bba0;
constexpr u32 RowCount = 7;
constexpr u32 SwitchCount = 3;
// What a slider at its end stands for, by row.
constexpr u64 SliderScales = 0x13c6b40;

// The styles FUN_0040c5e0 makes a text's look from: of the rows' names and of their choices.
constexpr u64 StyleOf = 0x40c5e0;
constexpr u64 NameStyle = 0x230ae80;
constexpr u64 ChoiceStyle = 0x230b1e8;

// The game's options and the functions that read and store them.
constexpr u64 Options = 0x4912d0;
constexpr u64 IsUpInverted = 0x48cf40;
constexpr u64 IsSideInverted = 0x48cf50;
constexpr u64 IsSpeakerOn = 0x67d7a0;
constexpr u64 CameraSpeed = 0x48cf80;
constexpr u64 MotionSpeed = 0x48cf90;
constexpr u64 Volume = 0x67d650;
constexpr u64 SetInverted = 0x48cf20;
constexpr u64 SetSpeaker = 0x67d7b0;
constexpr u64 SetCameraSpeed = 0x48cf60;
constexpr u64 SetMotionSpeed = 0x48cf70;
constexpr u64 SetVolume = 0x67d5d0;
constexpr s32 MusicVolume = 3;
constexpr std::array<s32, 4> EffectVolumes{1, 0, 2, 4};

// The pad the menus read: its user, by the active player, and FUN_0040f490's state, whose word at
// + 4 holds the buttons pressed in this frame.
constexpr u64 ActivePlayer = 0x22a34e4;
constexpr u64 PlayerUsers = 0x22ef900;
constexpr u64 PlayerBytes = 0x260;
constexpr u64 PadState = 0x40f490;
constexpr u64 StatePressed = 0x4;
// The bit of the button that confirms, which here sets the selected row to its default.
constexpr u64 ConfirmButton = 0x19e83b8;

// FUN_00605a10(menu, tab): whether the tab is open and takes the pad.
constexpr u64 Menu = 0x22da858;
constexpr u64 TakesPad = 0x605a10;
constexpr s32 SettingsTab = 3;
// While this flag of the menu's is set its script asks whether to leave for the title, and the tab
// ignores the pad. The tab sets it on triangle, but not where FUN_0040af50 returns 4.
constexpr char ReturnToTitle[] = "CodeTriggeredReturnToTitle";
constexpr char TitleQuestion[] = "conf_title";
constexpr u64 GetFlag = 0x40ae20;
constexpr u64 SetFlag = 0x40ae60;
constexpr u64 Place = 0x40af50;
constexpr s32 PlaceWithoutTitle = 4;
constexpr s32 AnswerYes = 2;
constexpr s32 AnswerNo = -2;

// The tab's caption, for either confirm button.
constexpr std::string_view Caption = "map_screen_options_controls_";
constexpr std::string_view RestartNote = "Some changes take effect the next time the game starts.";
// A key that starts with this is a text of the port's own, which follows.
constexpr std::string_view OwnText = "grrport:";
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
    return reinterpret_cast<Function>(Data(function))(arguments...);
}

s32& RowField(u32 row, u64 field) {
    return *reinterpret_cast<s32*>(Data(Rows) + row * RowBytes + field);
}

// A row of the port's: its name, its choices from the left end of the slider, and the one that is
// the game's own. A switch has two, off and on. A row without choices does something when it is
// confirmed, and one without a name does not show.
struct Row {
    std::string_view name;
    u32 count = 0;
    u32 original = 0;
    u32 (*get)(const Values& values) = nullptr;
    void (*set)(Values& values, u32 choice) = nullptr;
    // The choice's name; none for a switch.
    std::string (*choice)(u32 choice) = nullptr;
    // The change shows from the next start.
    bool restart = false;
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
constexpr Row GraphicsSwitch(std::string_view name) {
    return {name, 2, 1, [](const Values& v) -> u32 { return v.graphics.*Member; },
            [](Values& v, u32 choice) { v.graphics.*Member = choice != 0; }};
}

// One of the HUD's parts, which the Cheats & Extras tab names the same.
template <Hud::Part Part>
Row HudSwitch() {
    return {Hud::Name(Part), 2, 1, [](const Values&) -> u32 { return Hud::Shown(Part); },
            [](Values& v, u32 choice) {
                Hud::Show(Part, choice != 0);
                v.game.extras[std::string(Hud::Name(Part))] = choice != 0;
            }};
}

constexpr u32 PresetCount = static_cast<u32>(Settings::Presets.size());
constexpr std::array<Settings::Quality, 4> ShadowLevels{
    Settings::Quality::Off, Settings::Quality::Low, Settings::Quality::Medium,
    Settings::Quality::Original};
constexpr std::array<std::string_view, 4> ShadowNames{"Off", "Low", "Medium", "PS4 Original"};
// In MB; 0 for the memory the driver gives.
constexpr std::array<u32, 9> StreamingSizes{0, 1024, 2048, 3072, 4096, 6144, 8192, 12288, 16384};

using Page = std::array<Row, RowCount>;

constexpr std::string_view ExitToTitle = "Exit to Title";
constexpr std::string_view ExitToDesktop = "Exit to Desktop";

// The pages after the game's own: three switches and four sliders each, as the game's rows are,
// and at last the ways out.
const std::array<Page, 4>& Pages() {
    static const std::array<Page, 4> pages{{
        {GraphicsSwitch<&Settings::Graphics::ambient_occlusion>("Ambient Occlusion"),
         GraphicsSwitch<&Settings::Graphics::depth_of_field>("Depth of Field"),
         GraphicsSwitch<&Settings::Graphics::bloom>("Bloom"),
         // The last choice stands for settings that match no preset.
         Row{"Preset", PresetCount + 1, PresetCount - 1,
             [](const Values& v) { return static_cast<u32>(Settings::MatchPreset(v)); },
             [](Values& v, u32 choice) {
                 if (choice < PresetCount) {
                     v = Settings::WithPreset(v, Settings::Presets[choice]);
                 }
             },
             [](u32 choice) {
                 return Say(choice < PresetCount ? Settings::Presets[choice].name : "Custom");
             }},
         Row{"Shadows", ShadowLevels.size(), ShadowLevels.size() - 1,
             [](const Values& v) { return IndexIn(ShadowLevels, v.graphics.shadows); },
             [](Values& v, u32 choice) { v.graphics.shadows = ShadowLevels[choice]; },
             [](u32 choice) { return Say(ShadowNames[choice]); }},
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
             }},
         Row{"Level of Detail", Settings::DetailLevels.size(),
             IndexIn(Settings::DetailLevels, 100u),
             [](const Values& v) {
                 return IndexIn(Settings::DetailLevels, v.graphics.detail_distance);
             },
             [](Values& v, u32 choice) {
                 v.graphics.detail_distance = Settings::DetailLevels[choice];
             },
             [](u32 choice) { return Percent(Settings::DetailLevels[choice]); }}},
        {GraphicsSwitch<&Settings::Graphics::antialiasing>("Anti-Aliasing"),
         Row{"Fullscreen", 2, 0, [](const Values&) -> u32 { return Window::IsFullscreen(); },
             [](Values& v, u32 choice) {
                 v.display.fullscreen = choice != 0;
                 SDL_Event event{.type = SDL_EVENT_TOGGLE_FULLSCREEN};
                 SDL_PushEvent(&event);
             }},
         Row{"VSync", 2, 1,
             [](const Values& v) -> u32 { return v.display.vsync != Settings::VSync::Off; },
             [](Values& v, u32 choice) {
                 v.display.vsync =
                     choice != 0 ? Settings::VSync::TripleBuffered : Settings::VSync::Off;
             }},
         Row{"Field of View", Settings::FieldOfViewLevels.size(),
             IndexIn(Settings::FieldOfViewLevels, 100u),
             [](const Values& v) {
                 return IndexIn(Settings::FieldOfViewLevels, v.graphics.field_of_view);
             },
             [](Values& v, u32 choice) {
                 v.graphics.field_of_view = Settings::FieldOfViewLevels[choice];
             },
             [](u32 choice) { return Percent(Settings::FieldOfViewLevels[choice]); }},
         Row{"Screen Shake", Settings::ScreenShakeLevels.size(),
             Settings::ScreenShakeLevels.size() - 1,
             [](const Values& v) {
                 return IndexIn(Settings::ScreenShakeLevels, v.graphics.screen_shake);
             },
             [](Values& v, u32 choice) {
                 v.graphics.screen_shake = Settings::ScreenShakeLevels[choice];
             },
             [](u32 choice) { return Percent(Settings::ScreenShakeLevels[choice]); }},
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
             true},
         Row{"FPS Cap", GamePatches::FrameRates.size(), 2,
             [](const Values& v) -> u32 {
                 const auto rate = std::ranges::find(GamePatches::FrameRates, v.game.frame_rate,
                                                     &GamePatches::FrameRate::fps);
                 return rate != GamePatches::FrameRates.end()
                            ? static_cast<u32>(rate - GamePatches::FrameRates.begin())
                            : 0;
             },
             [](Values& v, u32 choice) { v.game.frame_rate = GamePatches::FrameRates[choice].fps; },
             [](u32 choice) { return std::to_string(GamePatches::FrameRates[choice].fps); }, true}},
        {HudSwitch<Hud::Part::GravityMeter>(), HudSwitch<Hud::Part::HealthBar>(),
         HudSwitch<Hud::Part::Crosshair>(),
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
             [](u32 choice) { return std::string(GamePatches::Aspects[choice].name); }, true},
         Row{"Texture Streaming", StreamingSizes.size(), 0,
             [](const Values& v) { return IndexIn(StreamingSizes, v.texture_streaming_mb); },
             [](Values& v, u32 choice) { v.texture_streaming_mb = StreamingSizes[choice]; },
             [](u32 choice) {
                 return choice == 0 ? Say("Auto")
                                    : std::to_string(StreamingSizes[choice] / 1024) + " GB";
             },
             true},
         Row{"HDR Peak Brightness", Settings::HdrPeakLevels.size(),
             IndexIn(Settings::HdrPeakLevels, Settings::Display{}.hdr_peak_nits),
             [](const Values& v) {
                 return IndexIn(Settings::HdrPeakLevels, v.display.hdr_peak_nits);
             },
             [](Values& v, u32 choice) {
                 v.display.hdr_peak_nits = Settings::HdrPeakLevels[choice];
             },
             [](u32 choice) { return std::to_string(Settings::HdrPeakLevels[choice]); }, true},
         Row{"HDR Paper White", Settings::HdrPaperWhiteLevels.size(),
             IndexIn(Settings::HdrPaperWhiteLevels, Settings::Display{}.hdr_paper_white_nits),
             [](const Values& v) {
                 return IndexIn(Settings::HdrPaperWhiteLevels, v.display.hdr_paper_white_nits);
             },
             [](Values& v, u32 choice) {
                 v.display.hdr_paper_white_nits = Settings::HdrPaperWhiteLevels[choice];
             },
             [](u32 choice) { return std::to_string(Settings::HdrPaperWhiteLevels[choice]); },
             true}},
        {Row{ExitToTitle}, Row{ExitToDesktop}},
    }};
    return pages;
}

const u32 PageCount = static_cast<u32>(Pages().size()) + 1;

// The texts of the rows in the clip, and the keys of the game's own.
constexpr std::array<const char*, RowCount> NameTexts{
    "vertical", "horizontal", "contSpeak", "camSense", "motSense", "sfxVolume", "musVolume"};
constexpr std::array<const char*, RowCount> NameKeys{
    "option_cam_ud",    "option_cam_lr", "option_controller_speaker",
    "option_cam_speed", "option_gyro",   "option_vol_se",
    "option_vol_bgm"};
struct Choices {
    std::array<const char*, SwitchCount> texts;
    std::array<const char*, SwitchCount> keys;
};
constexpr Choices LeftChoices{{"normal01", "normal02", "normal03"},
                              {"option_set_normal", "option_set_normal", "option_disabled"}};
constexpr Choices RightChoices{{"invertedl01", "invertedl02", "invertedl03"},
                               {"option_set_reverse", "option_set_reverse", "option_enabled"}};

constexpr char Blank[] = "blank";
// The value of a row without choices: what confirming sets the game's switch in this place to.
constexpr u32 ActionChoice = 0;

using PageFrameFunction = void PS4_SYSV_ABI (*)(u64 page, s32 closing);
using AskQuestionFunction = s32 PS4_SYSV_ABI (*)(u64 view, const char* key);

PageFrameFunction g_page_frame = nullptr;
AskQuestionFunction g_ask_question = nullptr;

// The game's thread: the page shown, 0 the game's own, and the choices its rows show.
u32 g_page = 0;
std::array<u32, RowCount> g_shown{};
// The question asks whether to leave for the desktop.
std::atomic<bool> g_desktop{false};
// The selected row's change waits for the next start.
std::atomic<bool> g_restart{false};
// The selected row of the last page, or null.
std::atomic<const Row*> g_action{nullptr};

// The game's string: its text is inside it up to 15 bytes.
struct GameString {
    u64 allocator = 0;
    union {
        std::array<char, 16> inside;
        const char* outside;
    };
    u64 size;
    u64 capacity;

    explicit GameString(const std::string& text)
        : inside{}, size(text.size()), capacity(std::max<u64>(text.size(), 15)) {
        if (size > 15) {
            outside = text.c_str();
        } else {
            std::ranges::copy(text, inside.begin());
        }
    }
};
static_assert(sizeof(GameString) == 0x28);

void SetText(u64 clip, const std::string& text, const std::string& key, u64 style) {
    using Function =
        void PS4_SYSV_ABI (*)(u64 clip, const GameString* text, const GameString* key, u64 style);
    const GameString name(text);
    const GameString value(key);
    reinterpret_cast<Function>(Load<u64>(Load<u64>(clip) + ClipSetText))(
        clip, &name, &value, Call<u64>(StyleOf, Data(style)));
}

struct OwnOptions {
    bool up;
    bool side;
    bool speaker;
    float camera;
    float motion;
    float effects;
    float music;
};

OwnOptions ReadOptions() {
    const u64 options = Call<u64>(Options);
    return {Call<bool>(IsUpInverted, options),
            Call<bool>(IsSideInverted, options),
            Call<bool>(IsSpeakerOn),
            Call<float>(CameraSpeed, options),
            Call<float>(MotionSpeed, options),
            Call<float>(Volume, s32{1}),
            Call<float>(Volume, s32{MusicVolume})};
}

void WriteOptions(const OwnOptions& own) {
    const u64 options = Call<u64>(Options);
    Call<void>(SetInverted, options, u32{own.up}, u32{own.side});
    Call<void>(SetSpeaker, u32{own.speaker});
    Call<void>(SetCameraSpeed, own.camera, options);
    Call<void>(SetMotionSpeed, own.motion, options);
    for (const s32 volume : EffectVolumes) {
        Call<void>(SetVolume, own.effects, volume);
    }
    Call<void>(SetVolume, own.music, s32{MusicVolume});
}

u32 LastRow(u32 page) {
    if (page == 0) {
        return RowCount - 1;
    }
    const auto unused = std::ranges::find(Pages()[page - 1], std::string_view{}, &Row::name);
    return static_cast<u32>(unused - Pages()[page - 1].begin()) - 1;
}

// The caption of the game's own that names the way to the title, without its button.
std::string TitleLabel(u32 language) {
    constexpr size_t TitleRun = 3;
    const u8* const caption = Texts::Own("map_screen_options_controls_cross", language);
    if (caption == nullptr) {
        return std::string(ExitToTitle);
    }
    const Texts::Record record = Texts::Decode(caption);
    if (record.runs.size() <= TitleRun) {
        return std::string(ExitToTitle);
    }
    const Texts::Run run = record.runs[TitleRun];
    const std::string_view label =
        Texts::Part(record.text, run.first - 1u, run.last - run.first + 1u);
    const size_t first = label.find_first_not_of(' ');
    return std::string(label.substr(first, label.find_last_not_of(' ') + 1 - first));
}

std::string NameOf(const Row& row, u32 language) {
    return row.name == ExitToTitle ? TitleLabel(language) : Say(row.name, language);
}

void ShowNode(u64 clip, u64 name, bool shown) {
    const u64 functions = Load<u64>(clip);
    const s32 index = reinterpret_cast<s32 PS4_SYSV_ABI (*)(u64, u32)>(
        Load<u64>(functions + ClipFindNode))(clip, Call<u32>(HashOf, name));
    if (index < 0) {
        return;
    }
    const u64 node = reinterpret_cast<u64 PS4_SYSV_ABI (*)(u64, s32)>(
        Load<u64>(functions + ClipNode))(clip, index);
    if (node != 0) {
        *reinterpret_cast<float*>(node + NodeOpacity) = shown ? 1.0f : 0.0f;
    }
}

// Shows the parts of the rows the page has. Every frame, as the rows' animations show them again.
void ShowNodes(u64 clip) {
    for (u32 row = 0; row < RowCount; row++) {
        const Row* const own = g_page != 0 ? &Pages()[g_page - 1][row] : nullptr;
        const u64 names = Data(RowNodes) + row * 16;
        ShowNode(clip, Load<u64>(names), own == nullptr || !own->name.empty());
        ShowNode(clip, Load<u64>(names + 8), own == nullptr || own->count != 0);
    }
}

void Select(u32 row) {
    u32& selected = *reinterpret_cast<u32*>(Data(Selected));
    RowField(selected, RowState) = StateDeselecting;
    RowField(row, RowState) = StateSelecting;
    for (const u32 changed : {selected, row}) {
        *reinterpret_cast<u8*>(&RowField(changed, RowMark)) = 1;
    }
    selected = row;
}

s32 ValueOf(u32 row, u32 choice) {
    return static_cast<s32>(row < SwitchCount ? 1 - choice : choice);
}

void ShowRow(u64 clip, u32 row, u32 choice) {
    const Row& own = Pages()[g_page - 1][row];
    std::string name = NameOf(own, Texts::Shown());
    if (own.choice != nullptr) {
        name += ": " + own.choice(choice);
    }
    SetText(clip, NameTexts[row], std::string(OwnText) + name, NameStyle);
    RowField(row, RowValue) = ValueOf(row, choice);
    *reinterpret_cast<u8*>(&RowField(row, RowMark)) = 1;
    g_shown[row] = choice;
}

// Puts the page's names, choices and values in the rows.
void ShowPage(u64 clip) {
    const Values values = Settings::Get();
    const OwnOptions own = ReadOptions();
    const std::array<float, RowCount> sliders{0.0f,       0.0f,        0.0f,     own.camera,
                                              own.motion, own.effects, own.music};
    const std::array<bool, SwitchCount> switches{own.up, own.side, own.speaker};
    for (u32 row = 0; row < RowCount; row++) {
        if (row < SwitchCount) {
            // The third row's choices, off and on, serve the port's switches.
            const u32 keys = g_page == 0 ? row : SwitchCount - 1;
            const bool blank = g_page != 0 && Pages()[g_page - 1][row].count == 0;
            SetText(clip, LeftChoices.texts[row], blank ? Blank : LeftChoices.keys[keys],
                    ChoiceStyle);
            SetText(clip, RightChoices.texts[row], blank ? Blank : RightChoices.keys[keys],
                    ChoiceStyle);
        }
        if (row >= SwitchCount) {
            RowField(row, RowKind) =
                g_page == 0 || Pages()[g_page - 1][row].count != 0 ? KindSlider : KindNone;
        }
        if (g_page != 0) {
            const Row& shown = Pages()[g_page - 1][row];
            if (shown.name.empty()) {
                SetText(clip, NameTexts[row], Blank, NameStyle);
                continue;
            }
            if (shown.count == 0) {
                ShowRow(clip, row, ActionChoice);
                continue;
            }
            if (row >= SwitchCount) {
                RowField(row, RowLeast) = 0;
                RowField(row, RowStep) = 1;
                RowField(row, RowMost) = static_cast<s32>(shown.count) - 1;
            }
            ShowRow(clip, row, shown.get(values));
            continue;
        }
        SetText(clip, NameTexts[row], NameKeys[row], NameStyle);
        if (row < SwitchCount) {
            RowField(row, RowValue) = switches[row] ? 0 : 1;
        } else {
            RowField(row, RowLeast) = 0;
            RowField(row, RowStep) = 5;
            RowField(row, RowMost) = 100;
            RowField(row, RowValue) = static_cast<s32>(
                std::lround(sliders[row] / Load<float>(Data(SliderScales) + row * 4) * 100.0f));
        }
        *reinterpret_cast<u8*>(&RowField(row, RowMark)) = 1;
    }
}

bool ReturningToTitle() {
    return Call<u8>(GetFlag, ReturnToTitle) != 0;
}

u32 PressedButtons() {
    const u32 player = Load<u32>(Data(ActivePlayer));
    const u32 user = Load<u32>(Data(PlayerUsers) + player * PlayerBytes);
    return Load<u32>(Call<u64>(PadState, user) + StatePressed);
}

void PS4_SYSV_ABI OnPageFrame(u64 page, s32 closing) {
    const u64 clip = Load<u64>(page + PageClip);
    if (Load<s32>(page + PageState) == StateOpening) {
        // The game sets the rows' texts and values here, but their ranges only with the menu.
        g_page = 0;
        for (u32 row = SwitchCount; row < RowCount; row++) {
            RowField(row, RowStep) = 5;
            RowField(row, RowMost) = 100;
            RowField(row, RowKind) = KindSlider;
        }
        g_action.store(nullptr, std::memory_order_relaxed);
        if (clip != 0) {
            ShowNodes(clip);
        }
        g_page_frame(page, closing);
        return;
    }
    u32& selected = *reinterpret_cast<u32*>(Data(Selected));
    const u32 before = selected;
    const bool active = Load<s32>(page + PageState) == StateActive && closing == 0;
    if (!active) {
        g_page_frame(page, closing);
        return;
    }
    const OwnOptions own = g_page != 0 ? ReadOptions() : OwnOptions{};
    g_page_frame(page, closing);
    const bool takes_pad = Call<u8>(TakesPad, Load<u64>(Data(Menu)), SettingsTab) != 0;
    const bool asking = ReturningToTitle();
    if (!asking) {
        g_desktop.store(false, std::memory_order_relaxed);
    }
    const bool confirmed = (PressedButtons() & (1u << (Load<u32>(Data(ConfirmButton)) & 31))) != 0;
    if (g_page != 0) {
        const Page& rows = Pages()[g_page - 1];
        const Row& row = rows[selected];
        Values values = Settings::Get();
        if (const s32 value = RowField(selected, RowValue);
            value != ValueOf(selected, g_shown[selected])) {
            // The game stored the value as that of its own option in this place.
            WriteOptions(own);
            if (row.set != nullptr) {
                row.set(values, confirmed
                                    ? row.original
                                    : static_cast<u32>(ValueOf(selected, static_cast<u32>(value))));
                Settings::Set(values);
            }
        }
        for (u32 i = 0; i <= LastRow(g_page); i++) {
            const u32 choice = rows[i].get != nullptr ? rows[i].get(values) : ActionChoice;
            if (choice != g_shown[i] || RowField(i, RowValue) != ValueOf(i, choice)) {
                ShowRow(clip, i, choice);
            }
        }
    }
    if (selected != before) {
        const bool down = selected == (before + 1) % RowCount;
        if (down ? before == LastRow(g_page) : before == 0) {
            g_page = (g_page + (down ? 1 : PageCount - 1)) % PageCount;
            ShowPage(clip);
            if (const u32 row = down ? 0 : LastRow(g_page); row != selected) {
                Select(row);
            }
        }
    }
    ShowNodes(clip);
    const Row* const row = g_page != 0 ? &Pages()[g_page - 1][selected] : nullptr;
    const bool action = row != nullptr && row->count == 0;
    g_restart.store(row != nullptr && row->restart, std::memory_order_relaxed);
    g_action.store(action ? row : nullptr, std::memory_order_relaxed);
    if (!takes_pad || asking) {
        return;
    }
    Screen::ShowScrollBar(g_page, PageCount);
    if (action && confirmed && selected == before && Call<s32>(Place) != PlaceWithoutTitle) {
        g_desktop.store(row->name == ExitToDesktop, std::memory_order_relaxed);
        Call<void>(SetFlag, ReturnToTitle, u32{1});
    }
}

// The caption with what its last button, the confirming one, does on a row without choices.
Texts::Record WithAction(Texts::Record caption, const std::string& action) {
    if (caption.runs.empty()) {
        return caption;
    }
    Texts::Run& last = caption.runs.back();
    const std::string_view kept = Texts::Part(caption.text, 0, last.first - 1u);
    caption.text = std::string(kept) + " " + action;
    last.last = static_cast<u16>(Texts::Characters(caption.text));
    return caption;
}

const u8* FindText(std::string_view key, u32 language) {
    if (key.starts_with(OwnText)) {
        const u8* const like = Texts::Own(NameKeys[0], language);
        return like != nullptr ? Texts::Keep(Texts::Plain(std::string(key.substr(OwnText.size())),
                                                          Texts::Decode(like)))
                               : nullptr;
    }
    const bool question = key == TitleQuestion && g_desktop.load(std::memory_order_relaxed);
    if (!question && !key.starts_with(Caption)) {
        return nullptr;
    }
    const u8* const own = Texts::Own(std::string(key).c_str(), language);
    if (own == nullptr) {
        return nullptr;
    }
    const Texts::Record record = Texts::Decode(own);
    if (question) {
        // The game's own second line, that progress which is not saved is lost, stays.
        const size_t line = record.text.find('\n');
        return Texts::Keep(
            Texts::Plain(Say("Are you sure you want to quit to desktop?", language) +
                             (line != std::string::npos ? record.text.substr(line) : ""),
                         record));
    }
    if (const Row* const action = g_action.load(std::memory_order_relaxed)) {
        return Texts::Keep(WithAction(record, NameOf(*action, language)));
    }
    return g_restart.load(std::memory_order_relaxed)
               ? Texts::Keep(Texts::Plain(Say(RestartNote, language), record))
               : own;
}

s32 PS4_SYSV_ABI OnAskQuestion(u64 view, const char* key) {
    static bool quitting = false;
    if (quitting) {
        return 0;
    }
    const bool desktop = g_desktop.load(std::memory_order_relaxed) && key != nullptr &&
                         std::string_view(key) == TitleQuestion;
    const s32 answer = g_ask_question(view, key);
    if (desktop && answer == AnswerYes) {
        quitting = true;
        SDL_Event quit{.type = SDL_EVENT_QUIT};
        SDL_PushEvent(&quit);
        return 0;
    }
    if (answer == AnswerNo) {
        g_desktop.store(false, std::memory_order_relaxed);
    }
    return answer;
}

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
    // The page's frame last: it needs the question.
    if (Replace(module_base, c, capacity, AskQuestion, &OnAskQuestion, g_ask_question) &&
        Replace(module_base, c, capacity, PageFrame, &OnPageFrame, g_page_frame)) {
        Texts::Add(&FindText);
    }
}

} // namespace GrrPort::Grr::SettingsPage
