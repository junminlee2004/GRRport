// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cwchar>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <vector>
#include <windows.h>
// windows.h first
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_init.h>
#include <commctrl.h>
#include <d3d11.h>
#include <dxgi.h>
#include <shellapi.h>

#include "common/gravity_rush.h"
#include "common/path_util.h"
#include "common/types.h"
#include "core/emulator_settings.h"
#include "core/game_check/game_check.h"
#include "core/game_check/game_patches.h"
#include "core/game_check/trophy_list.h"
#include "core/language/language.h"
#include "core/prompt_packs/prompt_packs.h"
#include "core/user_settings.h"
#include "input/input_handler.h"
#include "input/pad_bindings.h"
#include "input/selected_pad.h"
#include "launcher/art.h"
#include "launcher/audio_devices.h"
#include "launcher/folder_picker.h"
#include "launcher/key_bindings.h"
#include "launcher/pad_test_dialog.h"
#include "launcher/save_import.h"
#include "launcher/setup_dialog.h"
#include "launcher/trophy_viewer.h"
#include "video_core/grrport/settings.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

namespace GrrPort::Launcher {

namespace {

constexpr const wchar_t* PageClass = L"GRRportSetupPage";

// Pixels at 96 DPI in the dialog's client area, measured from Rise of the Tomb Raider's Setup
// dialog.
constexpr int ClientWidth = 602;
constexpr int ClientHeight = 461;
constexpr int BannerHeight = 50;
constexpr RECT TabArea{9, 59, 595, 434};
constexpr int CheckLeft = 198;
constexpr int CheckWidth = 220;
constexpr int CheckHeight = 17;
constexpr int FullscreenTop = 88;
constexpr int ExclusiveTop = 111;
constexpr int LabelLeft = 18;
constexpr int LabelWidth = 170;
constexpr int ComboLeft = 198;
constexpr int ComboWidth = 225;
constexpr int ComboHeight = 22;
constexpr int ComboListHeight = 240;
constexpr RECT DefaultsButton{10, 437, 143, 459};
constexpr RECT OkButton{433, 437, 506, 459};
constexpr RECT CancelButton{514, 437, 587, 459};

enum Control : int {
    IdFullscreen = 1001,
    IdExclusive,
    IdMonitorLabel,
    IdMonitor,
    IdResolutionLabel,
    IdResolution,
    IdRefreshLabel,
    IdRefresh,
    IdVSyncLabel,
    IdVSync,
    IdHdr,
    IdHdrPeakLabel,
    IdHdrPeak,
    IdHdrWhiteLabel,
    IdHdrWhite,
    IdMenuStyleLabel,
    IdMenuStyle,
    IdCrashCatcher,
    IdFrameRateLabel,
    IdFrameRate,
    IdAspectLabel,
    IdAspect,
    IdRenderSizeLabel,
    IdRenderSize,
    IdLanguageLabel,
    IdLanguage,
    IdAudioBackendLabel,
    IdAudioBackend,
    IdAudioDeviceLabel,
    IdAudioDevice,
    IdPadSpeakerDeviceLabel,
    IdPadSpeakerDevice,
    IdVolumeLabel,
    IdVolume,
    IdVolumeValue,
    IdSignUp,
    IdOnlineIdLabel,
    IdOnlineId,
    IdPasswordLabel,
    IdPassword,
    IdProxyGroup,
    IdProxyHostLabel,
    IdProxyHost,
    IdProxyPortLabel,
    IdProxyPort,
    IdProxyUsernameLabel,
    IdProxyUsername,
    IdProxyPasswordLabel,
    IdProxyPassword,
    IdProxyNote,
    IdTrophies,
    IdTrophyList,
    IdTrophyButtonsLabel,
    IdTrophyButtons,
    IdTrophyButtonsChange,
    IdTrophyButtonsClear,
    IdTrophyViewer,
    IdControllerGroup,
    IdMotion,
    IdGyroSwap,
    IdGyroYaw,
    IdGyroPitch,
    IdGyroRoll,
    IdVibration,
    IdBackgroundInput,
    IdActivePadGroup,
    IdActivePad,
    IdActivePadId,
    IdDefaultPadGroup,
    IdDefaultPadName,
    IdDefaultPadId,
    IdSetDefaultPad,
    IdRemoveDefaultPad,
    IdLeftStickGroup,
    IdLeftMinLabel,
    IdLeftMin,
    IdLeftMinValue,
    IdLeftMaxLabel,
    IdLeftMax,
    IdLeftMaxValue,
    IdRightStickGroup,
    IdRightMinLabel,
    IdRightMin,
    IdRightMinValue,
    IdRightMaxLabel,
    IdRightMax,
    IdRightMaxValue,
    IdLeftTriggerGroup,
    IdLeftTriggerMinLabel,
    IdLeftTriggerMin,
    IdLeftTriggerMinValue,
    IdLeftTriggerMaxLabel,
    IdLeftTriggerMax,
    IdLeftTriggerMaxValue,
    IdRightTriggerGroup,
    IdRightTriggerMinLabel,
    IdRightTriggerMin,
    IdRightTriggerMinValue,
    IdRightTriggerMaxLabel,
    IdRightTriggerMax,
    IdRightTriggerMaxValue,
    IdGyroDeadzoneGroup,
    IdGyroDeadzoneValue,
    IdGyroDeadzone,
    IdPaddleGroup,
    IdPaddleLabel,
    IdPaddle = IdPaddleLabel + 4,
    IdPromptsLabel = IdPaddle + 4,
    IdPrompts,
    IdPadBindings,
    IdTouchSwipe,
    IdTouchSwipeNote,
    IdMouseDpiLabel,
    IdMouseDpiValue,
    IdMouseDpi,
    IdFootGroup,
    IdFootHorizontalLabel,
    IdFootHorizontal,
    IdFootHorizontalValue,
    IdFootVerticalLabel,
    IdFootVertical,
    IdFootVerticalValue,
    IdShiftGroup,
    IdShiftHorizontalLabel,
    IdShiftHorizontal,
    IdShiftHorizontalValue,
    IdShiftVerticalLabel,
    IdShiftVertical,
    IdShiftVerticalValue,
    IdAttackCameraLabel,
    IdAttackCamera,
    IdAttackCameraValue,
    IdSlideCameraLabel,
    IdSlideCamera,
    IdSlideCameraValue,
    IdKeyBindings,
    IdPresetLabel,
    IdPreset,
    IdShadowsLabel,
    IdShadows,
    IdOcclusionLabel,
    IdOcclusion,
    IdDepthOfFieldLabel,
    IdDepthOfField,
    IdBloomLabel,
    IdBloom,
    IdAntialiasLabel,
    IdAntialias,
    IdAnisotropyLabel,
    IdAnisotropy,
    IdTextureStreamingLabel,
    IdTextureStreaming,
    IdDetailLabel,
    IdDetail,
    IdFieldOfViewLabel,
    IdFieldOfView,
    IdScreenShakeLabel,
    IdScreenShake,
    IdGraphicsNote,
    IdPadTest,
    IdExtras,
    IdGameFolderGroup,
    IdGameFolder,
    IdGameFolderBrowse,
    IdUserFolderGroup,
    IdPortableFolder,
    IdPortablePath,
    IdGlobalFolder,
    IdGlobalPath,
    IdPathsNote,
    IdImportSave,
    IdDefaults,
};

enum Page : size_t {
    DisplayPage,
    GraphicsPage,
    ControllerPage,
    MousePage,
    SoundPage,
    OnlinePage,
    TrophiesPage,
    ExtrasPage,
    PathsPage,
    PageCount,
};

// Tab controls draw a single ampersand as an underline.
constexpr std::array<const wchar_t*, PageCount> PageNames{
    L"Display",  L"Graphics",         L"Controller", L"Mouse && Keyboard", L"Sound", L"Online",
    L"Trophies", L"Cheats && Extras", L"Paths"};

constexpr RECT ExtrasList{18, 88, 577, 424};
constexpr RECT TrophyViewerButton{18, 146, 178, 169};
constexpr int OnlineIdTop = 121;
constexpr int PasswordTop = 150;
constexpr RECT ProxyGroup{18, 192, 577, 369};
constexpr int ProxyHostTop = 214;
constexpr int ProxyPortTop = 243;
constexpr int ProxyUsernameTop = 272;
constexpr int ProxyPasswordTop = 301;
constexpr int ProxyPortWidth = 70;
constexpr int ProxyNoteTop = 331;
constexpr int ProxyNoteHeight = 32;

// The Paths tab: the game's folder, and the user folder's two modes with the folder of each.
constexpr RECT GameFolderGroup{18, 88, 577, 146};
constexpr int GameFolderTop = 111;
constexpr RECT BrowseButton{477, 110, 565, 133};
constexpr RECT UserFolderGroup{18, 156, 577, 258};
constexpr int PortableTop = 177;
constexpr int GlobalTop = 219;
constexpr int FolderPathInset = 18;
constexpr int FolderPathDrop = 18;
constexpr int PathsNoteTop = 262;
constexpr RECT ImportSaveButton{18, 281, 288, 304};

// The Trophies tab: the pad buttons that open the trophy list in the game, below their heading.
constexpr int TrophyListTop = 192;
constexpr int TrophyButtonsTop = 214;
constexpr int TrophyInputsWidth = 150;
constexpr int TrophyChangeLeft = 356;
constexpr int TrophyChangeWidth = 110;
constexpr int TrophyClearLeft = 472;
constexpr int TrophyClearWidth = 90;

// The Controller tab: the controller settings in two columns of group boxes.
constexpr RECT ControllerGroup{18, 88, 290, 280};
constexpr RECT ActivePadGroup{300, 88, 577, 154};
constexpr RECT DefaultPadGroup{300, 160, 577, 280};
constexpr RECT SetDefaultPadButton{312, 220, 565, 243};
constexpr RECT RemoveDefaultPadButton{312, 249, 565, 272};
constexpr int GroupInset = 12;
constexpr int ToggleTop = 108;
constexpr int ToggleStep = 21;
constexpr int PadTop = 108;
constexpr int PadIdTop = 134;
constexpr int DefaultPadNameTop = 180;
constexpr int DefaultPadIdTop = 198;
constexpr int InfoHeight = 15;
constexpr int SliderTop = 16;
constexpr int SliderHeight = 26;
constexpr int SliderOverhang = 6;
constexpr int SliderValueWidth = 36;
constexpr int DeadzoneLow = 1;
constexpr int DeadzoneHigh = 127;
constexpr RECT PadTestButton{300, 622, 577, 645};

struct Toggle {
    int id;
    const wchar_t* text;
    bool (EmulatorSettingsImpl::*get)() const;
    void (EmulatorSettingsImpl::*set)(bool, bool);
    bool fallback;
};

// The controller check boxes, the settings they show and those settings' defaults.
constexpr std::array Toggles{
    Toggle{IdMotion, L"Enable Motion Controls", &EmulatorSettingsImpl::IsMotionControlsEnabled,
           &EmulatorSettingsImpl::SetMotionControlsEnabled, true},
    Toggle{IdGyroSwap, L"Swap Gyro Yaw/Roll (Handheld)", &EmulatorSettingsImpl::IsGyroSwapYawRoll,
           &EmulatorSettingsImpl::SetGyroSwapYawRoll, false},
    Toggle{IdGyroYaw, L"Invert Gyro Yaw", &EmulatorSettingsImpl::IsGyroInvertYaw,
           &EmulatorSettingsImpl::SetGyroInvertYaw, false},
    Toggle{IdGyroPitch, L"Invert Gyro Pitch", &EmulatorSettingsImpl::IsGyroInvertX,
           &EmulatorSettingsImpl::SetGyroInvertX, false},
    Toggle{IdGyroRoll, L"Invert Gyro Roll", &EmulatorSettingsImpl::IsGyroInvertRoll,
           &EmulatorSettingsImpl::SetGyroInvertRoll, false},
    Toggle{IdVibration, L"Enable Vibration", &EmulatorSettingsImpl::IsVibrationEnabled,
           &EmulatorSettingsImpl::SetVibrationEnabled, true},
    Toggle{IdBackgroundInput, L"Enable Background Controller Input",
           &EmulatorSettingsImpl::IsBackgroundControllerInput,
           &EmulatorSettingsImpl::SetBackgroundControllerInput, false},
};

struct Slider {
    int label;
    int bar;
    int value;
    const wchar_t* text;
    int fallback;
    int top;
    int high = DeadzoneHigh;
};

// A stick or a trigger.
struct Stick {
    int group;
    const wchar_t* text;
    std::string_view name;
    RECT area;
    std::array<Slider, 2> sliders;
};

// The input config's "analog_deadzone = leftjoystick, min, max" lines, with their labels and the
// defaults of the input config the game writes.
constexpr std::array Sticks{
    Stick{IdLeftStickGroup,
          L"Left Stick Deadzone",
          "leftjoystick",
          {18, 288, 290, 396},
          {Slider{IdLeftMinLabel, IdLeftMin, IdLeftMinValue, L"Min Deadzone (def:25 max:127)", 25,
                  306},
           Slider{IdLeftMaxLabel, IdLeftMax, IdLeftMaxValue, L"Max Deadzone (def:127 max:127)", 127,
                  348}}},
    Stick{IdRightStickGroup,
          L"Right Stick Deadzone",
          "rightjoystick",
          {300, 288, 577, 396},
          {Slider{IdRightMinLabel, IdRightMin, IdRightMinValue, L"Min Deadzone (def:15 max:127)",
                  15, 306},
           Slider{IdRightMaxLabel, IdRightMax, IdRightMaxValue, L"Max Deadzone (def:127 max:127)",
                  127, 348}}},
    Stick{IdLeftTriggerGroup,
          L"Left Trigger Deadzone",
          "l2",
          {18, 402, 290, 510},
          {Slider{IdLeftTriggerMinLabel, IdLeftTriggerMin, IdLeftTriggerMinValue,
                  L"Min Deadzone (def:1 max:126)", 1, 420, 126},
           Slider{IdLeftTriggerMaxLabel, IdLeftTriggerMax, IdLeftTriggerMaxValue,
                  L"Max Deadzone (def:127 max:127)", 127, 462}}},
    Stick{IdRightTriggerGroup,
          L"Right Trigger Deadzone",
          "r2",
          {300, 402, 577, 510},
          {Slider{IdRightTriggerMinLabel, IdRightTriggerMin, IdRightTriggerMinValue,
                  L"Min Deadzone (def:1 max:126)", 1, 420, 126},
           Slider{IdRightTriggerMaxLabel, IdRightTriggerMax, IdRightTriggerMaxValue,
                  L"Max Deadzone (def:127 max:127)", 127, 462}}},
};

constexpr RECT GyroDeadzoneGroup{18, 516, 290, 582};
constexpr int GyroDeadzoneTop = 534;

// The back paddles by the input config's two names each.
struct Paddle {
    const wchar_t* text;
    std::string_view name;
    std::string_view short_name;
    int left;
    int top;
};

constexpr RECT PaddleGroup{300, 516, 577, 582};
constexpr int PaddleLabelWidth = 22;
constexpr int PaddleWidth = 98;
constexpr std::array Paddles{
    Paddle{L"L4", "lpaddle_high", "l4", 312, 531},
    Paddle{L"R4", "rpaddle_high", "r4", 445, 531},
    Paddle{L"L5", "lpaddle_low", "l5", 312, 556},
    Paddle{L"R5", "rpaddle_low", "r5", 445, 556},
};
static_assert(Paddles.size() == IdPaddle - IdPaddleLabel);

// What a paddle can press: nothing, or a PlayStation button by the input config's name.
constexpr std::array<std::pair<std::string_view, const wchar_t*>, 17> PaddleButtons{{
    {"", L"None"},
    {"cross", L"Cross"},
    {"circle", L"Circle"},
    {"square", L"Square"},
    {"triangle", L"Triangle"},
    {"l1", L"L1"},
    {"r1", L"R1"},
    {"l2", L"L2"},
    {"r2", L"R2"},
    {"l3", L"L3"},
    {"r3", L"R3"},
    {"options", L"OPTIONS"},
    {"touchpad_center", L"Touch Pad"},
    {"pad_up", L"D-pad up"},
    {"pad_down", L"D-pad down"},
    {"pad_left", L"D-pad left"},
    {"pad_right", L"D-pad right"},
}};

// Each paddle's place in PaddleButtons.
using PaddleBindings = std::array<int, Paddles.size()>;

// The button prompts, below the paddles: Settings::Game::button_prompts and its choices.
constexpr int PromptsTop = 592;
constexpr RECT PadBindingsButton{433, 592, 577, 614};
constexpr std::string_view KeyboardPrompts = "keyboard";
constexpr std::array<std::pair<const wchar_t*, std::string_view>, 7> PromptChoices{{
    {L"Automatic", "auto"},
    {L"PlayStation", "playstation"},
    {L"Xbox", "xbox"},
    {L"Nintendo Switch", "switch"},
    {L"Steam Deck", "steamdeck"},
    {L"Steam Controller", "steamcontroller"},
    {L"Keyboard", KeyboardPrompts}, // Listed when the program holds its pack, so it stays last.
}};

// The page scrolls down to it.
constexpr int ControllerPageBottom = 653;

// The minimum and maximum deadzone of each stick and trigger.
using Deadzones = std::array<std::array<int, 2>, Sticks.size()>;

// The Mouse && Keyboard tab.
constexpr int TouchSwipeTop = 88;
constexpr int TouchSwipeNoteTop = 108;
constexpr int MouseDpiTop = 154;
constexpr RECT KeyBindingsButton{18, 396, 178, 419};

struct Speed {
    int label;
    int bar;
    int value;
    const wchar_t* text;
    int top;
    int (EmulatorSettingsImpl::*get)() const;
    void (EmulatorSettingsImpl::*set)(const int&, bool);
    int low = MinMouseSpeed;
    int high = MaxMouseSpeed;
};

struct Camera {
    int group;
    const wchar_t* text;
    RECT area;
    std::array<Speed, 2> speeds;
};

constexpr std::array Cameras{
    Camera{IdFootGroup,
           L"On Foot Camera",
           {18, 202, 290, 322},
           {Speed{IdFootHorizontalLabel, IdFootHorizontal, IdFootHorizontalValue,
                  L"Horizontal Sensitivity", 220, &EmulatorSettingsImpl::GetMouseFootHorizontal,
                  &EmulatorSettingsImpl::SetMouseFootHorizontal},
            Speed{IdFootVerticalLabel, IdFootVertical, IdFootVerticalValue, L"Vertical Sensitivity",
                  268, &EmulatorSettingsImpl::GetMouseFootVertical,
                  &EmulatorSettingsImpl::SetMouseFootVertical}}},
    Camera{IdShiftGroup,
           L"Gravity Shift Camera",
           {300, 202, 577, 322},
           {Speed{IdShiftHorizontalLabel, IdShiftHorizontal, IdShiftHorizontalValue,
                  L"Horizontal Sensitivity", 220, &EmulatorSettingsImpl::GetMouseShiftHorizontal,
                  &EmulatorSettingsImpl::SetMouseShiftHorizontal},
            Speed{IdShiftVerticalLabel, IdShiftVertical, IdShiftVerticalValue,
                  L"Vertical Sensitivity", 268, &EmulatorSettingsImpl::GetMouseShiftVertical,
                  &EmulatorSettingsImpl::SetMouseShiftVertical}}},
};

// Below the groups, one on each side: of the stick and the mouse.
constexpr std::array SpecialCameras{
    Speed{IdAttackCameraLabel, IdAttackCamera, IdAttackCameraValue,
          L"Special Attack Camera Sensitivity", 334,
          &EmulatorSettingsImpl::GetSpecialAttackCameraSensitivity,
          &EmulatorSettingsImpl::SetSpecialAttackCameraSensitivity, 0, MaxCameraSpeed},
    Speed{IdSlideCameraLabel, IdSlideCamera, IdSlideCameraValue,
          L"Gravity Slide Camera Sensitivity", 334,
          &EmulatorSettingsImpl::GetSlideCameraSensitivity,
          &EmulatorSettingsImpl::SetSlideCameraSensitivity, 0, MaxCameraSpeed},
};

template <typename Function>
void EachSpeed(const Function& function) {
    for (const Camera& camera : Cameras) {
        std::ranges::for_each(camera.speeds, function);
    }
    std::ranges::for_each(SpecialCameras, function);
}

struct Pad {
    std::wstring name;
    std::string guid;
};

struct Row {
    int label;
    int combo;
    const wchar_t* text;
    int top;
};

// How far a wheel notch or a scroll bar arrow scrolls a page.
constexpr int RowStep = 29;

// Rows 29 to 30 pixels apart, the original's spacing.
constexpr std::array Rows{
    Row{IdMonitorLabel, IdMonitor, L"Monitor", 182},
    Row{IdResolutionLabel, IdResolution, L"Monitor Resolution", 211},
    Row{IdRefreshLabel, IdRefresh, L"Refresh Rate", 241},
    Row{IdVSyncLabel, IdVSync, L"VSync", 270},
    Row{IdFrameRateLabel, IdFrameRate, L"FPS Cap", 299},
    Row{IdAspectLabel, IdAspect, L"Aspect Ratio", 328},
    Row{IdRenderSizeLabel, IdRenderSize, L"Render Resolution", 357},
    Row{IdLanguageLabel, IdLanguage, L"Language", 386},
};

// The Sound tab.
constexpr std::array SoundRows{
    Row{IdAudioBackendLabel, IdAudioBackend, L"Audio Backend", 88},
    Row{IdAudioDeviceLabel, IdAudioDevice, L"Audio Device", 117},
    Row{IdPadSpeakerDeviceLabel, IdPadSpeakerDevice, L"DS4 Speaker Device", 146},
};
constexpr int VolumeTop = 186;
constexpr int MaxVolume = 500; // The volume hotkeys' limit.
// The HDR settings right of the rows, on their lines: a check box, then each list below its label.
constexpr int HdrLeft = 433;
constexpr int HdrWidth = 144;
constexpr int HdrTop = 184;
constexpr int HdrListDrop = 29;
constexpr std::array HdrRows{
    Row{IdHdrPeakLabel, IdHdrPeak, L"HDR Peak Brightness", 212},
    Row{IdHdrWhiteLabel, IdHdrWhite, L"HDR Paper White", 270},
};

constexpr Row MenuStyleRow{IdMenuStyleLabel, IdMenuStyle, L"Menu Style", 328};

constexpr int CrashCatcherTop = 413;

// In the order of Settings::VSync.
constexpr std::array VSyncNames{L"Off", L"Double Buffered", L"Triple Buffered"};

// The Graphics tab: the preset across the top, each setting's choice in two columns of rows 26
// pixels apart, then the note.
constexpr int PresetTop = 88;
constexpr int PassTop = 118;
constexpr int PassStep = 26;
constexpr int GraphicsNoteTop = 342;

struct GraphicsColumn {
    int label_left;
    int label_width;
    int combo_left;
    int combo_width;
};

// Each column's labels fit their longest translation, 130 and 170 pixels.
constexpr GraphicsColumn LeftColumn{LabelLeft, 130, 152, 122};
constexpr GraphicsColumn RightColumn{280, 170, 454, 123};

// In the order of Settings::Quality.
constexpr std::array<const wchar_t*, 6> QualityChoices{L"Max",    L"High", L"PS4 Original",
                                                       L"Medium", L"Low",  L"Off"};
constexpr std::array<const wchar_t*, 2> SwitchChoices{L"On", L"Off"};
// In the order of Settings::AnisotropyLevels.
constexpr std::array<const wchar_t*, 5> AnisotropyChoices{L"Off", L"2x", L"4x", L"8x", L"16x"};
// In the order of Settings::DetailLevels.
constexpr std::array<const wchar_t*, 7> DetailChoices{L"25%",  L"50%",  L"75%", L"PS4 Original",
                                                      L"150%", L"200%", L"250%"};
// In the order of Settings::FieldOfViewLevels.
constexpr std::array<const wchar_t*, 15> FieldOfViewChoices{
    L"80%",  L"85%",  L"90%",  L"95%",  L"PS4 Original", L"105%", L"110%", L"115%",
    L"120%", L"125%", L"130%", L"135%", L"140%",         L"145%", L"150%"};
// In the order of Settings::ScreenShakeLevels.
constexpr std::array<const wchar_t*, 11> ScreenShakeChoices{L"Off", L"10%", L"20%",         L"30%",
                                                            L"40%", L"50%", L"60%",         L"70%",
                                                            L"80%", L"90%", L"PS4 Original"};
// In MB; 0 for the memory the driver gives.
constexpr std::array<u32, 9> TextureStreamingSizes{0,    1024, 2048,  3072, 4096,
                                                   6144, 8192, 12288, 16384};
constexpr std::array<const wchar_t*, 9> TextureStreamingChoices{
    L"Auto", L"1 GB", L"2 GB", L"3 GB", L"4 GB", L"6 GB", L"8 GB", L"12 GB", L"16 GB"};

// The index of value in values, or -1, for which a combo box shows nothing.
template <typename Value, size_t Count>
constexpr int IndexOf(const std::array<Value, Count>& values, Value value) {
    const auto found = std::ranges::find(values, value);
    return found != values.end() ? static_cast<int>(found - values.begin()) : -1;
}

// A setting's choice in a list, and the setting for a choice.
struct GraphicsRow {
    int label;
    int combo;
    const wchar_t* text;
    GraphicsColumn column;
    int row;
    std::span<const wchar_t* const> choices;
    int (*get)(const Settings::Values&);
    void (*set)(Settings::Values&, int);
};

template <bool Settings::Graphics::* Switch>
constexpr GraphicsRow SwitchRow(int label, int combo, const wchar_t* text, GraphicsColumn column,
                                int row) {
    return {label,
            combo,
            text,
            column,
            row,
            SwitchChoices,
            [](const Settings::Values& values) { return values.graphics.*Switch ? 0 : 1; },
            [](Settings::Values& values, int choice) { values.graphics.*Switch = choice == 0; }};
}

using Settings::Graphics;

constexpr std::array GraphicsRows{
    GraphicsRow{
        IdShadowsLabel, IdShadows, L"Shadows", LeftColumn, 0, QualityChoices,
        [](const Settings::Values& values) { return static_cast<int>(values.graphics.shadows); },
        [](Settings::Values& values, int choice) {
            values.graphics.shadows = static_cast<Settings::Quality>(choice);
        }},
    SwitchRow<&Graphics::ambient_occlusion>(IdOcclusionLabel, IdOcclusion, L"Ambient Occlusion",
                                            LeftColumn, 1),
    SwitchRow<&Graphics::depth_of_field>(IdDepthOfFieldLabel, IdDepthOfField, L"Depth of Field",
                                         LeftColumn, 2),
    SwitchRow<&Graphics::bloom>(IdBloomLabel, IdBloom, L"Bloom", LeftColumn, 3),
    SwitchRow<&Graphics::antialiasing>(IdAntialiasLabel, IdAntialias, L"Anti-Aliasing", LeftColumn,
                                       4),
    GraphicsRow{IdAnisotropyLabel, IdAnisotropy, L"Anisotropic Filtering", RightColumn, 0,
                AnisotropyChoices,
                [](const Settings::Values& values) {
                    return IndexOf(Settings::AnisotropyLevels,
                                   values.graphics.anisotropic_filtering);
                },
                [](Settings::Values& values, int choice) {
                    values.graphics.anisotropic_filtering = Settings::AnisotropyLevels[choice];
                }},
    GraphicsRow{IdTextureStreamingLabel, IdTextureStreaming, L"Texture Streaming", RightColumn, 1,
                TextureStreamingChoices,
                [](const Settings::Values& values) {
                    return IndexOf(TextureStreamingSizes, values.texture_streaming_mb);
                },
                [](Settings::Values& values, int choice) {
                    values.texture_streaming_mb = TextureStreamingSizes[choice];
                }},
    GraphicsRow{IdDetailLabel, IdDetail, L"Level of Detail", RightColumn, 2, DetailChoices,
                [](const Settings::Values& values) {
                    return IndexOf(Settings::DetailLevels, values.graphics.detail_distance);
                },
                [](Settings::Values& values, int choice) {
                    values.graphics.detail_distance = Settings::DetailLevels[choice];
                }},
    GraphicsRow{IdFieldOfViewLabel, IdFieldOfView, L"Field of View", RightColumn, 3,
                FieldOfViewChoices,
                [](const Settings::Values& values) {
                    return IndexOf(Settings::FieldOfViewLevels, values.graphics.field_of_view);
                },
                [](Settings::Values& values, int choice) {
                    values.graphics.field_of_view = Settings::FieldOfViewLevels[choice];
                }},
    GraphicsRow{IdScreenShakeLabel, IdScreenShake, L"Screen Shake", RightColumn, 4,
                ScreenShakeChoices,
                [](const Settings::Values& values) {
                    return IndexOf(Settings::ScreenShakeLevels, values.graphics.screen_shake);
                },
                [](Settings::Values& values, int choice) {
                    values.graphics.screen_shake = Settings::ScreenShakeLevels[choice];
                }},
};

struct Monitor {
    std::wstring device;
    std::wstring label;
    RECT area;
    bool primary;
    int number;
};

struct Size {
    u32 width;
    u32 height;
    std::vector<u32> rates;
};

struct Modes {
    std::vector<Size> sizes;
    u32 current_width = 0;
    u32 current_height = 0;
    u32 current_rate = 0;
};

struct Dialog {
    const Art* art = nullptr;
    Settings::Values values;
    std::vector<Monitor> monitors;
    Modes modes;
    UINT dpi = USER_DEFAULT_SCREEN_DPI;
    HFONT font = nullptr;
    HBITMAP banner = nullptr;
    HWND tab = nullptr;
    std::array<HWND, PageCount> pages{};
    std::vector<GamePatches::Extra> extras;
    // The audio device rows' choices, by the names the audio backend opens them by.
    std::vector<std::string> audio_devices;
    // The user on controller port 1, who signs in to shadNet; null when there is none.
    User* player = nullptr;
    // SDL's gamepads, started when the Controller tab is first shown, and those connected then.
    bool gamepads_started = false;
    std::vector<Pad> pads;
    // The user picked the gamepad for this run.
    bool pad_picked = false;
    // The default gamepad's GUID as Ok saves it; empty for none.
    std::string default_pad;
    // The input config that holds the stick deadzones and the touch pad swipe switch, and their
    // values in it.
    std::filesystem::path input_config;
    Deadzones deadzones{};
    PaddleBindings paddles{};
    bool touch_swipe = false;
    // The keys of the game's functions as the Key Bindings dialog left them, to save on Ok.
    std::optional<KeyBindings> key_bindings;
    // The pad's buttons as the Button Bindings dialog left them, to save on Ok.
    std::optional<Input::PadBindings::Map> pad_bindings;
    // The input config the hotkeys are in, and the hotkeys it holds and as edited.
    std::filesystem::path global_config;
    HotkeyInputs hotkeys_saved;
    HotkeyInputs hotkeys;
    // The pad buttons that open the trophy list in the game, there and as edited.
    std::string trophy_buttons_saved;
    std::string trophy_buttons;
    // Ok saved a change of the Paths tab, which the executable takes when it starts.
    bool restart = false;
};

int Scaled(const Dialog& dialog, int value) {
    return MulDiv(value, static_cast<int>(dialog.dpi), USER_DEFAULT_SCREEN_DPI);
}

// Labels a monitor as the original does: its output number and its adapter.
BOOL CALLBACK AddMonitor(HMONITOR handle, HDC, LPRECT, LPARAM data) {
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(handle, &info)) {
        return TRUE;
    }
    Monitor monitor{
        info.szDevice, {}, info.rcMonitor, (info.dwFlags & MONITORINFOF_PRIMARY) != 0, 0};
    size_t digits = monitor.device.size();
    while (digits > 0 && std::iswdigit(monitor.device[digits - 1])) {
        --digits;
    }
    if (digits < monitor.device.size()) {
        monitor.number = std::stoi(monitor.device.substr(digits));
    }
    std::wstring adapter;
    DISPLAY_DEVICEW device{};
    device.cb = sizeof(device);
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &device, 0); ++i) {
        if (monitor.device == device.DeviceName) {
            adapter = device.DeviceString;
            break;
        }
        device.cb = sizeof(device);
    }
    monitor.label = std::to_wstring(monitor.number) + L" (" + adapter + L")";
    reinterpret_cast<std::vector<Monitor>*>(data)->push_back(std::move(monitor));
    return TRUE;
}

std::vector<Monitor> ListMonitors() {
    std::vector<Monitor> monitors;
    EnumDisplayMonitors(nullptr, nullptr, &AddMonitor, reinterpret_cast<LPARAM>(&monitors));
    std::ranges::sort(monitors, {}, &Monitor::number);
    return monitors;
}

Modes ListModes(const std::wstring& device) {
    std::set<std::tuple<u32, u32, u32>> found;
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    for (DWORD i = 0; EnumDisplaySettingsExW(device.c_str(), i, &mode, 0); ++i) {
        if (mode.dmBitsPerPel == 32 && (mode.dmDisplayFlags & DM_INTERLACED) == 0 &&
            mode.dmPelsWidth >= 800 && mode.dmPelsHeight >= 600 && mode.dmDisplayFrequency > 1) {
            found.emplace(mode.dmPelsWidth, mode.dmPelsHeight, mode.dmDisplayFrequency);
        }
    }
    Modes modes;
    mode = {};
    mode.dmSize = sizeof(mode);
    if (EnumDisplaySettingsW(device.c_str(), ENUM_CURRENT_SETTINGS, &mode)) {
        modes.current_width = mode.dmPelsWidth;
        modes.current_height = mode.dmPelsHeight;
        modes.current_rate = mode.dmDisplayFrequency;
        found.emplace(mode.dmPelsWidth, mode.dmPelsHeight, mode.dmDisplayFrequency);
    }
    for (const auto& [width, height, rate] : found) {
        if (modes.sizes.empty() || modes.sizes.back().width != width ||
            modes.sizes.back().height != height) {
            modes.sizes.push_back({width, height, {}});
        }
        modes.sizes.back().rates.push_back(rate);
    }
    return modes;
}

HWND Item(const Dialog& dialog, int id) {
    for (const HWND page : dialog.pages) {
        if (const HWND item = GetDlgItem(page, id)) {
            return item;
        }
    }
    return nullptr;
}

// English text and the values its {N} markers name, shown in the language in use.
struct Phrase {
    std::wstring english;
    std::vector<std::wstring> values;

    Phrase(const wchar_t* text) : english{text} {}
    Phrase(std::wstring text) : english{std::move(text)} {}
    Phrase(std::wstring text, std::vector<std::wstring> named)
        : english{std::move(text)}, values{std::move(named)} {}

    std::wstring Shown() const {
        return Language::Text(english, values);
    }
};

// What each control and combo box item says in English, so a change of language can show it
// again. The dialog is modal: one at a time.
std::unordered_map<HWND, Phrase> g_texts;
std::unordered_map<HWND, std::vector<Phrase>> g_items;

void SetText(HWND control, Phrase text) {
    SetWindowTextW(control, text.Shown().c_str());
    g_texts.insert_or_assign(control, std::move(text));
}

void AddText(HWND combo, Phrase text) {
    SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.Shown().c_str()));
    g_items[combo].push_back(std::move(text));
}

void ClearItems(HWND combo) {
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    g_items.erase(combo);
}

int Tell(HWND window, const wchar_t* text, const wchar_t* title, UINT style) {
    return MessageBoxW(window, Language::Text(text).c_str(), Language::Text(title).c_str(), style);
}

std::wstring Wide(std::string_view text) {
    std::wstring wide(
        MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0),
        L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(),
                        static_cast<int>(wide.size()));
    return wide;
}

std::string Utf8(std::wstring_view text) {
    std::string narrow(WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                           nullptr, 0, nullptr, nullptr),
                       '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), narrow.data(),
                        static_cast<int>(narrow.size()), nullptr, nullptr);
    return narrow;
}

std::wstring Text(HWND control) {
    std::wstring text(static_cast<size_t>(GetWindowTextLengthW(control)) + 1, L'\0');
    text.resize(
        static_cast<size_t>(GetWindowTextW(control, text.data(), static_cast<int>(text.size()))));
    return text;
}

// The Online tab shows player 1's shadNet account.
void ShowOnline(Dialog& dialog) {
    UserManager& users = UserManagement;
    dialog.player = users.GetUserByPlayerIndex(1);
    if (dialog.player == nullptr && !users.GetUsers().user.empty()) {
        dialog.player = &users.GetUsers().user.front();
    }
    for (const int id : {IdOnlineIdLabel, IdOnlineId, IdPasswordLabel, IdPassword}) {
        EnableWindow(Item(dialog, id), dialog.player != nullptr);
    }
    if (dialog.player == nullptr) {
        return;
    }
    SetWindowTextW(Item(dialog, IdOnlineId), Wide(dialog.player->shadnet_npid).c_str());
    SetWindowTextW(Item(dialog, IdPassword), Wide(dialog.player->shadnet_password).c_str());
}

// The proxy online play connects through.
void ShowProxy(const Dialog& dialog, const Settings::Proxy& proxy) {
    SetWindowTextW(Item(dialog, IdProxyHost), Wide(proxy.host).c_str());
    SetWindowTextW(Item(dialog, IdProxyPort), std::to_wstring(proxy.port).c_str());
    SetWindowTextW(Item(dialog, IdProxyUsername), Wide(proxy.username).c_str());
    SetWindowTextW(Item(dialog, IdProxyPassword), Wide(proxy.password).c_str());
}

// A port that is none reads as the default one.
Settings::Proxy ReadProxy(const Dialog& dialog) {
    const auto read = [&dialog](int id) { return Utf8(Text(Item(dialog, id))); };
    Settings::Proxy proxy;
    proxy.host = read(IdProxyHost);
    proxy.host.erase(0, proxy.host.find_first_not_of(' '));
    proxy.host.erase(proxy.host.find_last_not_of(' ') + 1);
    if (const long port = std::wcstol(Text(Item(dialog, IdProxyPort)).c_str(), nullptr, 10);
        port >= 1 && port <= 65535) {
        proxy.port = static_cast<u32>(port);
    }
    proxy.username = read(IdProxyUsername);
    proxy.password = read(IdProxyPassword);
    return proxy;
}

// Writes player 1's account to users.json.
void SaveOnline(const Dialog& dialog) {
    if (dialog.player == nullptr) {
        return;
    }
    dialog.player->shadnet_npid = Utf8(Text(Item(dialog, IdOnlineId)));
    dialog.player->shadnet_password = Utf8(Text(Item(dialog, IdPassword)));
    dialog.player->shadnet_enabled =
        !dialog.player->shadnet_npid.empty() && !dialog.player->shadnet_password.empty();
    UserSettings.Save();
}

void Check(const Dialog& dialog, int id, bool on) {
    SendMessageW(Item(dialog, id), BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0);
}

// A list view's check box is its state image: 1 clear, 2 checked.
void CheckRow(HWND list, int row, bool on) {
    LVITEMW item{};
    item.stateMask = LVIS_STATEIMAGEMASK;
    item.state = INDEXTOSTATEIMAGEMASK(on ? 2 : 1);
    SendMessageW(list, LVM_SETITEMSTATE, static_cast<WPARAM>(row), reinterpret_cast<LPARAM>(&item));
}

bool RowChecked(HWND list, int row) {
    const LRESULT state =
        SendMessageW(list, LVM_GETITEMSTATE, static_cast<WPARAM>(row), LVIS_STATEIMAGEMASK);
    return (state & LVIS_STATEIMAGEMASK) == INDEXTOSTATEIMAGEMASK(2);
}

int Selected(HWND combo) {
    return static_cast<int>(SendMessageW(combo, CB_GETCURSEL, 0, 0));
}

void Select(HWND combo, int index) {
    SendMessageW(combo, CB_SETCURSEL, static_cast<WPARAM>(index), 0);
}

// The place of a value among its choices, or -1, which selects none, for one the list lacks.
template <size_t Count>
int ChoiceOf(const std::array<u32, Count>& choices, u32 value) {
    const auto found = std::ranges::find(choices, value);
    return found != choices.end() ? static_cast<int>(found - choices.begin()) : -1;
}

bool Checked(const Dialog& dialog, int id) {
    return SendMessageW(Item(dialog, id), BM_GETCHECK, 0, 0) == BST_CHECKED;
}

void ShowPaths(const Dialog& dialog, const std::filesystem::path& game, bool global) {
    SetWindowTextW(Item(dialog, IdGameFolder),
                   (game.empty() ? Common::FS::GetExecutableDirectory() : game).c_str());
    Check(dialog, IdPortableFolder, !global);
    Check(dialog, IdGlobalFolder, global);
}

// Sets the game's folder, which SaveController saves, and asks for the user folder's mode.
// Returns whether either changed.
bool SavePaths(const Dialog& dialog) {
    std::filesystem::path game{Text(Item(dialog, IdGameFolder))};
    // No folder stands for the executable's.
    if (game == Common::FS::GetExecutableDirectory()) {
        game.clear();
    }
    const bool game_changed = game != EmulatorSettings.GetGameDirectory();
    if (game_changed) {
        EmulatorSettings.SetGameDirectory(game);
    }
    const auto mode = Checked(dialog, IdGlobalFolder) ? Common::FS::UserFolderMode::Global
                                                      : Common::FS::UserFolderMode::Portable;
    const bool mode_changed = mode != Common::FS::GetUserFolderMode();
    if (mode_changed) {
        Common::FS::RequestUserFolderMode(mode);
    }
    return game_changed || mode_changed;
}

// Asks for a shadPS4 or GR2fork folder and, on the player's word, puts the saves found from it
// in the place of GRRport's, which stay beside them.
void ImportSave(HWND window) {
    const std::optional<std::filesystem::path> folder =
        PickFolder(window, Language::Text(L"Choose your shadPS4 or GR2fork folder"));
    if (!folder) {
        return;
    }
    const HCURSOR arrow = SetCursor(LoadCursorA(nullptr, IDC_WAIT));
    const Titles titles{Common::GravityRushRemasteredSerials.begin(),
                        Common::GravityRushRemasteredSerials.end()};
    const std::filesystem::path found = FindSaveData(*folder, ShadPs4Folder(), titles);
    SetCursor(arrow);
    if (found.empty()) {
        Tell(window, L"No savedata found.", L"Import Save", MB_OK | MB_ICONWARNING);
        return;
    }
    const std::wstring title = Language::Text(L"Import Save");
    const std::array<std::wstring, 1> from{found.wstring()};
    if (MessageBoxW(window,
                    Language::Text(
                        L"Import save?\n{0}\n\nYour current save folder will be backed up.", from)
                        .c_str(),
                    title.c_str(), MB_YESNO | MB_ICONQUESTION) != IDYES) {
        return;
    }
    SetCursor(LoadCursorA(nullptr, IDC_WAIT));
    const std::optional<std::filesystem::path> backup =
        ImportSaveData(found, Common::FS::GetUserPath(Common::FS::PathType::SaveDataDir), titles);
    SetCursor(arrow);
    if (!backup) {
        Tell(window, L"The save could not be imported. Your saves are unchanged.", L"Import Save",
             MB_OK | MB_ICONWARNING);
    } else if (backup->empty()) {
        Tell(window, L"The save was imported.", L"Import Save", MB_OK | MB_ICONINFORMATION);
    } else {
        const std::array<std::wstring, 1> kept{backup->wstring()};
        MessageBoxW(
            window,
            Language::Text(L"The save was imported. Your earlier saves are in\n{0}", kept).c_str(),
            title.c_str(), MB_OK | MB_ICONINFORMATION);
    }
}

// A config line without its comment and spaces, as the input config parser reads it.
std::string Compact(std::string_view line) {
    std::string compact(line.substr(0, line.find('#')));
    std::erase_if(compact, [](unsigned char c) { return std::isspace(c) != 0; });
    return compact;
}

std::string DeadzonePrefix(const Stick& stick) {
    return "analog_deadzone=" + std::string(stick.name) + ",";
}

// A stick without a deadzone line keeps the parser's 1 and 127.
Deadzones ReadDeadzones(const std::filesystem::path& file) {
    Deadzones deadzones;
    deadzones.fill({DeadzoneLow, DeadzoneHigh});
    std::ifstream in(file);
    for (std::string line; std::getline(in, line);) {
        const std::string compact = Compact(line);
        for (size_t i = 0; i < Sticks.size(); ++i) {
            const std::string prefix = DeadzonePrefix(Sticks[i]);
            if (!compact.starts_with(prefix)) {
                continue;
            }
            const char* const last = compact.data() + compact.size();
            int low = 0;
            int high = 0;
            const auto [comma, low_error] =
                std::from_chars(compact.data() + prefix.size(), last, low);
            if (low_error != std::errc{} || comma == last || *comma != ',') {
                continue;
            }
            const auto [end, high_error] = std::from_chars(comma + 1, last, high);
            if (high_error == std::errc{} && end == last) {
                deadzones[i] = {std::clamp(low, DeadzoneLow, DeadzoneHigh),
                                std::clamp(high, DeadzoneLow, DeadzoneHigh)};
            }
        }
    }
    return deadzones;
}

// A line of the input config to write: the start of the line it replaces, as Compact gives it,
// and the line.
struct ConfigLine {
    std::string prefix;
    std::string line;
};

// Rewrites the input config's lines that start with each prefix and adds the missing ones at its
// end.
bool SaveConfigLines(const std::filesystem::path& file, const std::vector<ConfigLine>& changes) {
    std::vector<std::string> lines;
    {
        std::ifstream in(file);
        for (std::string line; std::getline(in, line);) {
            lines.push_back(std::move(line));
        }
    }
    std::vector<bool> written(changes.size());
    for (std::string& line : lines) {
        const std::string compact = Compact(line);
        for (size_t i = 0; i < changes.size(); ++i) {
            if (compact.starts_with(changes[i].prefix)) {
                line = changes[i].line;
                written[i] = true;
            }
        }
    }
    for (size_t i = 0; i < changes.size(); ++i) {
        if (!written[i]) {
            lines.push_back(changes[i].line);
        }
    }
    std::ofstream out(file, std::ios::trunc);
    for (const std::string& line : lines) {
        out << line << '\n';
    }
    return !out.fail();
}

std::vector<ConfigLine> DeadzoneLines(const Deadzones& deadzones) {
    std::vector<ConfigLine> lines;
    for (size_t i = 0; i < Sticks.size(); ++i) {
        lines.push_back(
            {DeadzonePrefix(Sticks[i]), "analog_deadzone = " + std::string(Sticks[i].name) + ", " +
                                            std::to_string(deadzones[i][0]) + ", " +
                                            std::to_string(deadzones[i][1])});
    }
    return lines;
}

// The paddle and the button of a line such as "cross=l4", or nothing for any other line.
std::optional<std::pair<size_t, int>> PaddleLine(std::string_view compact) {
    const size_t equals = compact.find('=');
    if (equals == std::string_view::npos || equals == 0) {
        return std::nullopt;
    }
    const std::string_view input = compact.substr(equals + 1);
    const auto paddle = std::ranges::find_if(Paddles, [&](const Paddle& candidate) {
        return input == candidate.name || input == candidate.short_name;
    });
    const auto button = std::ranges::find(PaddleButtons, compact.substr(0, equals),
                                          [](const auto& candidate) { return candidate.first; });
    if (paddle == Paddles.end() || button == PaddleButtons.end()) {
        return std::nullopt;
    }
    return std::pair{static_cast<size_t>(paddle - Paddles.begin()),
                     static_cast<int>(button - PaddleButtons.begin())};
}

// A paddle's first line counts.
PaddleBindings ReadPaddles(const std::filesystem::path& file) {
    PaddleBindings paddles{};
    std::ifstream in(file);
    for (std::string line; std::getline(in, line);) {
        const auto bound = PaddleLine(Compact(line));
        if (bound && paddles[bound->first] == 0) {
            paddles[bound->first] = bound->second;
        }
    }
    return paddles;
}

// Puts the paddles' lines at the input config's end, beside the buttons' own lines.
bool SavePaddles(const std::filesystem::path& file, const PaddleBindings& paddles) {
    std::vector<std::string> lines;
    {
        std::ifstream in(file);
        if (!in) {
            return false;
        }
        for (std::string line; std::getline(in, line);) {
            if (!PaddleLine(Compact(line))) {
                lines.push_back(std::move(line));
            }
        }
    }
    for (size_t i = 0; i < paddles.size(); ++i) {
        if (paddles[i] > 0) {
            lines.push_back(std::string(PaddleButtons[paddles[i]].first) + " = " +
                            std::string(Paddles[i].name));
        }
    }
    std::ofstream out(file, std::ios::trunc);
    for (const std::string& line : lines) {
        out << line << '\n';
    }
    return !out.fail();
}

constexpr std::string_view TouchSwipePrefix = "touchpad_swipe_enabled=";

// Whether the input config turns touch pad swipes on: its last touchpad_swipe_enabled line.
bool ReadTouchSwipe(const std::filesystem::path& file) {
    bool on = false;
    std::ifstream in(file);
    for (std::string line; std::getline(in, line);) {
        const std::string compact = Compact(line);
        if (compact.starts_with(TouchSwipePrefix)) {
            const std::string_view value =
                std::string_view{compact}.substr(TouchSwipePrefix.size());
            on = value == "true" || value == "1";
        }
    }
    return on;
}

constexpr std::string_view TrophyButtonsPrefix = "hotkey_trophy_list_pad=";

// The global input config's pad buttons for the trophy list: its last line of them.
std::string ReadTrophyButtons(const std::filesystem::path& file) {
    std::string inputs;
    std::ifstream in(file);
    for (std::string line; std::getline(in, line);) {
        const std::string compact = Compact(line);
        if (compact.starts_with(TrophyButtonsPrefix)) {
            inputs = compact.substr(TrophyButtonsPrefix.size());
        }
    }
    return inputs == "unmapped" ? std::string{} : inputs;
}

Deadzones DefaultDeadzones() {
    Deadzones deadzones{};
    for (size_t i = 0; i < Sticks.size(); ++i) {
        for (size_t j = 0; j < Sticks[i].sliders.size(); ++j) {
            deadzones[i][j] = Sticks[i].sliders[j].fallback;
        }
    }
    return deadzones;
}

void ShowDeadzones(const Dialog& dialog, const Deadzones& deadzones) {
    for (size_t i = 0; i < Sticks.size(); ++i) {
        for (size_t j = 0; j < Sticks[i].sliders.size(); ++j) {
            const Slider& slider = Sticks[i].sliders[j];
            SendMessageW(Item(dialog, slider.bar), TBM_SETPOS, TRUE, deadzones[i][j]);
            SetWindowTextW(Item(dialog, slider.value), std::to_wstring(deadzones[i][j]).c_str());
        }
    }
}

Deadzones ShownDeadzones(const Dialog& dialog) {
    Deadzones deadzones{};
    for (size_t i = 0; i < Sticks.size(); ++i) {
        for (size_t j = 0; j < Sticks[i].sliders.size(); ++j) {
            deadzones[i][j] = static_cast<int>(
                SendMessageW(Item(dialog, Sticks[i].sliders[j].bar), TBM_GETPOS, 0, 0));
        }
    }
    return deadzones;
}

void ShowVolumeValue(const Dialog& dialog, LRESULT value) {
    SetWindowTextW(Item(dialog, IdVolumeValue), (std::to_wstring(value) + L"%").c_str());
}

void ShowVolume(const Dialog& dialog, int value) {
    SendMessageW(Item(dialog, IdVolume), TBM_SETPOS, TRUE, value);
    ShowVolumeValue(dialog, value);
}

void ShowPaddles(const Dialog& dialog, const PaddleBindings& paddles) {
    for (size_t i = 0; i < paddles.size(); ++i) {
        Select(Item(dialog, IdPaddle + static_cast<int>(i)), paddles[i]);
    }
}

PaddleBindings ShownPaddles(const Dialog& dialog) {
    PaddleBindings paddles{};
    for (size_t i = 0; i < paddles.size(); ++i) {
        paddles[i] = std::max(Selected(Item(dialog, IdPaddle + static_cast<int>(i))), 0);
    }
    return paddles;
}

std::wstring DegreesPerSecond(LRESULT value) {
    return std::to_wstring(value) + L"\xb0/s";
}

void ShowGyroDeadzone(const Dialog& dialog, int value) {
    SendMessageW(Item(dialog, IdGyroDeadzone), TBM_SETPOS, TRUE, value);
    SetWindowTextW(Item(dialog, IdGyroDeadzoneValue), DegreesPerSecond(value).c_str());
}

void ShowMouseDpi(const Dialog& dialog, int value) {
    SendMessageW(Item(dialog, IdMouseDpi), TBM_SETPOS, TRUE, value);
    SetWindowTextW(Item(dialog, IdMouseDpiValue), (std::to_wstring(value) + L"%").c_str());
}

void ShowMouseSpeed(const Dialog& dialog, const Speed& speed, int value) {
    SendMessageW(Item(dialog, speed.bar), TBM_SETPOS, TRUE, value);
    SetWindowTextW(Item(dialog, speed.value), (std::to_wstring(value) + L"%").c_str());
}

// The number beside a slider follows it.
void ShowSliderValue(const Dialog& dialog, HWND bar) {
    const LRESULT value = SendMessageW(bar, TBM_GETPOS, 0, 0);
    if (GetDlgCtrlID(bar) == IdVolume) {
        ShowVolumeValue(dialog, value);
        return;
    }
    if (GetDlgCtrlID(bar) == IdMouseDpi) {
        SetWindowTextW(Item(dialog, IdMouseDpiValue), (std::to_wstring(value) + L"%").c_str());
    }
    if (GetDlgCtrlID(bar) == IdGyroDeadzone) {
        SetWindowTextW(Item(dialog, IdGyroDeadzoneValue), DegreesPerSecond(value).c_str());
    }
    EachSpeed([&](const Speed& speed) {
        if (speed.bar == GetDlgCtrlID(bar)) {
            SetWindowTextW(Item(dialog, speed.value), (std::to_wstring(value) + L"%").c_str());
        }
    });
    for (const Stick& stick : Sticks) {
        for (const Slider& slider : stick.sliders) {
            if (slider.bar == GetDlgCtrlID(bar)) {
                SetWindowTextW(Item(dialog, slider.value), std::to_wstring(value).c_str());
            }
        }
    }
}

// The prompts whose names the Button Bindings dialog gives the pad's buttons: the Button Prompts
// choice, PlayStation for the keyboard's.
std::string PadNamesLayout(const Dialog& dialog) {
    const int chosen = Selected(Item(dialog, IdPrompts));
    std::string_view layout = chosen >= 0 ? PromptChoices[chosen].second : "auto";
    if (layout == "auto") {
        layout = PromptPacks::AutomaticLayout();
    }
    return std::string(layout == KeyboardPrompts ? "playstation" : layout);
}

void ShowTrophyButtons(const Dialog& dialog) {
    SetText(Item(dialog, IdTrophyButtons),
            Phrase{L"{0}", {ButtonsText(dialog.trophy_buttons, PadNamesLayout(dialog))}});
}

// Takes pad buttons for the trophy list. The game gives a single button that does something else
// already to that, so such a button is turned down.
void ChangeTrophyButtons(HWND window, Dialog& dialog) {
    const std::wstring label = Language::Text(L"Trophy List in Game");
    std::string inputs = CaptureButtons(window, dialog.font, dialog.dpi, label);
    if (inputs.empty()) {
        return;
    }
    std::wstring use = ButtonUse(
        dialog.pad_bindings ? *dialog.pad_bindings : Input::PadBindings::Read(dialog.input_config),
        inputs);
    const PaddleBindings paddles = ShownPaddles(dialog);
    for (size_t i = 0; i < paddles.size(); ++i) {
        if (paddles[i] > 0 && inputs == Paddles[i].name) {
            use = Language::Text(PaddleButtons[paddles[i]].second);
        }
    }
    if (!use.empty()) {
        const std::array<std::wstring, 3> values{ButtonsText(inputs, PadNamesLayout(dialog)), use,
                                                 label};
        MessageBoxW(
            window,
            Language::Text(L"{0} is already used by {1}; {2} keeps its key.", values).c_str(),
            label.c_str(), MB_OK | MB_ICONWARNING);
        return;
    }
    dialog.trophy_buttons = std::move(inputs);
    ShowTrophyButtons(dialog);
}

// The gamepads connected now, in SDL's order.
std::vector<Pad> ListPads() {
    std::vector<Pad> pads;
    SDL_UpdateJoysticks();
    int count = 0;
    SDL_JoystickID* const ids = SDL_GetGamepads(&count);
    if (ids == nullptr) {
        return pads;
    }
    for (int i = 0; i < count; ++i) {
        pads.push_back(
            {Wide(Input::SelectedPad::NameOf(ids[i])), Input::SelectedPad::GuidOf(ids[i])});
    }
    SDL_free(ids);
    return pads;
}

// The last 16 digits of a GUID.
Phrase PadId(std::string_view guid) {
    return {L"ID: {0}", {Wide(guid.substr(guid.size() > 16 ? guid.size() - 16 : 0))}};
}

void ShowActivePadId(const Dialog& dialog) {
    const int pad = Selected(Item(dialog, IdActivePad));
    const bool listed = pad >= 0 && pad < static_cast<int>(dialog.pads.size());
    SetText(Item(dialog, IdActivePadId), listed ? PadId(dialog.pads[pad].guid) : Phrase{L"n/a"});
}

void ShowDefaultPad(const Dialog& dialog) {
    const auto pad = std::ranges::find(dialog.pads, dialog.default_pad, &Pad::guid);
    const bool connected = !dialog.default_pad.empty() && pad != dialog.pads.end();
    const Phrase missing =
        dialog.default_pad.empty() ? L"No default selected" : L"Default controller not connected";
    // A gamepad's name is shown as SDL gives it.
    SetText(Item(dialog, IdDefaultPadName), connected ? Phrase{L"{0}", {pad->name}} : missing);
    SetText(Item(dialog, IdDefaultPadId), connected ? PadId(pad->guid) : Phrase{L"n/a"});
}

// Lists the gamepads again. The one shown stays chosen; at first it is the one player 1 gets.
void ShowPads(Dialog& dialog) {
    if (!dialog.gamepads_started) {
        dialog.gamepads_started = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
    }
    const HWND combo = Item(dialog, IdActivePad);
    const int shown = Selected(combo);
    const std::string kept = shown >= 0 && shown < static_cast<int>(dialog.pads.size())
                                 ? dialog.pads[shown].guid
                                 : Input::SelectedPad::Guid();
    dialog.pads = dialog.gamepads_started ? ListPads() : std::vector<Pad>{};
    ClearItems(combo);
    if (dialog.pads.empty()) {
        AddText(combo, L"No gamepads detected");
    }
    for (size_t i = 0; i < dialog.pads.size(); ++i) {
        AddText(combo, Phrase{L"{0}: {1}", {std::to_wstring(i + 1), dialog.pads[i].name}});
    }
    const auto pad = std::ranges::find(dialog.pads, kept, &Pad::guid);
    Select(combo, pad != dialog.pads.end() ? static_cast<int>(pad - dialog.pads.begin()) : 0);
    EnableWindow(Item(dialog, IdSetDefaultPad), !dialog.pads.empty());
    ShowActivePadId(dialog);
    ShowDefaultPad(dialog);
}

// The Controller tab shows config.json's controller settings and the deadzones of the input
// config the game reads, and the Mouse && Keyboard tab config.json's mouse speeds and the input
// config's touch pad swipe switch. The gamepads are listed when the tab is shown.
void ShowController(Dialog& dialog) {
    for (const Toggle& toggle : Toggles) {
        Check(dialog, toggle.id, (EmulatorSettings.*toggle.get)());
    }
    ShowMouseDpi(dialog, std::clamp(EmulatorSettings.GetMouseDpi(), MinMouseDpi, MaxMouseDpi));
    EachSpeed([&](const Speed& speed) {
        ShowMouseSpeed(dialog, speed,
                       std::clamp((EmulatorSettings.*speed.get)(), speed.low, speed.high));
    });
    ShowGyroDeadzone(dialog, std::clamp(EmulatorSettings.GetGyroDeadzone(), 0, MaxGyroDeadzone));
    dialog.input_config = Input::GetInputConfigFile(
        EmulatorSettings.IsUseUnifiedInputConfig() ? "default" : GameCheck::TitleId());
    dialog.global_config = Input::GetInputConfigFile("global");
    dialog.hotkeys_saved = ReadHotkeys(dialog.global_config);
    dialog.hotkeys = dialog.hotkeys_saved;
    dialog.trophy_buttons_saved = ReadTrophyButtons(dialog.global_config);
    dialog.trophy_buttons = dialog.trophy_buttons_saved;
    dialog.deadzones = ReadDeadzones(dialog.input_config);
    ShowDeadzones(dialog, dialog.deadzones);
    dialog.paddles = ReadPaddles(dialog.input_config);
    ShowPaddles(dialog, dialog.paddles);
    dialog.touch_swipe = ReadTouchSwipe(dialog.input_config);
    Check(dialog, IdTouchSwipe, dialog.touch_swipe);
    dialog.default_pad = EmulatorSettings.GetDefaultControllerId();
}

// Saves the check boxes, the gyro deadzone, the mouse speeds and the default gamepad to config.json
// and the stick and trigger deadzones and the touch pad swipe switch to the input config. The
// gamepad picked plays as player 1 in this run.
void SaveController(HWND window, const Dialog& dialog) {
    for (const Toggle& toggle : Toggles) {
        (EmulatorSettings.*toggle.set)(Checked(dialog, toggle.id), false);
    }
    EmulatorSettings.SetGyroDeadzone(
        static_cast<int>(SendMessageW(Item(dialog, IdGyroDeadzone), TBM_GETPOS, 0, 0)), false);
    EmulatorSettings.SetMouseDpi(
        static_cast<int>(SendMessageW(Item(dialog, IdMouseDpi), TBM_GETPOS, 0, 0)), false);
    EachSpeed([&](const Speed& speed) {
        (EmulatorSettings.*speed.set)(
            static_cast<int>(SendMessageW(Item(dialog, speed.bar), TBM_GETPOS, 0, 0)), false);
    });
    EmulatorSettings.SetDefaultControllerId(dialog.default_pad);
    EmulatorSettings.Save();
    const int pad = Selected(Item(dialog, IdActivePad));
    if (dialog.pad_picked && pad >= 0 && pad < static_cast<int>(dialog.pads.size())) {
        Input::SelectedPad::Set(dialog.pads[pad].guid);
    }
    std::vector<ConfigLine> lines;
    const Deadzones deadzones = ShownDeadzones(dialog);
    if (deadzones != dialog.deadzones) {
        lines = DeadzoneLines(deadzones);
    }
    const bool touch_swipe = Checked(dialog, IdTouchSwipe);
    if (touch_swipe != dialog.touch_swipe) {
        lines.push_back({std::string(TouchSwipePrefix), std::string("touchpad_swipe_enabled = ") +
                                                            (touch_swipe ? "true" : "false")});
    }
    const PaddleBindings paddles = ShownPaddles(dialog);
    if ((!lines.empty() && !SaveConfigLines(dialog.input_config, lines)) ||
        (paddles != dialog.paddles && !SavePaddles(dialog.input_config, paddles))) {
        Tell(window, L"The input config could not be saved.", L"Controller",
             MB_OK | MB_ICONWARNING);
    }
}

// The audio device rows list the backend's devices, each named as the system names it.
void ShowAudioBackend(Dialog& dialog, u32 backend, const AudioDevices::Chosen& chosen) {
    Select(Item(dialog, IdAudioBackend), static_cast<int>(backend));
    dialog.audio_devices = AudioDevices::List(backend, chosen);
    for (const int combo : {IdAudioDevice, IdPadSpeakerDevice}) {
        ClearItems(Item(dialog, combo));
        for (const std::string& name : dialog.audio_devices) {
            AddText(Item(dialog, combo), name == AudioDevices::Default
                                             ? Phrase{L"Default Device"}
                                             : Phrase{L"{0}", {Wide(name)}});
        }
    }
    const auto index = [&](const std::string& name) {
        return static_cast<int>(std::ranges::find(dialog.audio_devices, name) -
                                dialog.audio_devices.begin());
    };
    Select(Item(dialog, IdAudioDevice), index(chosen.main));
    Select(Item(dialog, IdPadSpeakerDevice), index(chosen.pad_speaker));
}

bool SaveHotkeys(const Dialog& dialog) {
    std::vector<ConfigLine> lines;
    for (size_t i = 0; i < dialog.hotkeys.size(); ++i) {
        const std::string name(Input::KeyboardHotkeys[i].name);
        const std::string& inputs = dialog.hotkeys[i];
        // An unchanged hotkey keeps its lines: a config may give it several.
        if (inputs == dialog.hotkeys_saved[i]) {
            continue;
        }
        lines.push_back({name + "=", name + " = " + (inputs.empty() ? "unmapped" : inputs)});
    }
    if (dialog.trophy_buttons != dialog.trophy_buttons_saved) {
        lines.push_back({std::string(TrophyButtonsPrefix),
                         "hotkey_trophy_list_pad = " +
                             (dialog.trophy_buttons.empty() ? "unmapped" : dialog.trophy_buttons)});
    }
    return lines.empty() || SaveConfigLines(dialog.global_config, lines);
}

// Lists Automatic, with the monitor's current size, then the monitor's sizes.
void FillResolutions(Dialog& dialog, const Settings::Display& display) {
    const HWND combo = Item(dialog, IdResolution);
    ClearItems(combo);
    AddText(combo, Phrase{L"Automatic ({0})",
                          {std::to_wstring(dialog.modes.current_width) + L" x " +
                           std::to_wstring(dialog.modes.current_height)}});
    int chosen = 0;
    for (size_t i = 0; i < dialog.modes.sizes.size(); ++i) {
        const Size& size = dialog.modes.sizes[i];
        AddText(combo, std::to_wstring(size.width) + L" x " + std::to_wstring(size.height));
        if (!display.automatic_size && size.width == display.width &&
            size.height == display.height) {
            chosen = 1 + static_cast<int>(i);
        }
    }
    Select(combo, chosen);
}

// The index in the monitor's sizes of the size Monitor Resolution shows, or -1 for none.
int ShownMode(const Dialog& dialog) {
    const int shown = Selected(Item(dialog, IdResolution));
    if (shown > 0) {
        return shown - 1;
    }
    const auto current = std::ranges::find_if(dialog.modes.sizes, [&dialog](const Size& size) {
        return size.width == dialog.modes.current_width &&
               size.height == dialog.modes.current_height;
    });
    return shown == 0 && current != dialog.modes.sizes.end()
               ? static_cast<int>(current - dialog.modes.sizes.begin())
               : -1;
}

// A rate of 0 picks the monitor's current rate, or the highest when the size is not current.
void FillRates(Dialog& dialog, u32 rate) {
    const HWND combo = Item(dialog, IdRefresh);
    ClearItems(combo);
    const int size = ShownMode(dialog);
    if (size < 0) {
        return;
    }
    const std::vector<u32>& rates = dialog.modes.sizes[size].rates;
    int chosen = -1;
    int current = -1;
    for (size_t i = 0; i < rates.size(); ++i) {
        AddText(combo, std::to_wstring(rates[i]) + L" Hz");
        if (rates[i] == rate) {
            chosen = static_cast<int>(i);
        }
        if (rates[i] == dialog.modes.current_rate) {
            current = static_cast<int>(i);
        }
    }
    Select(combo, chosen >= 0    ? chosen
                  : current >= 0 ? current
                                 : static_cast<int>(rates.size()) - 1);
}

u32 ShownRate(const Dialog& dialog) {
    const HWND combo = Item(dialog, IdRefresh);
    const int index = Selected(combo);
    if (index < 0) {
        return 0;
    }
    std::array<wchar_t, 32> text{};
    if (SendMessageW(combo, CB_GETLBTEXTLEN, index, 0) >= static_cast<LRESULT>(text.size())) {
        return 0;
    }
    SendMessageW(combo, CB_GETLBTEXT, index, reinterpret_cast<LPARAM>(text.data()));
    return static_cast<u32>(std::wcstoul(text.data(), nullptr, 10));
}

void UpdateEnabled(const Dialog& dialog) {
    const bool fullscreen = Checked(dialog, IdFullscreen);
    const bool exclusive = fullscreen && Checked(dialog, IdExclusive);
    EnableWindow(Item(dialog, IdExclusive), fullscreen);
    EnableWindow(Item(dialog, IdResolutionLabel), !fullscreen || exclusive);
    EnableWindow(Item(dialog, IdResolution), !fullscreen || exclusive);
    EnableWindow(Item(dialog, IdRefreshLabel), exclusive);
    EnableWindow(Item(dialog, IdRefresh), exclusive);
    for (const Row& row : HdrRows) {
        EnableWindow(Item(dialog, row.label), Checked(dialog, IdHdr));
        EnableWindow(Item(dialog, row.combo), Checked(dialog, IdHdr));
    }
}

// Lists Automatic, with the size it takes on the monitor and at the aspect ratio shown, then the
// render sizes.
void FillRenderSizes(const Dialog& dialog, int chosen) {
    const HWND combo = Item(dialog, IdRenderSize);
    const int aspect = Selected(Item(dialog, IdAspect));
    const GamePatches::RenderSize& nearest = GamePatches::NearestSize(
        aspect >= 0 ? GamePatches::Aspects[aspect].name : std::string_view{},
        dialog.modes.current_width, dialog.modes.current_height);
    ClearItems(combo);
    AddText(combo, Phrase{L"Automatic ({0})", {Wide(nearest.name)}});
    for (const GamePatches::RenderSize& size : GamePatches::RenderSizes) {
        AddText(combo, Wide(size.name));
    }
    Select(combo, chosen);
}

// A frame rate the list does not hold shows as the game's own, which it runs at.
void ShowGame(const Dialog& dialog, const Settings::Game& game) {
    auto rate =
        std::ranges::find(GamePatches::FrameRates, game.frame_rate, &GamePatches::FrameRate::fps);
    if (rate == GamePatches::FrameRates.end()) {
        rate = std::ranges::find(GamePatches::FrameRates, GamePatches::OwnFrameRate,
                                 &GamePatches::FrameRate::fps);
    }
    Select(Item(dialog, IdFrameRate), static_cast<int>(rate - GamePatches::FrameRates.begin()));
    const auto aspect = std::ranges::find(GamePatches::Aspects, std::string_view{game.aspect},
                                          &GamePatches::Aspect::name);
    Select(Item(dialog, IdAspect), aspect != GamePatches::Aspects.end()
                                       ? static_cast<int>(aspect - GamePatches::Aspects.begin())
                                       : 0);
    const auto size =
        std::ranges::find(GamePatches::RenderSizes, std::string_view{game.render_size},
                          &GamePatches::RenderSize::name);
    const auto own_size = std::ranges::find(GamePatches::RenderSizes, std::string_view{"1080p"},
                                            &GamePatches::RenderSize::name);
    FillRenderSizes(
        dialog,
        game.render_size == GamePatches::AutomaticSize
            ? 0
            : 1 + static_cast<int>((size != GamePatches::RenderSizes.end() ? size : own_size) -
                                   GamePatches::RenderSizes.begin()));
    Select(Item(dialog, IdMenuStyle), game.vita_menus ? 0 : 1);
    // Prompts the list lacks select none.
    const auto prompts = std::ranges::find(PromptChoices, std::string_view{game.button_prompts},
                                           &decltype(PromptChoices)::value_type::second);
    Select(Item(dialog, IdPrompts), static_cast<int>(prompts - PromptChoices.begin()));
    const HWND list = Item(dialog, IdExtras);
    for (size_t i = 0; i < dialog.extras.size(); ++i) {
        const auto chosen = game.extras.find(dialog.extras[i].name);
        CheckRow(list, static_cast<int>(i),
                 chosen != game.extras.end() ? chosen->second : dialog.extras[i].listed_on);
    }
}

// Extras keep only the choices that differ from the patch file's flags.
Settings::Game ReadGame(const Dialog& dialog) {
    Settings::Game game = dialog.values.game;
    const int rate = Selected(Item(dialog, IdFrameRate));
    if (rate >= 0 && rate < static_cast<int>(GamePatches::FrameRates.size())) {
        game.frame_rate = GamePatches::FrameRates[rate].fps;
    }
    const int aspect = Selected(Item(dialog, IdAspect));
    if (aspect >= 0 && aspect < static_cast<int>(GamePatches::Aspects.size())) {
        game.aspect = std::string(GamePatches::Aspects[aspect].name);
    }
    const int size = Selected(Item(dialog, IdRenderSize));
    if (size == 0) {
        game.render_size = std::string(GamePatches::AutomaticSize);
    } else if (size > 0 && size <= static_cast<int>(GamePatches::RenderSizes.size())) {
        game.render_size = std::string(GamePatches::RenderSizes[size - 1].name);
    }
    game.vita_menus = Selected(Item(dialog, IdMenuStyle)) == 0;
    if (const int prompts = Selected(Item(dialog, IdPrompts)); prompts >= 0) {
        game.button_prompts = PromptChoices[prompts].second;
    }
    game.extras.clear();
    const HWND list = Item(dialog, IdExtras);
    for (size_t i = 0; i < dialog.extras.size(); ++i) {
        const bool on = RowChecked(list, static_cast<int>(i));
        if (on != dialog.extras[i].listed_on) {
            game.extras.emplace(dialog.extras[i].name, on);
        }
    }
    return game;
}

// The settings as the Display and Graphics tabs show them, for their preset.
Settings::Values ReadGraphics(const Dialog& dialog) {
    Settings::Values values = dialog.values;
    values.game = ReadGame(dialog);
    for (const GraphicsRow& row : GraphicsRows) {
        if (const int choice = Selected(Item(dialog, row.combo)); choice >= 0) {
            row.set(values, choice);
        }
    }
    return values;
}

// The preset the choices match, or Custom, the entry after the presets.
void ShowPreset(const Dialog& dialog) {
    Select(Item(dialog, IdPreset), static_cast<int>(Settings::MatchPreset(ReadGraphics(dialog))));
}

void ShowGraphics(const Dialog& dialog, const Settings::Values& values) {
    for (const GraphicsRow& row : GraphicsRows) {
        Select(Item(dialog, row.combo), row.get(values));
    }
    ShowPreset(dialog);
}

// Shows a preset's choices, on the other tabs as well for a handheld's.
void ApplyPreset(const Dialog& dialog, int index) {
    if (index >= 0 && index < static_cast<int>(Settings::Presets.size())) {
        const Settings::Preset& preset = Settings::Presets[index];
        const Settings::Values values = Settings::WithPreset(ReadGraphics(dialog), preset);
        ShowGame(dialog, values.game);
        if (preset.handheld) {
            Select(Item(dialog, IdVSync), static_cast<int>(values.display.vsync));
            Check(dialog, IdGyroSwap, true);
            Check(dialog, IdGyroYaw, true);
        }
        ShowGraphics(dialog, values);
    }
    ShowPreset(dialog);
}

void Show(Dialog& dialog, const Settings::Display& display) {
    Check(dialog, IdFullscreen, display.fullscreen);
    Check(dialog, IdExclusive, display.exclusive);
    int monitor = 0;
    for (size_t i = 0; i < dialog.monitors.size(); ++i) {
        const RECT& area = dialog.monitors[i].area;
        const bool chosen = display.monitor
                                ? PtInRect(&area, POINT{display.monitor->x, display.monitor->y})
                                : dialog.monitors[i].primary;
        if (chosen) {
            monitor = static_cast<int>(i);
        }
    }
    Select(Item(dialog, IdMonitor), monitor);
    dialog.modes = dialog.monitors.empty() ? Modes{} : ListModes(dialog.monitors[monitor].device);
    FillResolutions(dialog, display);
    FillRates(dialog, display.refresh_rate);
    Select(Item(dialog, IdVSync), static_cast<int>(display.vsync));
    Check(dialog, IdHdr, display.hdr);
    Select(Item(dialog, IdHdrPeak), ChoiceOf(Settings::HdrPeakLevels, display.hdr_peak_nits));
    Select(Item(dialog, IdHdrWhite),
           ChoiceOf(Settings::HdrPaperWhiteLevels, display.hdr_paper_white_nits));
    Check(dialog, IdCrashCatcher, display.gpu_crash_catcher);
    UpdateEnabled(dialog);
}

// The primary monitor is stored as none, so it follows the primary monitor when that changes.
Settings::Display Read(const Dialog& dialog) {
    Settings::Display display = dialog.values.display;
    display.fullscreen = Checked(dialog, IdFullscreen);
    display.exclusive = Checked(dialog, IdExclusive);
    display.gpu_crash_catcher = Checked(dialog, IdCrashCatcher);
    const int monitor = Selected(Item(dialog, IdMonitor));
    if (monitor >= 0 && monitor < static_cast<int>(dialog.monitors.size())) {
        const Monitor& chosen = dialog.monitors[monitor];
        display.monitor.reset();
        if (!chosen.primary) {
            display.monitor = Settings::Point{(chosen.area.left + chosen.area.right) / 2,
                                              (chosen.area.top + chosen.area.bottom) / 2};
        }
    }
    display.automatic_size = Selected(Item(dialog, IdResolution)) == 0;
    const int size = ShownMode(dialog);
    if (size >= 0 && size < static_cast<int>(dialog.modes.sizes.size())) {
        display.width = dialog.modes.sizes[size].width;
        display.height = dialog.modes.sizes[size].height;
    }
    display.refresh_rate = ShownRate(dialog);
    const int vsync = Selected(Item(dialog, IdVSync));
    if (vsync >= 0 && vsync < static_cast<int>(VSyncNames.size())) {
        display.vsync = static_cast<Settings::VSync>(vsync);
    }
    display.hdr = Checked(dialog, IdHdr);
    if (const int peak = Selected(Item(dialog, IdHdrPeak)); peak >= 0) {
        display.hdr_peak_nits = Settings::HdrPeakLevels[peak];
    }
    if (const int white = Selected(Item(dialog, IdHdrWhite)); white >= 0) {
        display.hdr_paper_white_nits = Settings::HdrPaperWhiteLevels[white];
    }
    return display;
}

// A strip across the middle of the game's picture.
HBITMAP ComposeBanner(const Art& art, int width, int height) {
    return Art::Render(width, height, [&](Gdiplus::Graphics& graphics) {
        const float full_width = static_cast<float>(width);
        const float full_height = static_cast<float>(height);
        const float part_height = art.SplashWidth() * full_height / full_width;
        art.DrawSplash(
            graphics, {0.0f, 0.0f, full_width, full_height},
            {0.0f, (art.SplashHeight() - part_height) / 2.0f, art.SplashWidth(), part_height});
    });
}

// left and top are in the dialog's client area at 96 DPI; origin is the parent's place in it.
HWND MakeControl(const Dialog& dialog, HWND parent, POINT origin, const wchar_t* type,
                 const Phrase& text, DWORD style, int id, int left, int top, int width,
                 int height) {
    const HWND control = CreateWindowExW(
        0, type, text.Shown().c_str(), WS_CHILD | WS_VISIBLE | style,
        Scaled(dialog, left) - origin.x, Scaled(dialog, top) - origin.y, Scaled(dialog, width),
        Scaled(dialog, height), parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
        GetModuleHandleW(nullptr), nullptr);
    SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(dialog.font), FALSE);
    if (!text.english.empty()) {
        g_texts.insert_or_assign(control, text);
    }
    return control;
}

HWND MakeButton(const Dialog& dialog, HWND parent, const Phrase& text, DWORD style, int id,
                const RECT& area) {
    return MakeControl(dialog, parent, POINT{0, 0}, WC_BUTTONW, text, style | WS_TABSTOP, id,
                       area.left, area.top, area.right - area.left, area.bottom - area.top);
}

// Tab order follows the windows' order, so each control goes below the ones before it.
void KeepTabOrder(const std::vector<HWND>& controls) {
    for (const HWND control : controls) {
        SetWindowPos(control, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
}

// Shows every text again in the language in use.
void Retranslate(const Dialog& dialog) {
    for (const auto& [control, text] : g_texts) {
        SetWindowTextW(control, text.Shown().c_str());
    }
    for (const auto& [combo, items] : g_items) {
        const int selected = Selected(combo);
        SendMessageW(combo, CB_RESETCONTENT, 0, 0);
        for (const Phrase& item : items) {
            SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item.Shown().c_str()));
        }
        Select(combo, selected);
    }
    for (size_t i = 0; i < PageCount; ++i) {
        std::wstring name = Language::Text(PageNames[i]);
        TCITEMW tab_item{};
        tab_item.mask = TCIF_TEXT;
        tab_item.pszText = name.data();
        SendMessageW(dialog.tab, TCM_SETITEMW, i, reinterpret_cast<LPARAM>(&tab_item));
    }
    for (size_t i = 0; i < dialog.extras.size(); ++i) {
        std::wstring name = Language::Text(Wide(dialog.extras[i].name));
        LVITEMW item{};
        item.pszText = name.data();
        SendMessageW(Item(dialog, IdExtras), LVM_SETITEMTEXTW, i, reinterpret_cast<LPARAM>(&item));
    }
}

// Picks a console language in the Language list and shows the texts in it.
void ShowLanguage(const Dialog& dialog, int language) {
    const auto listed = Language::Listed();
    const auto found = std::ranges::find(listed, language);
    if (found == listed.end()) {
        return;
    }
    Select(Item(dialog, IdLanguage), static_cast<int>(found - listed.begin()));
    if (language != Language::Current()) {
        Language::Use(language);
        Retranslate(dialog);
    }
}

// The wheel over a slider or a list scrolls the page instead of changing the setting.
void ScrollPage(HWND page, int distance);

LRESULT CALLBACK WheelToPage(HWND control, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR,
                             DWORD_PTR) {
    if (message == WM_MOUSEWHEEL) {
        return SendMessageW(GetParent(control), message, wparam, lparam);
    }
    if (message == WM_SETFOCUS) {
        const HWND page = GetParent(control);
        RECT area{};
        RECT visible{};
        GetWindowRect(control, &area);
        MapWindowPoints(nullptr, page, reinterpret_cast<POINT*>(&area), 2);
        GetClientRect(page, &visible);
        if (area.top < 0) {
            ScrollPage(page, area.top);
        } else if (area.bottom > visible.bottom) {
            ScrollPage(page, area.bottom - visible.bottom);
        }
    }
    return DefSubclassProc(control, message, wparam, lparam);
}

void Build(HWND window, Dialog& dialog) {
    g_texts.clear();
    g_items.clear();
    SetText(window, L"Gravity Rush Remastered - Setup");
    dialog.dpi = GetDpiForWindow(window);
    dialog.font =
        CreateFontW(-MulDiv(8, static_cast<int>(dialog.dpi), 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE,
                    FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                    DEFAULT_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Tahoma");
    RECT frame{0, 0, Scaled(dialog, ClientWidth), Scaled(dialog, ClientHeight)};
    AdjustWindowRectExForDpi(&frame, static_cast<DWORD>(GetWindowLongW(window, GWL_STYLE)), FALSE,
                             static_cast<DWORD>(GetWindowLongW(window, GWL_EXSTYLE)), dialog.dpi);
    const int width = frame.right - frame.left;
    const int height = frame.bottom - frame.top;
    RECT owner{};
    GetWindowRect(GetWindow(window, GW_OWNER), &owner);
    SetWindowPos(window, nullptr, (owner.left + owner.right - width) / 2,
                 (owner.top + owner.bottom - height) / 2, width, height,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    dialog.banner =
        ComposeBanner(*dialog.art, Scaled(dialog, ClientWidth), Scaled(dialog, BannerHeight));

    const HINSTANCE instance = GetModuleHandleW(nullptr);
    const int tab_width = Scaled(dialog, TabArea.right - TabArea.left);
    const int tab_height = Scaled(dialog, TabArea.bottom - TabArea.top);
    const HWND tab =
        CreateWindowExW(WS_EX_CONTROLPARENT, WC_TABCONTROLW, L"",
                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                        Scaled(dialog, TabArea.left), Scaled(dialog, TabArea.top), tab_width,
                        tab_height, window, nullptr, instance, nullptr);
    SendMessageW(tab, WM_SETFONT, reinterpret_cast<WPARAM>(dialog.font), FALSE);
    dialog.tab = tab;
    for (size_t i = 0; i < PageCount; ++i) {
        std::wstring name = Language::Text(PageNames[i]);
        TCITEMW tab_item{};
        tab_item.mask = TCIF_TEXT;
        tab_item.pszText = name.data();
        SendMessageW(tab, TCM_INSERTITEMW, i, reinterpret_cast<LPARAM>(&tab_item));
    }
    RECT page_area{0, 0, tab_width, tab_height};
    TabCtrl_AdjustRect(tab, FALSE, &page_area);
    for (size_t i = 0; i < PageCount; ++i) {
        dialog.pages[i] = CreateWindowExW(
            WS_EX_CONTROLPARENT, PageClass, L"",
            WS_CHILD | (i == DisplayPage ? WS_VISIBLE : 0) | (i == ControllerPage ? WS_VSCROLL : 0),
            page_area.left, page_area.top, page_area.right - page_area.left,
            page_area.bottom - page_area.top, tab, nullptr, instance, nullptr);
    }
    const POINT page_origin{Scaled(dialog, TabArea.left) + page_area.left,
                            Scaled(dialog, TabArea.top) + page_area.top};

    // Sets the page's scroll bar to scroll it down to bottom.
    const auto set_scroll = [&](HWND page, int bottom) {
        RECT area{};
        GetClientRect(page, &area);
        SCROLLINFO scroll{sizeof(scroll), SIF_RANGE | SIF_PAGE};
        scroll.nMax = Scaled(dialog, bottom) - page_origin.y - 1;
        scroll.nPage = static_cast<UINT>(area.bottom);
        SetScrollInfo(page, SB_VERT, &scroll, FALSE);
    };

    const HWND display_page = dialog.pages[DisplayPage];
    std::vector<HWND> page_order;
    page_order.push_back(MakeControl(dialog, display_page, page_origin, WC_BUTTONW, L"Fullscreen",
                                     BS_AUTOCHECKBOX | WS_TABSTOP, IdFullscreen, CheckLeft,
                                     FullscreenTop, CheckWidth, CheckHeight));
    page_order.push_back(MakeControl(dialog, display_page, page_origin, WC_BUTTONW,
                                     L"Exclusive Fullscreen", BS_AUTOCHECKBOX | WS_TABSTOP,
                                     IdExclusive, CheckLeft, ExclusiveTop, CheckWidth,
                                     CheckHeight));
    for (const Row& row : Rows) {
        page_order.push_back(MakeControl(dialog, display_page, page_origin, WC_STATICW, row.text,
                                         SS_LEFT | SS_CENTERIMAGE, row.label, LabelLeft, row.top,
                                         LabelWidth, ComboHeight));
        page_order.push_back(MakeControl(dialog, display_page, page_origin, WC_COMBOBOXW, L"",
                                         CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, row.combo,
                                         ComboLeft, row.top, ComboWidth, ComboListHeight));
    }
    page_order.push_back(MakeControl(dialog, display_page, page_origin, WC_BUTTONW, L"HDR",
                                     BS_AUTOCHECKBOX | WS_TABSTOP, IdHdr, HdrLeft, HdrTop, HdrWidth,
                                     CheckHeight));
    for (const Row& row : {HdrRows[0], HdrRows[1], MenuStyleRow}) {
        page_order.push_back(MakeControl(dialog, display_page, page_origin, WC_STATICW, row.text,
                                         SS_LEFT | SS_CENTERIMAGE, row.label, HdrLeft, row.top,
                                         HdrWidth, ComboHeight));
        page_order.push_back(MakeControl(dialog, display_page, page_origin, WC_COMBOBOXW, L"",
                                         CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, row.combo,
                                         HdrLeft, row.top + HdrListDrop, HdrWidth,
                                         ComboListHeight));
    }
    page_order.push_back(MakeControl(dialog, display_page, page_origin, WC_BUTTONW,
                                     L"GPU Crash Catcher", BS_AUTOCHECKBOX | WS_TABSTOP,
                                     IdCrashCatcher, CheckLeft, CrashCatcherTop, CheckWidth,
                                     CheckHeight));
    KeepTabOrder(page_order);

    const HWND graphics_page = dialog.pages[GraphicsPage];
    std::vector<HWND> graphics_order;
    const auto add_choice = [&](int label, int combo, const wchar_t* text,
                                const GraphicsColumn& column, int top) {
        graphics_order.push_back(MakeControl(dialog, graphics_page, page_origin, WC_STATICW, text,
                                             SS_LEFT | SS_CENTERIMAGE, label, column.label_left,
                                             top, column.label_width, ComboHeight));
        graphics_order.push_back(MakeControl(dialog, graphics_page, page_origin, WC_COMBOBOXW, L"",
                                             CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, combo,
                                             column.combo_left, top, column.combo_width,
                                             ComboListHeight));
    };
    add_choice(IdPresetLabel, IdPreset, L"Preset", LeftColumn, PresetTop);
    for (const Settings::Preset& preset : Settings::Presets) {
        AddText(Item(dialog, IdPreset), Wide(preset.name));
    }
    AddText(Item(dialog, IdPreset), L"Custom");
    for (const GraphicsRow& row : GraphicsRows) {
        add_choice(row.label, row.combo, row.text, row.column, PassTop + row.row * PassStep);
        for (const wchar_t* choice : row.choices) {
            AddText(Item(dialog, row.combo), choice);
        }
    }
    graphics_order.push_back(MakeControl(
        dialog, graphics_page, page_origin, WC_STATICW,
        L"Steam Deck also sets Aspect Ratio to 16:10, Render Resolution to 720p (1280 x 800) and "
        L"VSync to Off on the Display tab, and Swap Gyro Yaw/Roll and Invert Gyro Yaw on the "
        L"Controller tab. Changing a choice makes the preset Custom. With Texture Streaming "
        L"below the GPU's memory, textures keep fewer mip levels: first those not drawn for a "
        L"while, then the largest.",
        SS_LEFT, IdGraphicsNote, LabelLeft, GraphicsNoteTop, ExtrasList.right - LabelLeft,
        5 * InfoHeight));
    KeepTabOrder(graphics_order);

    const HWND controller_page = dialog.pages[ControllerPage];
    const auto add = [&](const wchar_t* type, const wchar_t* text, DWORD style, int id,
                         const RECT& area) {
        return MakeControl(dialog, controller_page, page_origin, type, text, style, id, area.left,
                           area.top, area.right - area.left, area.bottom - area.top);
    };
    std::vector<HWND> controller_order;
    controller_order.push_back(
        add(WC_BUTTONW, L"Controller", BS_GROUPBOX, IdControllerGroup, ControllerGroup));
    for (size_t i = 0; i < Toggles.size(); ++i) {
        const int top = ToggleTop + static_cast<int>(i) * ToggleStep;
        controller_order.push_back(add(WC_BUTTONW, Toggles[i].text, BS_AUTOCHECKBOX | WS_TABSTOP,
                                       Toggles[i].id,
                                       {ControllerGroup.left + GroupInset, top,
                                        ControllerGroup.right - GroupInset, top + CheckHeight}));
    }
    const int pad_left = ActivePadGroup.left + GroupInset;
    const int pad_right = ActivePadGroup.right - GroupInset;
    controller_order.push_back(
        add(WC_BUTTONW, L"Active Gamepad", BS_GROUPBOX, IdActivePadGroup, ActivePadGroup));
    controller_order.push_back(add(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                                   IdActivePad,
                                   {pad_left, PadTop, pad_right, PadTop + ComboListHeight}));
    controller_order.push_back(add(WC_STATICW, L"", SS_LEFT, IdActivePadId,
                                   {pad_left, PadIdTop, pad_right, PadIdTop + InfoHeight}));
    controller_order.push_back(
        add(WC_BUTTONW, L"Default Gamepad", BS_GROUPBOX, IdDefaultPadGroup, DefaultPadGroup));
    controller_order.push_back(
        add(WC_STATICW, L"", SS_LEFT | SS_ENDELLIPSIS, IdDefaultPadName,
            {pad_left, DefaultPadNameTop, pad_right, DefaultPadNameTop + InfoHeight}));
    controller_order.push_back(
        add(WC_STATICW, L"", SS_LEFT, IdDefaultPadId,
            {pad_left, DefaultPadIdTop, pad_right, DefaultPadIdTop + InfoHeight}));
    controller_order.push_back(add(WC_BUTTONW, L"Set Active Gamepad as Default",
                                   BS_PUSHBUTTON | WS_TABSTOP, IdSetDefaultPad,
                                   SetDefaultPadButton));
    controller_order.push_back(add(WC_BUTTONW, L"Remove Default Gamepad",
                                   BS_PUSHBUTTON | WS_TABSTOP, IdRemoveDefaultPad,
                                   RemoveDefaultPadButton));
    for (const Stick& stick : Sticks) {
        controller_order.push_back(
            add(WC_BUTTONW, stick.text, BS_GROUPBOX, stick.group, stick.area));
        const int left = stick.area.left + GroupInset;
        const int right = stick.area.right - GroupInset;
        for (const Slider& slider : stick.sliders) {
            controller_order.push_back(
                add(WC_STATICW, slider.text, SS_LEFT, slider.label,
                    {left, slider.top, right - SliderValueWidth, slider.top + InfoHeight}));
            controller_order.push_back(
                add(WC_STATICW, L"", SS_RIGHT, slider.value,
                    {right - SliderValueWidth, slider.top, right, slider.top + InfoHeight}));
            const int bar_top = slider.top + SliderTop;
            const HWND bar = add(
                TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_NOTICKS | WS_TABSTOP, slider.bar,
                {left - SliderOverhang, bar_top, right + SliderOverhang, bar_top + SliderHeight});
            SendMessageW(bar, TBM_SETRANGE, FALSE, MAKELPARAM(DeadzoneLow, slider.high));
            controller_order.push_back(bar);
        }
    }
    controller_order.push_back(
        add(WC_BUTTONW, L"Gyro Deadzone", BS_GROUPBOX, IdGyroDeadzoneGroup, GyroDeadzoneGroup));
    const int gyro_right = GyroDeadzoneGroup.right - GroupInset;
    controller_order.push_back(add(WC_STATICW, L"", SS_RIGHT, IdGyroDeadzoneValue,
                                   {gyro_right - SliderValueWidth, GyroDeadzoneTop, gyro_right,
                                    GyroDeadzoneTop + InfoHeight}));
    const HWND gyro_bar =
        add(TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_NOTICKS | WS_TABSTOP, IdGyroDeadzone,
            {GyroDeadzoneGroup.left + GroupInset - SliderOverhang, GyroDeadzoneTop + SliderTop,
             gyro_right + SliderOverhang, GyroDeadzoneTop + SliderTop + SliderHeight});
    SendMessageW(gyro_bar, TBM_SETRANGE, FALSE, MAKELPARAM(0, MaxGyroDeadzone));
    controller_order.push_back(gyro_bar);
    controller_order.push_back(
        add(WC_BUTTONW, L"Back Paddles", BS_GROUPBOX, IdPaddleGroup, PaddleGroup));
    for (size_t i = 0; i < Paddles.size(); ++i) {
        const Paddle& paddle = Paddles[i];
        const int id = static_cast<int>(i);
        const int left = paddle.left + PaddleLabelWidth;
        controller_order.push_back(add(WC_STATICW, paddle.text, SS_LEFT | SS_CENTERIMAGE,
                                       IdPaddleLabel + id,
                                       {paddle.left, paddle.top, left, paddle.top + ComboHeight}));
        const HWND combo =
            add(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, IdPaddle + id,
                {left, paddle.top, left + PaddleWidth, paddle.top + ComboListHeight});
        for (const auto& [name, text] : PaddleButtons) {
            AddText(combo, text);
        }
        controller_order.push_back(combo);
    }
    controller_order.push_back(add(WC_BUTTONW, L"Test Controller Input...",
                                   BS_PUSHBUTTON | WS_TABSTOP, IdPadTest, PadTestButton));
    for (const HWND control : controller_order) {
        SetWindowSubclass(control, &WheelToPage, 0, 0);
    }
    controller_order.push_back(
        add(WC_STATICW, L"Button Prompts", SS_LEFT | SS_CENTERIMAGE, IdPromptsLabel,
            {LabelLeft, PromptsTop, LabelLeft + LabelWidth, PromptsTop + ComboHeight}));
    controller_order.push_back(
        add(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, IdPrompts,
            {ComboLeft, PromptsTop, ComboLeft + ComboWidth, PromptsTop + ComboListHeight}));
    controller_order.push_back(add(WC_BUTTONW, L"Button Bindings...", BS_PUSHBUTTON | WS_TABSTOP,
                                   IdPadBindings, PadBindingsButton));
    KeepTabOrder(controller_order);
    set_scroll(controller_page, ControllerPageBottom);

    const HWND mouse_page = dialog.pages[MousePage];
    const auto add_mouse = [&](const wchar_t* type, const wchar_t* text, DWORD style, int id,
                               const RECT& area) {
        return MakeControl(dialog, mouse_page, page_origin, type, text, style, id, area.left,
                           area.top, area.right - area.left, area.bottom - area.top);
    };
    std::vector<HWND> mouse_order;
    mouse_order.push_back(add_mouse(
        WC_BUTTONW, L"Touchscreen to Touch Pad Swipes", BS_AUTOCHECKBOX | WS_TABSTOP, IdTouchSwipe,
        {LabelLeft, TouchSwipeTop, ExtrasList.right, TouchSwipeTop + CheckHeight}));
    mouse_order.push_back(add_mouse(
        WC_STATICW,
        L"Turns off mouse camera control. Touches and left-button drags become touch pad swipes, "
        L"and the cursor stays free.",
        SS_LEFT, IdTouchSwipeNote,
        {LabelLeft, TouchSwipeNoteTop, ExtrasList.right, TouchSwipeNoteTop + 2 * InfoHeight}));
    const int dpi_right = ExtrasList.right;
    mouse_order.push_back(add_mouse(
        WC_STATICW, L"Mouse DPI", SS_LEFT, IdMouseDpiLabel,
        {LabelLeft, MouseDpiTop, dpi_right - SliderValueWidth, MouseDpiTop + InfoHeight}));
    mouse_order.push_back(add_mouse(
        WC_STATICW, L"", SS_RIGHT, IdMouseDpiValue,
        {dpi_right - SliderValueWidth, MouseDpiTop, dpi_right, MouseDpiTop + InfoHeight}));
    const HWND dpi_bar =
        add_mouse(TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_NOTICKS | WS_TABSTOP, IdMouseDpi,
                  {LabelLeft - SliderOverhang, MouseDpiTop + SliderTop, dpi_right + SliderOverhang,
                   MouseDpiTop + SliderTop + SliderHeight});
    SendMessageW(dpi_bar, TBM_SETRANGE, FALSE, MAKELPARAM(MinMouseDpi, MaxMouseDpi));
    SendMessageW(dpi_bar, TBM_SETPAGESIZE, 0, 25);
    mouse_order.push_back(dpi_bar);
    const auto add_speed = [&](const Speed& speed, int left, int right) {
        mouse_order.push_back(
            add_mouse(WC_STATICW, speed.text, SS_LEFT, speed.label,
                      {left, speed.top, right - SliderValueWidth, speed.top + InfoHeight}));
        mouse_order.push_back(
            add_mouse(WC_STATICW, L"", SS_RIGHT, speed.value,
                      {right - SliderValueWidth, speed.top, right, speed.top + InfoHeight}));
        const int bar_top = speed.top + SliderTop;
        const HWND bar = add_mouse(
            TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_NOTICKS | WS_TABSTOP, speed.bar,
            {left - SliderOverhang, bar_top, right + SliderOverhang, bar_top + SliderHeight});
        SendMessageW(bar, TBM_SETRANGE, FALSE, MAKELPARAM(speed.low, speed.high));
        SendMessageW(bar, TBM_SETPAGESIZE, 0, 10);
        mouse_order.push_back(bar);
    };
    for (const Camera& camera : Cameras) {
        mouse_order.push_back(
            add_mouse(WC_BUTTONW, camera.text, BS_GROUPBOX, camera.group, camera.area));
        for (const Speed& speed : camera.speeds) {
            add_speed(speed, camera.area.left + GroupInset, camera.area.right - GroupInset);
        }
    }
    for (size_t i = 0; i < SpecialCameras.size(); ++i) {
        add_speed(SpecialCameras[i], Cameras[i].area.left + GroupInset,
                  Cameras[i].area.right - GroupInset);
    }
    mouse_order.push_back(add_mouse(WC_BUTTONW, L"Key Bindings...", BS_PUSHBUTTON | WS_TABSTOP,
                                    IdKeyBindings, KeyBindingsButton));
    KeepTabOrder(mouse_order);

    const HWND sound_page = dialog.pages[SoundPage];
    std::vector<HWND> sound_order;
    for (const Row& row : SoundRows) {
        sound_order.push_back(MakeControl(dialog, sound_page, page_origin, WC_STATICW, row.text,
                                          SS_LEFT | SS_CENTERIMAGE, row.label, LabelLeft, row.top,
                                          LabelWidth, ComboHeight));
        sound_order.push_back(MakeControl(dialog, sound_page, page_origin, WC_COMBOBOXW, L"",
                                          CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, row.combo,
                                          ComboLeft, row.top, ExtrasList.right - ComboLeft,
                                          ComboListHeight));
    }
    const int value_left = ExtrasList.right - SliderValueWidth;
    sound_order.push_back(MakeControl(dialog, sound_page, page_origin, WC_STATICW, L"Volume",
                                      SS_LEFT, IdVolumeLabel, LabelLeft, VolumeTop,
                                      value_left - LabelLeft, InfoHeight));
    sound_order.push_back(MakeControl(dialog, sound_page, page_origin, WC_STATICW, L"", SS_RIGHT,
                                      IdVolumeValue, value_left, VolumeTop, SliderValueWidth,
                                      InfoHeight));
    const HWND volume_bar = MakeControl(
        dialog, sound_page, page_origin, TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_NOTICKS | WS_TABSTOP,
        IdVolume, LabelLeft - SliderOverhang, VolumeTop + SliderTop,
        ExtrasList.right - LabelLeft + 2 * SliderOverhang, SliderHeight);
    SendMessageW(volume_bar, TBM_SETRANGE, FALSE, MAKELPARAM(0, MaxVolume));
    sound_order.push_back(volume_bar);
    KeepTabOrder(sound_order);

    const HWND online_page = dialog.pages[OnlinePage];
    const Phrase sign_up{L"Sign up for shadNet: <a href=\"{0}\">{0}</a>",
                         {Wide(GamePatches::ShadNetSignUp)}};
    KeepTabOrder({
        MakeControl(dialog, online_page, page_origin, WC_LINK, sign_up, WS_TABSTOP, IdSignUp,
                    LabelLeft, FullscreenTop, ExtrasList.right - LabelLeft, CheckHeight),
        MakeControl(dialog, online_page, page_origin, WC_STATICW, L"Online ID",
                    SS_LEFT | SS_CENTERIMAGE, IdOnlineIdLabel, LabelLeft, OnlineIdTop, LabelWidth,
                    ComboHeight),
        MakeControl(dialog, online_page, page_origin, WC_EDITW, L"",
                    WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, IdOnlineId, ComboLeft, OnlineIdTop,
                    ComboWidth, ComboHeight),
        MakeControl(dialog, online_page, page_origin, WC_STATICW, L"Password",
                    SS_LEFT | SS_CENTERIMAGE, IdPasswordLabel, LabelLeft, PasswordTop, LabelWidth,
                    ComboHeight),
        MakeControl(dialog, online_page, page_origin, WC_EDITW, L"",
                    WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD, IdPassword, ComboLeft,
                    PasswordTop, ComboWidth, ComboHeight),
    });

    struct ProxyRow {
        const wchar_t* label;
        int id;
        int top;
        int width;
        DWORD style;
        size_t longest;
    };
    // Each row's edit box takes the id after its label's.
    const int proxy_left = ProxyGroup.left + GroupInset;
    std::vector<HWND> proxy_order{
        MakeControl(dialog, online_page, page_origin, WC_BUTTONW, L"SOCKS5 Proxy", BS_GROUPBOX,
                    IdProxyGroup, ProxyGroup.left, ProxyGroup.top,
                    ProxyGroup.right - ProxyGroup.left, ProxyGroup.bottom - ProxyGroup.top)};
    for (const ProxyRow& row :
         {ProxyRow{L"Host", IdProxyHostLabel, ProxyHostTop, ComboWidth, 0,
                   Settings::ProxyTextLongest},
          ProxyRow{L"Port", IdProxyPortLabel, ProxyPortTop, ProxyPortWidth, ES_NUMBER, 5},
          ProxyRow{L"Username", IdProxyUsernameLabel, ProxyUsernameTop, ComboWidth, 0,
                   Settings::ProxyTextLongest},
          ProxyRow{L"Password", IdProxyPasswordLabel, ProxyPasswordTop, ComboWidth, ES_PASSWORD,
                   Settings::ProxyTextLongest}}) {
        proxy_order.push_back(MakeControl(dialog, online_page, page_origin, WC_STATICW, row.label,
                                          SS_LEFT | SS_CENTERIMAGE, row.id, proxy_left, row.top,
                                          ComboLeft - proxy_left, ComboHeight));
        const HWND edit = MakeControl(dialog, online_page, page_origin, WC_EDITW, L"",
                                      WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL | row.style,
                                      row.id + 1, ComboLeft, row.top, row.width, ComboHeight);
        SendMessageW(edit, EM_SETLIMITTEXT, row.longest, 0);
        proxy_order.push_back(edit);
    }
    proxy_order.push_back(MakeControl(
        dialog, online_page, page_origin, WC_STATICW,
        L"Online play connects through this proxy. Leave Host empty to connect directly.", SS_LEFT,
        IdProxyNote, proxy_left, ProxyNoteTop, ProxyGroup.right - GroupInset - proxy_left,
        ProxyNoteHeight));
    KeepTabOrder(proxy_order);

    const Phrase trophies{L"Sign in to <a href=\"{0}\">shadNet Trophies</a> to view your trophies.",
                          {Wide(GamePatches::ShadNetTrophies)}};
    MakeControl(dialog, dialog.pages[TrophiesPage], page_origin, WC_LINK, trophies, WS_TABSTOP,
                IdTrophies, LabelLeft, FullscreenTop, ExtrasList.right - LabelLeft, CheckHeight);
    MakeControl(dialog, dialog.pages[TrophiesPage], page_origin, WC_STATICW, L"Trophy List in Game",
                SS_LEFT, IdTrophyList, LabelLeft, TrophyListTop, ExtrasList.right - LabelLeft,
                CheckHeight);
    MakeControl(dialog, dialog.pages[TrophiesPage], page_origin, WC_STATICW, L"Controller",
                SS_LEFT | SS_CENTERIMAGE, IdTrophyButtonsLabel, LabelLeft, TrophyButtonsTop,
                LabelWidth, ComboHeight);
    MakeControl(dialog, dialog.pages[TrophiesPage], page_origin, WC_STATICW, L"",
                SS_CENTER | SS_CENTERIMAGE | SS_SUNKEN, IdTrophyButtons, ComboLeft,
                TrophyButtonsTop, TrophyInputsWidth, ComboHeight);
    MakeControl(dialog, dialog.pages[TrophiesPage], page_origin, WC_BUTTONW, L"Change Button...",
                BS_PUSHBUTTON | WS_TABSTOP, IdTrophyButtonsChange, TrophyChangeLeft,
                TrophyButtonsTop, TrophyChangeWidth, ComboHeight);
    MakeControl(dialog, dialog.pages[TrophiesPage], page_origin, WC_BUTTONW, L"Clear Button",
                BS_PUSHBUTTON | WS_TABSTOP, IdTrophyButtonsClear, TrophyClearLeft, TrophyButtonsTop,
                TrophyClearWidth, ComboHeight);
    KeepTabOrder({Item(dialog, IdTrophies), Item(dialog, IdTrophyButtonsChange),
                  Item(dialog, IdTrophyButtonsClear)});
    MakeControl(dialog, dialog.pages[TrophiesPage], page_origin, WC_BUTTONW, L"View Trophies...",
                BS_PUSHBUTTON | WS_TABSTOP, IdTrophyViewer, TrophyViewerButton.left,
                TrophyViewerButton.top, TrophyViewerButton.right - TrophyViewerButton.left,
                TrophyViewerButton.bottom - TrophyViewerButton.top);

    const HWND list =
        MakeControl(dialog, dialog.pages[ExtrasPage], page_origin, WC_LISTVIEWW, L"",
                    WS_BORDER | WS_TABSTOP | LVS_REPORT | LVS_NOCOLUMNHEADER | LVS_SINGLESEL,
                    IdExtras, ExtrasList.left, ExtrasList.top, ExtrasList.right - ExtrasList.left,
                    ExtrasList.bottom - ExtrasList.top);
    SendMessageW(list, LVM_SETEXTENDEDLISTVIEWSTYLE, 0,
                 LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    LVCOLUMNW column{};
    column.mask = LVCF_WIDTH;
    column.cx = Scaled(dialog, ExtrasList.right - ExtrasList.left) -
                GetSystemMetricsForDpi(SM_CXVSCROLL, dialog.dpi) - Scaled(dialog, 4);
    SendMessageW(list, LVM_INSERTCOLUMNW, 0, reinterpret_cast<LPARAM>(&column));
    for (size_t i = 0; i < dialog.extras.size(); ++i) {
        std::wstring name = Language::Text(Wide(dialog.extras[i].name));
        LVITEMW item{};
        item.mask = LVIF_TEXT;
        item.iItem = static_cast<int>(i);
        item.pszText = name.data();
        SendMessageW(list, LVM_INSERTITEMW, 0, reinterpret_cast<LPARAM>(&item));
    }

    const HWND paths_page = dialog.pages[PathsPage];
    const int paths_left = GameFolderGroup.left + GroupInset;
    const int paths_width = GameFolderGroup.right - GroupInset - paths_left;
    // Each mode's folder is under its name, cut in the middle when it is too long for the line.
    KeepTabOrder({
        MakeControl(dialog, paths_page, page_origin, WC_BUTTONW, L"Game Folder", BS_GROUPBOX,
                    IdGameFolderGroup, GameFolderGroup.left, GameFolderGroup.top,
                    GameFolderGroup.right - GameFolderGroup.left,
                    GameFolderGroup.bottom - GameFolderGroup.top),
        MakeControl(dialog, paths_page, page_origin, WC_EDITW, L"",
                    WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL | ES_READONLY, IdGameFolder, paths_left,
                    GameFolderTop, BrowseButton.left - 8 - paths_left, ComboHeight),
        MakeControl(dialog, paths_page, page_origin, WC_BUTTONW, L"Browse...",
                    BS_PUSHBUTTON | WS_TABSTOP, IdGameFolderBrowse, BrowseButton.left,
                    BrowseButton.top, BrowseButton.right - BrowseButton.left,
                    BrowseButton.bottom - BrowseButton.top),
        MakeControl(dialog, paths_page, page_origin, WC_BUTTONW, L"User Data Folder", BS_GROUPBOX,
                    IdUserFolderGroup, UserFolderGroup.left, UserFolderGroup.top,
                    UserFolderGroup.right - UserFolderGroup.left,
                    UserFolderGroup.bottom - UserFolderGroup.top),
        MakeControl(dialog, paths_page, page_origin, WC_BUTTONW, L"Portable",
                    BS_AUTORADIOBUTTON | WS_GROUP | WS_TABSTOP, IdPortableFolder, paths_left,
                    PortableTop, paths_width, CheckHeight),
        MakeControl(dialog, paths_page, page_origin, WC_STATICW, L"",
                    SS_LEFT | SS_PATHELLIPSIS | SS_NOPREFIX, IdPortablePath,
                    paths_left + FolderPathInset, PortableTop + FolderPathDrop,
                    paths_width - FolderPathInset, InfoHeight),
        MakeControl(dialog, paths_page, page_origin, WC_BUTTONW, L"Global", BS_AUTORADIOBUTTON,
                    IdGlobalFolder, paths_left, GlobalTop, paths_width, CheckHeight),
        MakeControl(dialog, paths_page, page_origin, WC_STATICW, L"",
                    SS_LEFT | SS_PATHELLIPSIS | SS_NOPREFIX, IdGlobalPath,
                    paths_left + FolderPathInset, GlobalTop + FolderPathDrop,
                    paths_width - FolderPathInset, InfoHeight),
        MakeControl(dialog, paths_page, page_origin, WC_STATICW,
                    L"The launcher restarts when Ok saves a change on this tab.",
                    SS_LEFT | WS_GROUP, IdPathsNote, LabelLeft, PathsNoteTop,
                    paths_left + paths_width - LabelLeft, InfoHeight),
        MakeControl(dialog, paths_page, page_origin, WC_BUTTONW,
                    L"Import Save from shadPS4 or GR2fork", BS_PUSHBUTTON | WS_TABSTOP,
                    IdImportSave, ImportSaveButton.left, ImportSaveButton.top,
                    ImportSaveButton.right - ImportSaveButton.left,
                    ImportSaveButton.bottom - ImportSaveButton.top),
    });
    SetWindowTextW(Item(dialog, IdPortablePath),
                   (Common::FS::GetExecutableDirectory() / Common::FS::PORTABLE_DIR).c_str());
    SetWindowTextW(Item(dialog, IdGlobalPath), Common::FS::GetGlobalUserFolder().c_str());
    ShowPaths(dialog, EmulatorSettings.GetGameDirectory(),
              Common::FS::GetUserFolderMode() == Common::FS::UserFolderMode::Global);

    KeepTabOrder({
        tab,
        MakeButton(dialog, window, L"Set To Default", BS_PUSHBUTTON, IdDefaults, DefaultsButton),
        MakeButton(dialog, window, L"Ok", BS_DEFPUSHBUTTON, IDOK, OkButton),
        MakeButton(dialog, window, L"Cancel", BS_PUSHBUTTON, IDCANCEL, CancelButton),
    });

    dialog.monitors = ListMonitors();
    for (const Monitor& monitor : dialog.monitors) {
        AddText(Item(dialog, IdMonitor), monitor.label);
    }
    for (const wchar_t* name : VSyncNames) {
        AddText(Item(dialog, IdVSync), name);
    }
    for (const u32 nits : Settings::HdrPeakLevels) {
        AddText(Item(dialog, IdHdrPeak), std::to_wstring(nits) + L" nits");
    }
    for (const u32 nits : Settings::HdrPaperWhiteLevels) {
        AddText(Item(dialog, IdHdrWhite), std::to_wstring(nits) + L" nits");
    }
    for (const GamePatches::FrameRate& rate : GamePatches::FrameRates) {
        AddText(Item(dialog, IdFrameRate), std::to_wstring(rate.fps) + L" FPS");
    }
    for (const GamePatches::Aspect& aspect : GamePatches::Aspects) {
        AddText(Item(dialog, IdAspect), Wide(aspect.name));
    }
    AddText(Item(dialog, IdMenuStyle), L"Original");
    AddText(Item(dialog, IdMenuStyle), L"Remastered");
    for (const auto& [name, prompts] : PromptChoices) {
        if (prompts != KeyboardPrompts || PromptPacks::IsBuiltIn(prompts)) {
            AddText(Item(dialog, IdPrompts), name);
        }
    }
    for (const std::string_view name : AudioDevices::Backends) {
        AddText(Item(dialog, IdAudioBackend), Wide(name));
    }
    // Each language is named in itself, whatever the language in use.
    for (const int language : Language::Listed()) {
        AddText(Item(dialog, IdLanguage), Phrase{L"{0}", {Language::WideName(language)}});
    }
    ShowLanguage(dialog, Language::Current());
    Show(dialog, dialog.values.display);
    ShowGame(dialog, dialog.values.game);
    const u32 audio_backend = AudioDevices::Backend();
    ShowAudioBackend(dialog, audio_backend, AudioDevices::Get(audio_backend));
    ShowVolume(dialog, EmulatorSettings.GetVolumeSlider());
    ShowGraphics(dialog, dialog.values);
    ShowController(dialog);
    ShowOnline(dialog);
    ShowProxy(dialog, dialog.values.proxy);
    SendMessageW(window, DM_SETDEFID, IDOK, 0);
    SetFocus(GetDlgItem(window, IDOK));
}

void Command(HWND window, Dialog& dialog, int id, int code) {
    if (code == CBN_SELCHANGE && (id == IdAspect || id == IdRenderSize ||
                                  std::ranges::contains(GraphicsRows, id, &GraphicsRow::combo))) {
        ShowPreset(dialog);
        return;
    }
    switch (id) {
    case IdFullscreen:
    case IdExclusive:
    case IdHdr:
        if (code == BN_CLICKED) {
            UpdateEnabled(dialog);
        }
        break;
    case IdMonitor:
        if (code == CBN_SELCHANGE) {
            const Settings::Display shown = Read(dialog);
            const int monitor = Selected(Item(dialog, IdMonitor));
            if (monitor >= 0 && monitor < static_cast<int>(dialog.monitors.size())) {
                dialog.modes = ListModes(dialog.monitors[monitor].device);
            }
            FillResolutions(dialog, shown);
            FillRates(dialog, shown.refresh_rate);
            FillRenderSizes(dialog, Selected(Item(dialog, IdRenderSize)));
        }
        break;
    case IdResolution:
        if (code == CBN_SELCHANGE) {
            FillRates(dialog, ShownRate(dialog));
        }
        break;
    case IdAudioBackend:
        if (code == CBN_SELCHANGE) {
            const u32 backend = static_cast<u32>(Selected(Item(dialog, IdAudioBackend)));
            ShowAudioBackend(dialog, backend, AudioDevices::Get(backend));
        }
        break;
    case IdAspect:
        if (code == CBN_SELCHANGE) {
            FillRenderSizes(dialog, Selected(Item(dialog, IdRenderSize)));
        }
        break;
    case IdLanguage:
        if (code == CBN_SELCHANGE) {
            const int chosen = Selected(Item(dialog, IdLanguage));
            const auto listed = Language::Listed();
            if (chosen >= 0 && chosen < static_cast<int>(listed.size())) {
                ShowLanguage(dialog, listed[chosen]);
            }
        }
        break;
    case IdPreset:
        if (code == CBN_SELCHANGE) {
            ApplyPreset(dialog, Selected(Item(dialog, IdPreset)));
        }
        break;
    case IdDefaults:
        if (code == BN_CLICKED) {
            Show(dialog, Settings::Display{});
            ShowGame(dialog, Settings::Game{});
            ShowAudioBackend(dialog, AudioSettings{}.audio_backend.value, {});
            ShowVolume(dialog, GeneralSettings{}.volume_slider.value);
            ShowGraphics(dialog, Settings::Values{});
            for (const Toggle& toggle : Toggles) {
                Check(dialog, toggle.id, toggle.fallback);
            }
            ShowGyroDeadzone(dialog, InputSettings{}.gyro_deadzone.value);
            ShowMouseDpi(dialog, InputSettings{}.mouse_dpi.value);
            EachSpeed([&](const Speed& speed) { ShowMouseSpeed(dialog, speed, 100); });
            ShowDeadzones(dialog, DefaultDeadzones());
            ShowPaddles(dialog, {});
            Check(dialog, IdTouchSwipe, false);
            dialog.key_bindings = DefaultKeyBindings();
            dialog.pad_bindings = Input::PadBindings::Defaults();
            dialog.hotkeys = DefaultHotkeys();
            dialog.trophy_buttons = Compact(Input::TrophyListButtonsDefault);
            ShowTrophyButtons(dialog);
            ShowLanguage(dialog, GeneralSettings{}.console_language.value);
            // Another user folder holds other saves, so its mode is no setting to reset.
            ShowPaths(dialog, {}, Checked(dialog, IdGlobalFolder));
        }
        break;
    case IdGameFolderBrowse:
        if (code == BN_CLICKED) {
            const std::optional<std::filesystem::path> folder = PickFolder(
                window, Language::Text(L"Choose the folder that holds your game and its update"));
            if (!folder) {
                break;
            }
            if (!GameCheck::HoldsGame(*folder)) {
                const std::array<std::wstring, 1> named{folder->wstring()};
                MessageBoxW(window,
                            Language::Text(L"No game or update was found in\n{0}", named).c_str(),
                            Language::Text(L"Game Folder").c_str(), MB_OK | MB_ICONWARNING);
                break;
            }
            SetWindowTextW(Item(dialog, IdGameFolder), folder->c_str());
        }
        break;
    case IdTrophyViewer:
        if (code == BN_CLICKED) {
            Trophies::Extract();
            ShowTrophies(window);
        }
        break;
    case IdImportSave:
        if (code == BN_CLICKED) {
            ImportSave(window);
        }
        break;
    case IdActivePad:
        if (code == CBN_SELCHANGE) {
            dialog.pad_picked = true;
            ShowActivePadId(dialog);
        }
        break;
    case IdSetDefaultPad:
        if (code == BN_CLICKED) {
            const int pad = Selected(Item(dialog, IdActivePad));
            if (pad >= 0 && pad < static_cast<int>(dialog.pads.size())) {
                dialog.default_pad = dialog.pads[pad].guid;
                ShowDefaultPad(dialog);
            }
        }
        break;
    case IdRemoveDefaultPad:
        if (code == BN_CLICKED) {
            dialog.default_pad.clear();
            ShowDefaultPad(dialog);
        }
        break;
    case IdPadTest:
        // The test starts on the active gamepad.
        if (code == BN_CLICKED) {
            const int pad = Selected(Item(dialog, IdActivePad));
            const bool listed = pad >= 0 && pad < static_cast<int>(dialog.pads.size());
            TestPad(window, listed ? dialog.pads[pad].guid : std::string{});
        }
        break;
    case IdKeyBindings:
        if (code == BN_CLICKED) {
            const KeyBindings keys =
                dialog.key_bindings ? *dialog.key_bindings : ReadKeyBindings(dialog.input_config);
            if (auto edited = EditKeyBindings(window, keys, dialog.hotkeys)) {
                dialog.key_bindings = std::move(edited);
            }
        }
        break;
    case IdPadBindings:
        if (code == BN_CLICKED) {
            const Input::PadBindings::Map buttons =
                dialog.pad_bindings ? *dialog.pad_bindings
                                    : Input::PadBindings::Read(dialog.input_config);
            if (auto edited = EditPadBindings(window, buttons, PadNamesLayout(dialog))) {
                dialog.pad_bindings = std::move(edited);
            }
        }
        break;
    case IdTrophyButtonsChange:
        if (code == BN_CLICKED) {
            ChangeTrophyButtons(window, dialog);
        }
        break;
    case IdTrophyButtonsClear:
        if (code == BN_CLICKED) {
            dialog.trophy_buttons.clear();
            ShowTrophyButtons(dialog);
        }
        break;
    case IDOK: {
        dialog.values = ReadGraphics(dialog);
        dialog.values.display = Read(dialog);
        dialog.values.proxy = ReadProxy(dialog);
        Settings::Set(dialog.values);
        // The game starts in the language the launcher shows; SaveController saves it, the
        // audio backend and devices and the volume.
        EmulatorSettings.SetConsoleLanguage(Language::Current());
        EmulatorSettings.SetVolumeSlider(
            static_cast<int>(SendMessageW(Item(dialog, IdVolume), TBM_GETPOS, 0, 0)));
        const u32 audio_backend = static_cast<u32>(Selected(Item(dialog, IdAudioBackend)));
        EmulatorSettings.SetAudioBackend(audio_backend);
        AudioDevices::Set(audio_backend,
                          {dialog.audio_devices[Selected(Item(dialog, IdAudioDevice))],
                           dialog.audio_devices[Selected(Item(dialog, IdPadSpeakerDevice))]});
        dialog.restart = SavePaths(dialog);
        SaveOnline(dialog);
        SaveController(window, dialog);
        if (dialog.key_bindings && !SaveKeyBindings(dialog.input_config, *dialog.key_bindings)) {
            Tell(window, L"The key bindings could not be saved.", L"Key Bindings",
                 MB_OK | MB_ICONWARNING);
        }
        if (dialog.pad_bindings &&
            !Input::PadBindings::Save(dialog.input_config, *dialog.pad_bindings)) {
            Tell(window, L"The button bindings could not be saved.", L"Button Bindings",
                 MB_OK | MB_ICONWARNING);
        }
        if (!SaveHotkeys(dialog)) {
            Tell(window, L"The input config could not be saved.", L"Key Bindings",
                 MB_OK | MB_ICONWARNING);
        }
        EndDialog(window, IDOK);
        break;
    }
    case IDCANCEL:
        Language::Use(EmulatorSettings.GetConsoleLanguage());
        EndDialog(window, IDCANCEL);
        break;
    default:
        break;
    }
}

void PaintBanner(HWND window, const Dialog& dialog) {
    PAINTSTRUCT paint{};
    const HDC dc = BeginPaint(window, &paint);
    const HDC banner = CreateCompatibleDC(dc);
    const HGDIOBJ old_bitmap = SelectObject(banner, dialog.banner);
    BitBlt(dc, 0, 0, Scaled(dialog, ClientWidth), Scaled(dialog, BannerHeight), banner, 0, 0,
           SRCCOPY);
    SelectObject(banner, old_bitmap);
    DeleteDC(banner);
    EndPaint(window, &paint);
}

// The dialog and its page are white, as in the original.
INT_PTR CALLBACK DialogProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        Build(window, *reinterpret_cast<Dialog*>(lparam));
        return FALSE;
    }
    auto* const dialog = reinterpret_cast<Dialog*>(GetWindowLongPtrW(window, DWLP_USER));
    if (dialog == nullptr) {
        return FALSE;
    }
    switch (message) {
    case WM_CTLCOLORDLG:
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
        return reinterpret_cast<INT_PTR>(GetStockObject(WHITE_BRUSH));
    case WM_PAINT:
        PaintBanner(window, *dialog);
        return TRUE;
    case WM_COMMAND:
        Command(window, *dialog, LOWORD(wparam), HIWORD(wparam));
        return TRUE;
    case WM_HSCROLL:
        ShowSliderValue(*dialog, reinterpret_cast<HWND>(lparam));
        return TRUE;
    case WM_NOTIFY: {
        const auto* header = reinterpret_cast<const NMHDR*>(lparam);
        if (header->hwndFrom == dialog->tab && header->code == TCN_SELCHANGE) {
            const size_t shown =
                static_cast<size_t>(SendMessageW(dialog->tab, TCM_GETCURSEL, 0, 0));
            if (shown == ControllerPage) {
                ShowPads(*dialog);
            }
            if (shown == TrophiesPage) {
                ShowTrophyButtons(*dialog);
            }
            for (size_t i = 0; i < PageCount; ++i) {
                ShowWindow(dialog->pages[i], i == shown ? SW_SHOW : SW_HIDE);
            }
        }
        return TRUE;
    }
    default:
        return FALSE;
    }
}

// Moves the page's controls up by distance pixels, within its scroll bar's range. Pages without a
// scroll bar stay.
void ScrollPage(HWND page, int distance) {
    SCROLLINFO scroll{sizeof(scroll), SIF_ALL};
    if (!GetScrollInfo(page, SB_VERT, &scroll)) {
        return;
    }
    const int position = std::clamp(scroll.nPos + distance, scroll.nMin,
                                    scroll.nMax + 1 - static_cast<int>(scroll.nPage));
    ScrollWindowEx(page, 0, scroll.nPos - position, nullptr, nullptr, nullptr, nullptr,
                   SW_SCROLLCHILDREN | SW_INVALIDATE | SW_ERASE);
    SetScrollPos(page, SB_VERT, position, TRUE);
}

// The page sits inside the tab control and hands its controls' messages to the dialog. The
// shadNet links open in the browser. A wheel notch or a scroll bar arrow scrolls a page by a row.
LRESULT CALLBACK PageProc(HWND page, UINT message, WPARAM wparam, LPARAM lparam) {
    const int row = MulDiv(RowStep, GetDpiForWindow(page), USER_DEFAULT_SCREEN_DPI);
    switch (message) {
    case WM_MOUSEWHEEL:
        ScrollPage(page, -MulDiv(GET_WHEEL_DELTA_WPARAM(wparam), row, WHEEL_DELTA));
        return 0;
    case WM_VSCROLL: {
        SCROLLINFO scroll{sizeof(scroll), SIF_ALL};
        GetScrollInfo(page, SB_VERT, &scroll);
        const int page_height = static_cast<int>(scroll.nPage);
        switch (LOWORD(wparam)) {
        case SB_LINEUP:
            ScrollPage(page, -row);
            break;
        case SB_LINEDOWN:
            ScrollPage(page, row);
            break;
        case SB_PAGEUP:
            ScrollPage(page, -page_height);
            break;
        case SB_PAGEDOWN:
            ScrollPage(page, page_height);
            break;
        case SB_THUMBTRACK:
            ScrollPage(page, scroll.nTrackPos - scroll.nPos);
            break;
        case SB_TOP:
            ScrollPage(page, -scroll.nPos);
            break;
        case SB_BOTTOM:
            ScrollPage(page, scroll.nMax);
            break;
        }
        return 0;
    }
    case WM_COMMAND:
    case WM_HSCROLL:
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
        return SendMessageW(GetAncestor(page, GA_ROOT), message, wparam, lparam);
    case WM_NOTIFY: {
        const auto* link = reinterpret_cast<const NMLINK*>(lparam);
        if ((link->hdr.idFrom == IdSignUp || link->hdr.idFrom == IdTrophies) &&
            (link->hdr.code == NM_CLICK || link->hdr.code == NM_RETURN)) {
            ShellExecuteW(page, L"open", link->item.szUrl, nullptr, nullptr, SW_SHOWNORMAL);
            return 0;
        }
        return DefWindowProcW(page, message, wparam, lparam);
    }
    default:
        return DefWindowProcW(page, message, wparam, lparam);
    }
}

} // namespace

bool ShowSetup(HWND owner, const Art& art) {
    const INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_TAB_CLASSES | ICC_STANDARD_CLASSES |
                                                              ICC_LISTVIEW_CLASSES |
                                                              ICC_LINK_CLASS | ICC_BAR_CLASSES};
    InitCommonControlsEx(&controls);

    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW page_class{};
    page_class.cbSize = sizeof(page_class);
    page_class.lpfnWndProc = &PageProc;
    page_class.hInstance = instance;
    page_class.hCursor = LoadCursorA(nullptr, IDC_ARROW);
    page_class.hbrBackground = static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
    page_class.lpszClassName = PageClass;
    RegisterClassExW(&page_class);

    // An empty dialog; Build makes the controls at the monitor's DPI.
    struct alignas(4) Template {
        DLGTEMPLATE header;
        WORD menu;
        WORD window_class;
        wchar_t title[32];
    };
    Template dialog_template{};
    dialog_template.header.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME;
    wcscpy_s(dialog_template.title, L"Gravity Rush Remastered - Setup");

    Dialog dialog;
    dialog.art = &art;
    dialog.values = Settings::Get();
    dialog.extras = GamePatches::Extras();
    DialogBoxIndirectParamW(instance, &dialog_template.header, owner, &DialogProc,
                            reinterpret_cast<LPARAM>(&dialog));
    DeleteObject(dialog.font);
    DeleteObject(dialog.banner);
    // The game starts SDL's gamepads again, with its own hints.
    if (dialog.gamepads_started) {
        SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    }
    return dialog.restart;
}

} // namespace GrrPort::Launcher
