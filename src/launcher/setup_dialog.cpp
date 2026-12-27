// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cwchar>
#include <cwctype>
#include <filesystem>
#include <memory>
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
#include <uxtheme.h>
#include <vsstyle.h>

#include "common/gravity_rush.h"
#include "common/path_util.h"
#include "common/string_util.h"
#include "common/types.h"
#include "core/game_check/dump_check.h"
#include "core/game_check/game_check.h"
#include "core/game_check/game_patches.h"
#include "core/game_check/trophy_list.h"
#include "core/language/language.h"
#include "core/port_settings.h"
#include "core/prompt_packs/prompt_packs.h"
#include "core/user_settings.h"
#include "graphics/grrport/gpu_features.h"
#include "graphics/grrport/held_space.h"
#include "graphics/grrport/settings.h"
#include "graphics/grrport/start_error.h"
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
#include "launcher/setup_layout.h"
#include "launcher/trophy_viewer.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "uxtheme.lib")

namespace GrrPort::Launcher {

namespace {

constexpr const wchar_t* PageClass = L"GRRportSetupPage";

// Pixels at 96 DPI in the dialog's client area; the controls' places are in setup_layout.h.
constexpr int ClientHeight = 461;
constexpr RECT TabArea{9, 59, 595, 434};
constexpr int ComboListHeight = 240;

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
    IdHdrLabel,
    IdHdr,
    IdHdrPeakLabel,
    IdHdrPeak,
    IdHdrPeakValue,
    IdHdrWhiteLabel,
    IdHdrWhite,
    IdHdrWhiteValue,
    IdMenuStyleLabel,
    IdMenuStyle,
    IdCrashCatcherLabel,
    IdCrashCatcher,
    IdFrameRateLabel,
    IdFrameRate,
    IdAspectLabel,
    IdAspect,
    IdRenderSizeLabel,
    IdRenderSize,
    IdUpscalerLabel,
    IdUpscaler,
    IdUpscaleQualityLabel,
    IdUpscaleQuality,
    IdUpscaleSharpeningLabel,
    IdUpscaleSharpening,
    IdUpscaleSharpeningValue,
    IdFrameGenerationLabel,
    IdFrameGeneration,
    IdLowLatencyLabel,
    IdLowLatency,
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
    IdMoreSettings,
    // What More Settings shows, from the proxy's group to its note.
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
    IdTrophyPopups,
    IdTrophyList,
    IdTrophyKeysLabel,
    IdTrophyKeys,
    IdTrophyKeysChange,
    IdTrophyKeysClear,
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
    IdGyroDeadzoneLabel,
    IdGyroDeadzoneValue,
    IdGyroDeadzone,
    IdSensitivityGroup,
    IdPadPromptsLabel,
    IdPadPrompts,
    IdPadBindings,
    IdPromptsLabel,
    IdPrompts,
    IdMouseNote,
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
    IdSlideMotion,
    IdKeyBindings,
    IdPresetLabel,
    IdPreset,
    IdShadowsLabel,
    IdShadows,
    IdOcclusionLabel,
    IdOcclusion,
    IdDepthOfField,
    IdBloom,
    IdAntialias,
    IdOutlines,
    IdDistortion,
    IdHudBox,
    IdHudGravityMeter,
    IdHudHealthBar,
    IdHudCrosshair,
    IdAnisotropyLabel,
    IdAnisotropy,
    IdTextureStreamingLabel,
    IdTextureStreaming,
    IdParticlesLabel,
    IdParticles,
    IdNearDetailLabel,
    IdNearDetail,
    IdFarDetailLabel,
    IdFarDetail,
    IdCharacterDetailLabel,
    IdCharacterDetail,
    IdObjectDistanceLabel,
    IdObjectDistance,
    IdPedestriansLabel,
    IdPedestrians,
    IdFieldOfViewLabel,
    IdFieldOfView,
    IdScreenShakeLabel,
    IdScreenShake,
    IdGraphicsNote,
    IdPadTest,
    IdScreenshotGroup,
    IdScreenshotPopup,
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
    IdImportTrophies,
    IdVerifyGroup,
    IdVerify,
    IdVerifyNote,
    IdVerifyRow,
    IdVerifyRowLast = IdVerifyRow + VerifyRows - 1,
    IdDefaults,
};

enum Page : size_t {
    DisplayPage,
    GraphicsPage,
    ControllerPage,
    MousePage,
    OnlinePage,
    TrophiesPage,
    ExtrasPage,
    PathsPage,
    PageCount,
};

// Tab controls draw a single ampersand as an underline.
constexpr std::array<const wchar_t*, PageCount> PageNames{
    L"Display", L"Graphics", L"Controller",       L"Mouse && Keyboard",
    L"Online",  L"Trophies", L"Cheats && Extras", L"Paths"};

struct Toggle {
    int id;
    const wchar_t* text;
    bool (PortSettingsImpl::*get)() const;
    void (PortSettingsImpl::*set)(bool, bool);
    bool fallback;
};

// The controller check boxes, the settings they show and those settings' defaults.
constexpr std::array Toggles{
    Toggle{IdMotion, L"Enable Motion Controls", &PortSettingsImpl::IsMotionControlsEnabled,
           &PortSettingsImpl::SetMotionControlsEnabled, true},
    Toggle{IdGyroSwap, L"Swap Gyro Yaw/Roll (Handheld)", &PortSettingsImpl::IsGyroSwapYawRoll,
           &PortSettingsImpl::SetGyroSwapYawRoll, false},
    Toggle{IdGyroYaw, L"Invert Gyro Yaw", &PortSettingsImpl::IsGyroInvertYaw,
           &PortSettingsImpl::SetGyroInvertYaw, false},
    Toggle{IdGyroPitch, L"Invert Gyro Pitch", &PortSettingsImpl::IsGyroInvertX,
           &PortSettingsImpl::SetGyroInvertX, false},
    Toggle{IdGyroRoll, L"Invert Gyro Roll", &PortSettingsImpl::IsGyroInvertRoll,
           &PortSettingsImpl::SetGyroInvertRoll, false},
    Toggle{IdVibration, L"Enable Vibration", &PortSettingsImpl::IsVibrationEnabled,
           &PortSettingsImpl::SetVibrationEnabled, true},
    Toggle{IdBackgroundInput, L"Enable Background Controller Input",
           &PortSettingsImpl::IsBackgroundControllerInput,
           &PortSettingsImpl::SetBackgroundControllerInput, false},
};

struct Slider {
    int label;
    int bar;
    int value;
    const wchar_t* text;
    int fallback;
    int top;
    int high = DeadzoneHigh;
    int low = DeadzoneLow;
};

// A stick or a trigger.
struct Stick {
    int group;
    const wchar_t* text;
    RECT area;
    std::array<Slider, 2> sliders;
};

// The axes of AxisNames in their order, with their labels and the defaults of the input config the
// game writes. A trigger keeps its maximum above its minimum: moving one past the other moves the
// other with it.
constexpr std::array Sticks{
    Stick{IdLeftStickGroup,
          L"Left Stick Deadzone",
          LeftStickGroup,
          {Slider{IdLeftMinLabel, IdLeftMin, IdLeftMinValue, L"Min Deadzone (def:25 max:127)", 25,
                  StickMinTop},
           Slider{IdLeftMaxLabel, IdLeftMax, IdLeftMaxValue, L"Max Deadzone (def:127 max:127)", 127,
                  StickMaxTop}}},
    Stick{IdRightStickGroup,
          L"Right Stick Deadzone",
          RightStickGroup,
          {Slider{IdRightMinLabel, IdRightMin, IdRightMinValue, L"Min Deadzone (def:15 max:127)",
                  15, StickMinTop},
           Slider{IdRightMaxLabel, IdRightMax, IdRightMaxValue, L"Max Deadzone (def:127 max:127)",
                  127, StickMaxTop}}},
    Stick{IdLeftTriggerGroup,
          L"Left Trigger Deadzone",
          LeftTriggerGroup,
          {Slider{IdLeftTriggerMinLabel, IdLeftTriggerMin, IdLeftTriggerMinValue,
                  L"Min Deadzone (def:1 max:126)", 1, TriggerMinTop, DeadzoneHigh - 1},
           Slider{IdLeftTriggerMaxLabel, IdLeftTriggerMax, IdLeftTriggerMaxValue,
                  L"Max Deadzone (def:127 max:127)", 127, TriggerMaxTop, DeadzoneHigh,
                  DeadzoneLow + 1}}},
    Stick{IdRightTriggerGroup,
          L"Right Trigger Deadzone",
          RightTriggerGroup,
          {Slider{IdRightTriggerMinLabel, IdRightTriggerMin, IdRightTriggerMinValue,
                  L"Min Deadzone (def:1 max:126)", 1, TriggerMinTop, DeadzoneHigh - 1},
           Slider{IdRightTriggerMaxLabel, IdRightTriggerMax, IdRightTriggerMaxValue,
                  L"Max Deadzone (def:127 max:127)", 127, TriggerMaxTop, DeadzoneHigh,
                  DeadzoneLow + 1}}},
};

// The first trigger's place in Sticks.
constexpr size_t FirstTrigger = 2;

// Settings::Game::button_prompts and its choices, which two tabs show.
constexpr std::string_view KeyboardPrompts = "keyboard";
constexpr std::array<std::pair<const wchar_t*, std::string_view>, 7> PromptChoices{{
    {L"Automatic", "auto"},
    {L"PlayStation", "playstation"},
    {L"Xbox", "xbox"},
    {L"Nintendo Switch", "switch"},
    {L"Steam Deck", "steamdeck"},
    {L"Steam Controller", "steamcontroller"},
    {L"Keyboard and Mouse",
     KeyboardPrompts}, // Listed when the program holds its pack, so it stays last.
}};

static_assert(Sticks.size() == AxisNames.size());

struct Speed {
    int label;
    int bar;
    int value;
    const wchar_t* text;
    int top;
    int (PortSettingsImpl::*get)() const;
    void (PortSettingsImpl::*set)(const int&, bool);
    int low = MinMouseSpeed;
    int high = MaxMouseSpeed;
    // The percent of a slider's place.
    int step = 1;
};

struct Camera {
    int group;
    const wchar_t* text;
    RECT area;
    std::array<Speed, 2> speeds;
};

constexpr std::array Cameras{
    Camera{
        IdFootGroup,
        L"On Foot Camera",
        FootGroup,
        {Speed{IdFootHorizontalLabel, IdFootHorizontal, IdFootHorizontalValue,
               L"Horizontal Sensitivity", HorizontalTop, &PortSettingsImpl::GetMouseFootHorizontal,
               &PortSettingsImpl::SetMouseFootHorizontal},
         Speed{IdFootVerticalLabel, IdFootVertical, IdFootVerticalValue, L"Vertical Sensitivity",
               VerticalTop, &PortSettingsImpl::GetMouseFootVertical,
               &PortSettingsImpl::SetMouseFootVertical}}},
    Camera{
        IdShiftGroup,
        L"Gravity Shift Camera",
        ShiftGroup,
        {Speed{IdShiftHorizontalLabel, IdShiftHorizontal, IdShiftHorizontalValue,
               L"Horizontal Sensitivity", HorizontalTop, &PortSettingsImpl::GetMouseShiftHorizontal,
               &PortSettingsImpl::SetMouseShiftHorizontal},
         Speed{IdShiftVerticalLabel, IdShiftVertical, IdShiftVerticalValue, L"Vertical Sensitivity",
               VerticalTop, &PortSettingsImpl::GetMouseShiftVertical,
               &PortSettingsImpl::SetMouseShiftVertical}}},
};

// The Controller tab's sensitivity sliders. They scale the stick and the mouse, and show the game's
// own speed as 50.
constexpr std::array SpecialCameras{
    Speed{IdAttackCameraLabel, IdAttackCamera, IdAttackCameraValue,
          L"Special Attack Camera Sensitivity", AttackCameraTop,
          &PortSettingsImpl::GetSpecialAttackCameraSensitivity,
          &PortSettingsImpl::SetSpecialAttackCameraSensitivity, 0, MaxCameraSpeed / 2, 2},
    Speed{IdSlideCameraLabel, IdSlideCamera, IdSlideCameraValue,
          L"Gravity Slide Camera Sensitivity", SlideCameraTop,
          &PortSettingsImpl::GetSlideCameraSensitivity,
          &PortSettingsImpl::SetSlideCameraSensitivity, 0, MaxCameraSpeed / 2, 2},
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

// The Display tab's rows from top to bottom. The upscaler's sharpening slider stands between the
// first and the second ones, the volume's between those and the third ones, and the HDR sliders
// before the last ones.
constexpr std::array FirstRows{
    Row{IdMonitorLabel, IdMonitor, L"Monitor", MonitorTop},
    Row{IdResolutionLabel, IdResolution, L"Monitor Resolution", ResolutionTop},
    Row{IdRefreshLabel, IdRefresh, L"Refresh Rate", RefreshTop},
    Row{IdVSyncLabel, IdVSync, L"VSync", VSyncTop},
    Row{IdFrameRateLabel, IdFrameRate, L"FPS Cap", FrameRateTop},
    Row{IdAspectLabel, IdAspect, L"Aspect Ratio", AspectTop},
    Row{IdRenderSizeLabel, IdRenderSize, L"Render Resolution", RenderSizeTop},
    Row{IdUpscalerLabel, IdUpscaler, L"Upscaler", UpscalerTop},
    Row{IdUpscaleQualityLabel, IdUpscaleQuality, L"Upscaler Quality", UpscaleQualityTop},
};
constexpr std::array SecondRows{
    Row{IdFrameGenerationLabel, IdFrameGeneration, L"Frame Generation", FrameGenerationTop},
    Row{IdLowLatencyLabel, IdLowLatency, L"Low Latency", LowLatencyTop},
    Row{IdMenuStyleLabel, IdMenuStyle, L"Menu Style", MenuStyleTop},
    Row{IdLanguageLabel, IdLanguage, L"Language", LanguageTop},
};
constexpr std::array ThirdRows{
    Row{IdAudioBackendLabel, IdAudioBackend, L"Audio Backend", AudioBackendTop},
    Row{IdHdrLabel, IdHdr, L"HDR", HdrTop},
};
constexpr std::array LastRows{
    Row{IdCrashCatcherLabel, IdCrashCatcher, L"GPU Crash Catcher", CrashCatcherTop},
    Row{IdAudioDeviceLabel, IdAudioDevice, L"Audio Device", AudioDeviceTop},
    Row{IdPadSpeakerDeviceLabel, IdPadSpeakerDevice, L"DS4 Speaker Device", PadSpeakerDeviceTop},
};
constexpr int MaxVolume = 500; // The volume hotkeys' limit.

// In the order of Settings::VSync.
constexpr std::array VSyncNames{L"Off", L"Double Buffered", L"Triple Buffered"};

// In the order of Settings::Upscaler, UpscaleQuality, FrameGeneration and LowLatency.
constexpr std::array<const wchar_t*, 7> UpscalerChoices{L"Off",  L"FSR 3.1", L"FSR 4", L"DLSS",
                                                        L"XeSS", L"SGSR 2",  L"FSR 1"};
constexpr std::array<const wchar_t*, 5> UpscaleQualityChoices{L"Native AA", L"Quality", L"Balanced",
                                                              L"Performance", L"Ultra Performance"};
constexpr std::array<const wchar_t*, 3> FrameGenerationChoices{L"Off", L"FSR 3.1.4", L"FSR 3.1.6"};
constexpr std::array<const wchar_t*, 4> LowLatencyChoices{L"Off", L"NVIDIA Reflex",
                                                          L"AMD Anti-Lag 2", L"Universal"};
// The lists whose entries depend on the GPU.
constexpr std::array GpuLists{IdUpscaler, IdFrameGeneration, IdLowLatency};

// In the order of Settings::Quality.
constexpr std::array<const wchar_t*, 7> QualityChoices{
    L"Max", L"High", L"PS4 Original", L"Medium", L"Low", L"Lowest", L"Off"};
// In the order of Settings::OcclusionQualities.
constexpr std::array<const wchar_t*, 3> OcclusionChoices{L"PS4 Original", L"Half Resolution",
                                                         L"Off"};
// In the order of Settings::PedestrianDensities.
constexpr std::array<const wchar_t*, 3> PedestrianChoices{L"PS4 Original", L"Low", L"Lowest"};
constexpr std::array<const wchar_t*, 2> SwitchChoices{L"On", L"Off"};
// In the order of Settings::AnisotropyLevels.
constexpr std::array<const wchar_t*, 5> AnisotropyChoices{L"Off", L"2x", L"4x", L"8x",
                                                          L"16x (PS4)"};
constexpr std::array<const wchar_t*, 2> ParticleChoices{L"Full Resolution", L"Half Resolution"};
// Settings::DetailLevels from the finest.
constexpr std::array<const wchar_t*, 7> DetailChoices{L"250%", L"200%", L"150%", L"PS4 Original",
                                                      L"75%",  L"50%",  L"25%"};
// Settings::FarDetailLevels from the farthest.
constexpr std::array<const wchar_t*, 4> FarDetailChoices{L"400%", L"200%", L"150%",
                                                         L"PS4 Original"};
// In the order of Settings::FieldOfViewLevels.
constexpr std::array<const wchar_t*, 15> FieldOfViewChoices{
    L"80%",  L"85%",  L"90%",  L"95%",  L"PS4 Original", L"105%", L"110%", L"115%",
    L"120%", L"125%", L"130%", L"135%", L"140%",         L"145%", L"150%"};
// In the order of Settings::ScreenShakeLevels.
constexpr std::array<const wchar_t*, 11> ScreenShakeChoices{L"Off", L"10%", L"20%",         L"30%",
                                                            L"40%", L"50%", L"60%",         L"70%",
                                                            L"80%", L"90%", L"PS4 Original"};
// In MB; 0 for the memory the driver gives.
constexpr std::array<u32, 14> TextureStreamingSizes{0,    1024,  1536,  2048,  3072,  4096,  6144,
                                                    8192, 10240, 11264, 12288, 16384, 24576, 32768};
constexpr std::array<const wchar_t*, 14> TextureStreamingChoices{
    L"Auto", L"1 GB",  L"1.5 GB", L"2 GB",  L"3 GB",  L"4 GB",  L"6 GB",
    L"8 GB", L"10 GB", L"11 GB",  L"12 GB", L"16 GB", L"24 GB", L"32 GB"};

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
    std::span<const wchar_t* const> choices;
    int (*get)(const Settings::Values&);
    void (*set)(Settings::Values&, int);
};

// Top to bottom.
constexpr std::array GraphicsRows{
    GraphicsRow{
        IdShadowsLabel, IdShadows, L"Shadows", QualityChoices,
        [](const Settings::Values& values) { return static_cast<int>(values.graphics.shadows); },
        [](Settings::Values& values, int choice) {
            values.graphics.shadows = static_cast<Settings::Quality>(choice);
        }},
    GraphicsRow{IdOcclusionLabel, IdOcclusion, L"Ambient Occlusion", OcclusionChoices,
                [](const Settings::Values& values) {
                    return IndexOf(Settings::OcclusionQualities, values.graphics.ambient_occlusion);
                },
                [](Settings::Values& values, int choice) {
                    values.graphics.ambient_occlusion = Settings::OcclusionQualities[choice];
                }},
    GraphicsRow{IdAnisotropyLabel, IdAnisotropy, L"Anisotropic Filtering", AnisotropyChoices,
                [](const Settings::Values& values) {
                    return IndexOf(Settings::AnisotropyLevels,
                                   values.graphics.anisotropic_filtering);
                },
                [](Settings::Values& values, int choice) {
                    values.graphics.anisotropic_filtering = Settings::AnisotropyLevels[choice];
                }},
    GraphicsRow{IdTextureStreamingLabel, IdTextureStreaming, L"Texture Streaming",
                TextureStreamingChoices,
                [](const Settings::Values& values) {
                    return IndexOf(TextureStreamingSizes, values.texture_streaming_mb);
                },
                [](Settings::Values& values, int choice) {
                    values.texture_streaming_mb = TextureStreamingSizes[choice];
                }},
    GraphicsRow{IdParticlesLabel, IdParticles, L"Particles", ParticleChoices,
                [](const Settings::Values& values) {
                    return values.graphics.half_resolution_particles ? 1 : 0;
                },
                [](Settings::Values& values, int choice) {
                    values.graphics.half_resolution_particles = choice == 1;
                }},
    GraphicsRow{IdNearDetailLabel, IdNearDetail, L"Near Environment LOD Quality", DetailChoices,
                [](const Settings::Values& values) {
                    return static_cast<int>(DetailChoices.size()) - 1 -
                           IndexOf(Settings::DetailLevels, values.graphics.near_environment_detail);
                },
                [](Settings::Values& values, int choice) {
                    values.graphics.near_environment_detail =
                        Settings::DetailLevels[DetailChoices.size() - 1 - choice];
                }},
    GraphicsRow{IdFarDetailLabel, IdFarDetail, L"Far Environment LOD Quality", FarDetailChoices,
                [](const Settings::Values& values) {
                    return static_cast<int>(FarDetailChoices.size()) - 1 -
                           IndexOf(Settings::FarDetailLevels,
                                   values.graphics.far_environment_detail);
                },
                [](Settings::Values& values, int choice) {
                    values.graphics.far_environment_detail =
                        Settings::FarDetailLevels[FarDetailChoices.size() - 1 - choice];
                }},
    GraphicsRow{IdCharacterDetailLabel, IdCharacterDetail, L"Character Detail", DetailChoices,
                [](const Settings::Values& values) {
                    return static_cast<int>(DetailChoices.size()) - 1 -
                           IndexOf(Settings::DetailLevels, values.graphics.character_detail);
                },
                [](Settings::Values& values, int choice) {
                    values.graphics.character_detail =
                        Settings::DetailLevels[DetailChoices.size() - 1 - choice];
                }},
    GraphicsRow{IdObjectDistanceLabel, IdObjectDistance, L"Object Draw Distance", DetailChoices,
                [](const Settings::Values& values) {
                    return static_cast<int>(DetailChoices.size()) - 1 -
                           IndexOf(Settings::DetailLevels, values.graphics.object_distance);
                },
                [](Settings::Values& values, int choice) {
                    values.graphics.object_distance =
                        Settings::DetailLevels[DetailChoices.size() - 1 - choice];
                }},
    GraphicsRow{IdPedestriansLabel, IdPedestrians, L"Pedestrian Density", PedestrianChoices,
                [](const Settings::Values& values) {
                    return IndexOf(Settings::PedestrianDensities,
                                   values.graphics.pedestrian_density);
                },
                [](Settings::Values& values, int choice) {
                    values.graphics.pedestrian_density = Settings::PedestrianDensities[choice];
                }},
    GraphicsRow{IdFieldOfViewLabel, IdFieldOfView, L"Field of View", FieldOfViewChoices,
                [](const Settings::Values& values) {
                    return IndexOf(Settings::FieldOfViewLevels, values.graphics.field_of_view);
                },
                [](Settings::Values& values, int choice) {
                    values.graphics.field_of_view = Settings::FieldOfViewLevels[choice];
                }},
    GraphicsRow{IdScreenShakeLabel, IdScreenShake, L"Screen Shake", ScreenShakeChoices,
                [](const Settings::Values& values) {
                    return IndexOf(Settings::ScreenShakeLevels, values.graphics.screen_shake);
                },
                [](Settings::Values& values, int choice) {
                    values.graphics.screen_shake = Settings::ScreenShakeLevels[choice];
                }},
};

// The check boxes right of the lists.
struct GraphicsSwitch {
    int id;
    const wchar_t* text;
    bool Settings::Graphics::* setting;
};
constexpr std::array GraphicsSwitches{
    GraphicsSwitch{IdDepthOfField, L"Depth of Field", &Settings::Graphics::depth_of_field},
    GraphicsSwitch{IdBloom, L"Bloom", &Settings::Graphics::bloom},
    GraphicsSwitch{IdAntialias, L"Anti-Aliasing", &Settings::Graphics::antialiasing},
    GraphicsSwitch{IdOutlines, L"Outlines", &Settings::Graphics::outlines},
    GraphicsSwitch{IdDistortion, L"Distortion", &Settings::Graphics::distortion},
};

// The extras with a check box of their own, by their names, which are its texts: the HUD's in the
// Graphics tab's grey box, then the Trophies tab's and the screenshots'. The list of extras
// leaves them out.
struct ExtraSwitch {
    int id;
    const wchar_t* text;
};
constexpr std::array HudSwitches{
    ExtraSwitch{IdHudGravityMeter, L"HUD Gravity Meter"},
    ExtraSwitch{IdHudHealthBar, L"HUD Health Bar"},
    ExtraSwitch{IdHudCrosshair, L"HUD Crosshair"},
};
constexpr ExtraSwitch TrophyPopups{IdTrophyPopups, L"Show Trophy Pop-ups"};
constexpr ExtraSwitch ScreenshotPopup{IdScreenshotPopup, L"Disable F12 Screenshot Popup"};
constexpr std::array ExtraSwitches{HudSwitches[0], HudSwitches[1], HudSwitches[2], TrophyPopups,
                                   ScreenshotPopup};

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
    // The title bar's, which follows the monitor the window is on.
    UINT frame_dpi = USER_DEFAULT_SCREEN_DPI;
    HFONT font = nullptr;
    HBITMAP banner = nullptr;
    HWND tab = nullptr;
    std::array<HWND, PageCount> pages{};
    // The window's size and the pages' height as built, and the window height that shows the
    // longest page whole, which limits how far the window stretches.
    SIZE built{};
    int tallest = 0;
    int page_height = 0;
    // Whether More Settings is open.
    bool more_open = false;
    // The list's extras, and those with a check box of their own by its id.
    std::vector<GamePatches::Extra> extras;
    std::vector<std::pair<int, GamePatches::Extra>> extra_switches;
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
    bool touch_swipe = false;
    // The back paddles in the input config and as the Button Bindings dialog left them.
    PaddleBindings paddles_saved{};
    PaddleBindings paddles{};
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

    /// Text shown after the translation as it is.
    std::wstring after;

    Phrase(const wchar_t* text) : english{text} {}
    Phrase(std::wstring text) : english{std::move(text)} {}
    Phrase(std::wstring text, std::vector<std::wstring> named)
        : english{std::move(text)}, values{std::move(named)} {}

    std::wstring Shown() const {
        return Language::Text(english, values) + after;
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

void AddTexts(HWND combo, std::span<const wchar_t* const> texts) {
    for (const wchar_t* text : texts) {
        AddText(combo, text);
    }
}

void ClearItems(HWND combo) {
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    g_items.erase(combo);
}

int Tell(HWND window, const Phrase& text, const wchar_t* title, UINT style) {
    return MessageBoxW(window, text.Shown().c_str(), Language::Text(title).c_str(), style);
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

// Shows or hides the controls below More Settings.
void ShowMoreSettings(Dialog& dialog, bool open) {
    dialog.more_open = open;
    Phrase text{L"More Settings"};
    text.after = open ? L" \u25B2" : L" \u25BC";
    SetText(Item(dialog, IdMoreSettings), std::move(text));
    for (int id = IdProxyGroup; id <= IdProxyNote; ++id) {
        ShowWindow(Item(dialog, id), open ? SW_SHOW : SW_HIDE);
    }
}

// The proxy online play connects through. More Settings opens on one that is set.
void ShowProxy(Dialog& dialog, const Settings::Proxy& proxy) {
    SetWindowTextW(Item(dialog, IdProxyHost), Wide(proxy.host).c_str());
    SetWindowTextW(Item(dialog, IdProxyPort), std::to_wstring(proxy.port).c_str());
    SetWindowTextW(Item(dialog, IdProxyUsername), Wide(proxy.username).c_str());
    SetWindowTextW(Item(dialog, IdProxyPassword), Wide(proxy.password).c_str());
    ShowMoreSettings(dialog, !proxy.host.empty());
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

// Gives the combo box's first item another text.
void SetFirstText(HWND combo, Phrase text) {
    const int selected = Selected(combo);
    SendMessageW(combo, CB_DELETESTRING, 0, 0);
    SendMessageW(combo, CB_INSERTSTRING, 0, reinterpret_cast<LPARAM>(text.Shown().c_str()));
    Select(combo, selected);
    g_items[combo].front() = std::move(text);
}

// The place of the level nearest to value.
template <size_t Count>
int NearestLevel(const std::array<u32, Count>& levels, u32 value) {
    const auto distance = [value](u32 level) {
        return level > value ? level - value : value - level;
    };
    return static_cast<int>(std::ranges::min_element(levels, {}, distance) - levels.begin());
}

// Saves the level a slider is at. A value between the levels stays until the slider moves.
template <size_t Count>
void KeepLevel(const std::array<u32, Count>& levels, int at, u32& value) {
    if (at != NearestLevel(levels, value)) {
        value = levels[at];
    }
}

bool Checked(const Dialog& dialog, int id) {
    return SendMessageW(Item(dialog, id), BM_GETCHECK, 0, 0) == BST_CHECKED;
}

// The folder for a game directory of the settings: none stands for the executable's.
std::filesystem::path GameFolder(const std::filesystem::path& game) {
    return game.empty() ? Common::FS::GetExecutableDirectory() : game;
}

// Verify Game Files reads the game found at start, so it waits for the restart when another
// folder is shown.
void EnableVerify(const Dialog& dialog) {
    EnableWindow(Item(dialog, IdVerify),
                 !GameCheck::LooseFiles() && Text(Item(dialog, IdGameFolder)) ==
                                                 GameFolder(PortSettings.GetGameDirectory()));
}

void ShowPaths(const Dialog& dialog, const std::filesystem::path& game, bool global) {
    SetWindowTextW(Item(dialog, IdGameFolder), GameFolder(game).c_str());
    Check(dialog, IdPortableFolder, !global);
    Check(dialog, IdGlobalFolder, global);
    EnableVerify(dialog);
}

// Sets the game's folder, which SaveController saves, and asks for the user folder's mode.
// Returns whether either changed.
bool SavePaths(const Dialog& dialog) {
    std::filesystem::path game{Text(Item(dialog, IdGameFolder))};
    // No folder stands for the executable's.
    if (game == Common::FS::GetExecutableDirectory()) {
        game.clear();
    }
    const bool game_changed = game != PortSettings.GetGameDirectory();
    if (game_changed) {
        PortSettings.SetGameDirectory(game);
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
    const std::filesystem::path found = FindUserData(*folder, ShadPs4Folder(), "savedata", titles);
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

// Asks for a shadPS4 or GR2fork folder and, on the player's word, adds the trophies earned there
// to GRRport's.
void ImportTrophies(HWND window) {
    const std::optional<std::filesystem::path> folder =
        PickFolder(window, Language::Text(L"Choose your shadPS4 or GR2fork folder"));
    if (!folder) {
        return;
    }
    const HCURSOR arrow = SetCursor(LoadCursorA(nullptr, IDC_WAIT));
    const std::filesystem::path found =
        FindUserData(*folder, ShadPs4Folder(), "trophy", Trophies::ProgressFiles());
    SetCursor(arrow);
    if (found.empty()) {
        Tell(window, L"No trophy data found.", L"Import Trophies", MB_OK | MB_ICONWARNING);
        return;
    }
    const std::wstring title = Language::Text(L"Import Trophies");
    const std::array<std::wstring, 1> from{found.wstring()};
    if (MessageBoxW(
            window,
            Language::Text(L"Import trophies?\n{0}\n\nTrophies you have already earned are kept.",
                           from)
                .c_str(),
            title.c_str(), MB_YESNO | MB_ICONQUESTION) != IDYES) {
        return;
    }
    const std::optional<size_t> added = Trophies::Import(found);
    if (!added) {
        Tell(window, L"The trophies could not be imported.", L"Import Trophies",
             MB_OK | MB_ICONWARNING);
    } else if (*added == 0) {
        Tell(window, L"There are no new trophies to import.", L"Import Trophies",
             MB_OK | MB_ICONINFORMATION);
    } else {
        const std::array<std::wstring, 1> count{std::to_wstring(*added)};
        MessageBoxW(window, Language::Text(L"Trophies imported: {0}", count).c_str(), title.c_str(),
                    MB_OK | MB_ICONINFORMATION);
    }
}

// An archive's line in a whole read: its share read so far, or its answer.
Phrase VerifyLine(const GameCheck::WholeArchive& archive) {
    using State = GameCheck::WholeArchive::State;
    const std::wstring name = Common::UTF8ToUTF16W(archive.name);
    switch (archive.state) {
    case State::Reading:
        return {L"{0}: {1}%", {name, std::to_wstring(archive.read * 100 / archive.size)}};
    case State::Good:
        return {L"{0}: good", {name}};
    case State::Differs:
        return {L"{0}: differs from a good dump", {name}};
    case State::NoReference:
        return {L"{0}: no reference for this title", {name}};
    case State::Unread:
        return {L"{0}: could not be read", {name}};
    default:
        return L"";
    }
}

void ShowWholeRead(const Dialog& dialog, const std::vector<GameCheck::WholeArchive>& archives) {
    for (int i = 0; i < VerifyRows; ++i) {
        // Setting an unchanged line would make it flicker.
        const HWND row = Item(dialog, IdVerifyRow + i);
        Phrase line = VerifyLine(archives[i]);
        if (Text(row) != line.Shown()) {
            SetText(row, std::move(line));
        }
    }
}

// A whole read as its window follows it.
struct Verifying {
    const Dialog& dialog;
    std::unique_ptr<GameCheck::WholeRead> read;
    std::vector<GameCheck::WholeArchive> archives;
};

// The window's timer moves the bar and the page's lines and, once every archive has its answer,
// closes the window as Cancel does.
HRESULT CALLBACK OnVerifyEvent(HWND window, UINT notice, WPARAM, LPARAM, LONG_PTR data) {
    auto& verifying = *reinterpret_cast<Verifying*>(data);
    if (notice == TDN_TIMER && !GameCheck::Answered(verifying.archives)) {
        verifying.archives = verifying.read->Read();
        ShowWholeRead(verifying.dialog, verifying.archives);
        SendMessageW(window, TDM_SET_PROGRESS_BAR_POS,
                     static_cast<WPARAM>(GameCheck::ReadShare(verifying.archives) * 100), 0);
        if (GameCheck::Answered(verifying.archives)) {
            SendMessageW(window, TDM_CLICK_BUTTON, IDCANCEL, 0);
        }
    }
    return S_OK;
}

// Reads the game's archives whole behind a window with a progress bar, whose Cancel ends the read,
// and tells the answers in a box. The page's lines keep them.
void VerifyGameFiles(HWND window, const Dialog& dialog) {
    using State = GameCheck::WholeArchive::State;
    Verifying verifying{.dialog = dialog, .read = GameCheck::StartWholeRead()};
    verifying.archives = verifying.read->Read();
    ShowWholeRead(dialog, verifying.archives);
    const std::wstring title = Language::Text(L"Verify Game Files");
    const std::wstring text = Language::Text(L"Verifying the game's files...");
    TASKDIALOGCONFIG config{};
    config.cbSize = sizeof(config);
    config.hwndParent = window;
    config.dwFlags = TDF_POSITION_RELATIVE_TO_WINDOW | TDF_SHOW_PROGRESS_BAR | TDF_CALLBACK_TIMER;
    config.dwCommonButtons = TDCBF_CANCEL_BUTTON;
    config.pszWindowTitle = title.c_str();
    config.pszContent = text.c_str();
    config.pfCallback = &OnVerifyEvent;
    config.lpCallbackData = reinterpret_cast<LONG_PTR>(&verifying);
    TaskDialogIndirect(&config, nullptr, nullptr, nullptr);
    if (!GameCheck::Answered(verifying.archives)) {
        // The archive that Cancel stopped loses its line.
        for (GameCheck::WholeArchive& archive : verifying.archives) {
            if (archive.state == State::Reading) {
                archive.state = State::Waiting;
            }
        }
        ShowWholeRead(dialog, verifying.archives);
        return;
    }
    std::wstring lines;
    for (const GameCheck::WholeArchive& archive : verifying.archives) {
        lines += VerifyLine(archive).Shown() + L'\n';
    }
    const bool bad = std::ranges::any_of(verifying.archives, [](const auto& archive) {
        return archive.state == State::Differs || archive.state == State::Unread;
    });
    MessageBoxW(window, lines.c_str(), title.c_str(),
                MB_OK | (bad ? MB_ICONWARNING : MB_ICONINFORMATION));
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

int SliderAt(const Dialog& dialog, int bar) {
    return static_cast<int>(SendMessageW(Item(dialog, bar), TBM_GETPOS, 0, 0));
}

void ShowDeadzones(const Dialog& dialog, const Deadzones& deadzones) {
    for (size_t i = 0; i < Sticks.size(); ++i) {
        for (size_t j = 0; j < Sticks[i].sliders.size(); ++j) {
            const Slider& slider = Sticks[i].sliders[j];
            SendMessageW(Item(dialog, slider.bar), TBM_SETPOS, TRUE, deadzones[i][j]);
            SetWindowTextW(Item(dialog, slider.value),
                           std::to_wstring(SliderAt(dialog, slider.bar)).c_str());
        }
    }
}

Deadzones ShownDeadzones(const Dialog& dialog) {
    Deadzones deadzones{};
    for (size_t i = 0; i < Sticks.size(); ++i) {
        for (size_t j = 0; j < Sticks[i].sliders.size(); ++j) {
            deadzones[i][j] = SliderAt(dialog, Sticks[i].sliders[j].bar);
        }
    }
    return deadzones;
}

// The number beside a slider follows it.
void ShowSliderValue(const Dialog& dialog, HWND bar) {
    const int id = GetDlgCtrlID(bar);
    const int value = static_cast<int>(SendMessageW(bar, TBM_GETPOS, 0, 0));
    const std::wstring number = std::to_wstring(value);
    const auto show = [&dialog](int item, const std::wstring& text) {
        SetWindowTextW(Item(dialog, item), text.c_str());
    };
    switch (id) {
    case IdVolume:
        show(IdVolumeValue, number + L"%");
        return;
    case IdMouseDpi:
        show(IdMouseDpiValue, number + L"%");
        return;
    case IdGyroDeadzone:
        show(IdGyroDeadzoneValue, number + L"\xb0/s");
        return;
    case IdUpscaleSharpening:
        show(IdUpscaleSharpeningValue,
             std::to_wstring(Settings::UpscaleSharpeningLevels[value]) + L"%");
        return;
    case IdHdrPeak:
        show(IdHdrPeakValue, std::to_wstring(Settings::HdrPeakLevels[value]) + L" nits");
        return;
    case IdHdrWhite:
        show(IdHdrWhiteValue, std::to_wstring(Settings::HdrPaperWhiteLevels[value]) + L" nits");
        return;
    default:
        break;
    }
    EachSpeed([&](const Speed& speed) {
        if (speed.bar == id) {
            show(speed.value, speed.step == 1 ? number + L"%" : number);
        }
    });
    for (size_t i = 0; i < Sticks.size(); ++i) {
        for (size_t j = 0; j < Sticks[i].sliders.size(); ++j) {
            if (Sticks[i].sliders[j].bar != id) {
                continue;
            }
            show(Sticks[i].sliders[j].value, number);
            if (i < FirstTrigger) {
                continue;
            }
            // Moving one past the other moves the other with it.
            const Slider& other = Sticks[i].sliders[1 - j];
            const int shown = SliderAt(dialog, other.bar);
            const int pushed = j == 0 ? std::max(shown, value + 1) : std::min(shown, value - 1);
            if (pushed != shown) {
                SendMessageW(Item(dialog, other.bar), TBM_SETPOS, TRUE, pushed);
                show(other.value, std::to_wstring(pushed));
            }
        }
    }
}

void SetSlider(const Dialog& dialog, int bar, int value) {
    SendMessageW(Item(dialog, bar), TBM_SETPOS, TRUE, value);
    ShowSliderValue(dialog, Item(dialog, bar));
}

// The Automatic choice names the prompts it picks, from the pads connected now.
void ShowAutomaticPrompts(const Dialog& dialog) {
    const auto choice = std::ranges::find(PromptChoices, PromptPacks::AutomaticLayout(),
                                          &decltype(PromptChoices)::value_type::second);
    const std::wstring name = choice != PromptChoices.end() ? choice->first : L"PlayStation";
    for (const int id : {IdPrompts, IdPadPrompts}) {
        SetFirstText(Item(dialog, id), Phrase{L"Automatic ({0})", {Language::Text(name)}});
    }
}

// The Button Prompts choice: "auto" for Automatic.
std::string_view PromptsChoice(const Dialog& dialog) {
    const int chosen = Selected(Item(dialog, IdPrompts));
    return chosen >= 0 ? PromptChoices[chosen].second : "auto";
}

// The prompts whose names the Button Bindings dialog gives the pad's buttons: the Button Prompts
// choice, PlayStation for the keyboard's.
std::string PadNamesLayout(const Dialog& dialog) {
    std::string_view layout = PromptsChoice(dialog);
    if (layout == "auto") {
        layout = PromptPacks::AutomaticLayout();
    }
    return std::string(layout == KeyboardPrompts ? "playstation" : layout);
}

// Shows the inputs that open the trophy list in the game.
void ShowTrophyList(const Dialog& dialog) {
    SetWindowTextW(Item(dialog, IdTrophyKeys),
                   CombinationText(dialog.hotkeys[Input::TrophyListHotkey], false, {}).c_str());
    SetWindowTextW(Item(dialog, IdTrophyButtons),
                   CombinationText(dialog.trophy_buttons, true, PadNamesLayout(dialog)).c_str());
}

// Takes keys or pad buttons for the trophy list. The game gives an input that does something else
// already to that, so such an input is turned down.
void ChangeTrophyInputs(HWND window, Dialog& dialog, bool pad) {
    const std::wstring label = Language::Text(L"Trophy List in Game");
    std::string inputs = CaptureCombination(window, dialog.font, dialog.dpi, label, pad);
    if (inputs.empty()) {
        return;
    }
    const KeyBindings keys =
        dialog.key_bindings ? *dialog.key_bindings : ReadKeyBindings(dialog.input_config);
    const std::wstring use =
        pad ? ButtonUse(dialog.pad_bindings ? *dialog.pad_bindings
                                            : Input::PadBindings::Read(dialog.input_config),
                        dialog.paddles, inputs)
            : Language::Text(Wide(
                  InputOwner(keys, dialog.hotkeys, inputs, keys.size() + Input::TrophyListHotkey)));
    if (!use.empty()) {
        const std::wstring text = CombinationText(inputs, pad, PadNamesLayout(dialog));
        Tell(window, Phrase{L"{0} is already used by {1}; {2} keeps its key.", {text, use, label}},
             L"Trophies", MB_OK | MB_ICONWARNING);
        return;
    }
    (pad ? dialog.trophy_buttons : dialog.hotkeys[Input::TrophyListHotkey]) = std::move(inputs);
    ShowTrophyList(dialog);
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
        Check(dialog, toggle.id, (PortSettings.*toggle.get)());
    }
    SetSlider(dialog, IdMouseDpi, PortSettings.GetMouseDpi());
    EachSpeed([&](const Speed& speed) {
        SetSlider(dialog, speed.bar, (PortSettings.*speed.get)() / speed.step);
    });
    SetSlider(dialog, IdGyroDeadzone, PortSettings.GetGyroDeadzone());
    dialog.input_config = Input::GetInputConfigFile(
        PortSettings.IsUseUnifiedInputConfig() ? "default" : GameCheck::TitleId());
    dialog.global_config = Input::GetInputConfigFile("global");
    dialog.hotkeys_saved = ReadHotkeys(dialog.global_config);
    dialog.hotkeys = dialog.hotkeys_saved;
    dialog.trophy_buttons_saved = ReadTrophyButtons(dialog.global_config);
    dialog.trophy_buttons = dialog.trophy_buttons_saved;
    ShowDeadzones(dialog, ReadDeadzones(dialog.input_config));
    dialog.deadzones = ShownDeadzones(dialog);
    dialog.paddles_saved = ReadPaddles(dialog.input_config);
    dialog.paddles = dialog.paddles_saved;
    dialog.touch_swipe = ReadTouchSwipe(dialog.input_config);
    Check(dialog, IdTouchSwipe, dialog.touch_swipe);
    dialog.default_pad = PortSettings.GetDefaultControllerId();
}

// Saves the check boxes, the gyro deadzone, the mouse speeds and the default gamepad to config.json
// and the stick and trigger deadzones and the touch pad swipe switch to the input config. The
// gamepad picked plays as player 1 in this run.
void SaveController(HWND window, const Dialog& dialog) {
    for (const Toggle& toggle : Toggles) {
        (PortSettings.*toggle.set)(Checked(dialog, toggle.id), false);
    }
    PortSettings.SetGyroDeadzone(SliderAt(dialog, IdGyroDeadzone), false);
    PortSettings.SetMouseDpi(SliderAt(dialog, IdMouseDpi), false);
    EachSpeed([&](const Speed& speed) {
        // A saved value between the slider's steps stays until the slider moves.
        if (const int at = SliderAt(dialog, speed.bar);
            at != (PortSettings.*speed.get)() / speed.step) {
            (PortSettings.*speed.set)(at * speed.step, false);
        }
    });
    PortSettings.SetDefaultControllerId(dialog.default_pad);
    PortSettings.Save();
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
        lines.push_back(TouchSwipeLine(touch_swipe));
    }
    if ((!lines.empty() && !SaveConfigLines(dialog.input_config, lines)) ||
        (dialog.paddles != dialog.paddles_saved &&
         !SavePaddles(dialog.input_config, dialog.paddles))) {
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
    std::vector<ConfigLine> lines = HotkeyLines(dialog.hotkeys, dialog.hotkeys_saved);
    if (dialog.trophy_buttons != dialog.trophy_buttons_saved) {
        lines.push_back(TrophyButtonsLine(dialog.trophy_buttons));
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
    for (const int id : {IdHdrPeakLabel, IdHdrPeak, IdHdrPeakValue, IdHdrWhiteLabel, IdHdrWhite,
                         IdHdrWhiteValue}) {
        EnableWindow(Item(dialog, id), Selected(Item(dialog, IdHdr)) == 0);
    }
}

std::string_view ShownAspect(const Dialog& dialog) {
    const int aspect = Selected(Item(dialog, IdAspect));
    return aspect >= 0 ? GamePatches::Aspects[aspect].name : std::string_view{};
}

// The size Automatic takes on the monitor and at the aspect ratio shown.
const GamePatches::RenderSize& AutomaticRenderSize(const Dialog& dialog) {
    return GamePatches::NearestSize(ShownAspect(dialog), dialog.modes.current_width,
                                    dialog.modes.current_height);
}

// Lists the upscaler's qualities, each with the scene's size at the aspect ratio and the render
// size shown, and enables what the upscaler shown leaves a use for.
void ShowUpscaleSizes(const Dialog& dialog) {
    const int size = Selected(Item(dialog, IdRenderSize));
    const GamePatches::RenderSize& shown =
        size > 0 ? GamePatches::RenderSizes[size - 1] : AutomaticRenderSize(dialog);
    const GamePatches::Picture picture =
        GamePatches::PictureOf(ShownAspect(dialog), std::string(shown.name));
    const auto upscaler = static_cast<Settings::Upscaler>(Selected(Item(dialog, IdUpscaler)));
    const auto scene = [round_up = upscaler == Settings::Upscaler::Xess](u32 output, size_t i) {
        const float ratio = Settings::UpscaleRatio(static_cast<Settings::UpscaleQuality>(i));
        return std::to_wstring(Settings::SceneSize(output, ratio, round_up));
    };
    const HWND combo = Item(dialog, IdUpscaleQuality);
    const int selected = Selected(combo);
    ClearItems(combo);
    for (size_t i = 0; i < UpscaleQualityChoices.size(); ++i) {
        Phrase item{UpscaleQualityChoices[i]};
        item.after = L" (" + scene(picture.width, i) + L" x " + scene(picture.height, i) + L")";
        AddText(combo, std::move(item));
    }
    Select(combo, selected);
    EnableWindow(Item(dialog, IdUpscaleQualityLabel), upscaler != Settings::Upscaler::Off);
    EnableWindow(combo, upscaler != Settings::Upscaler::Off);
    EnableWindow(Item(dialog, IdAntialias), !Settings::ReplacesAntialiasing(upscaler));
}

// Lists Automatic, with the size it takes, then the render sizes.
void FillRenderSizes(const Dialog& dialog, int chosen) {
    const HWND combo = Item(dialog, IdRenderSize);
    ClearItems(combo);
    AddText(combo, Phrase{L"Automatic ({0})", {Wide(AutomaticRenderSize(dialog).name)}});
    for (const GamePatches::RenderSize& size : GamePatches::RenderSizes) {
        AddText(combo, Wide(size.name));
    }
    Select(combo, chosen);
    ShowUpscaleSizes(dialog);
}

// Whether the GPU runs an entry of one of the GpuLists.
bool GpuRuns(int list, int entry) {
    switch (list) {
    case IdUpscaler:
        return DetectedGpu().Runs(static_cast<Settings::Upscaler>(entry));
    case IdFrameGeneration:
        return DetectedGpu().Runs(static_cast<Settings::FrameGeneration>(entry));
    default:
        return DetectedGpu().Runs(static_cast<Settings::LowLatency>(entry));
    }
}

// A saved choice the GPU does not run shows as Off and stays saved until another is picked.
void ShowGpuChoices(const Dialog& dialog) {
    const Settings::Graphics& graphics = dialog.values.graphics;
    const auto show = [&dialog](int list, int entry) {
        Select(Item(dialog, list), GpuRuns(list, entry) ? entry : 0);
    };
    show(IdUpscaler, static_cast<int>(graphics.upscaler));
    show(IdFrameGeneration, static_cast<int>(graphics.frame_generation));
    show(IdLowLatency, static_cast<int>(graphics.low_latency));
    ShowUpscaleSizes(dialog);
}

// Takes the entry picked in one of the GpuLists. One the GPU does not run gives way to the last
// choice.
void TakeGpuChoice(Dialog& dialog, int list) {
    const int entry = Selected(Item(dialog, list));
    if (GpuRuns(list, entry)) {
        Settings::Graphics& graphics = dialog.values.graphics;
        if (list == IdUpscaler) {
            graphics.upscaler = static_cast<Settings::Upscaler>(entry);
        } else if (list == IdFrameGeneration) {
            graphics.frame_generation = static_cast<Settings::FrameGeneration>(entry);
        } else {
            graphics.low_latency = static_cast<Settings::LowLatency>(entry);
        }
    }
    ShowGpuChoices(dialog);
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
    Check(dialog, IdSlideMotion, game.slide_motion);
    // Prompts the list lacks select none.
    const auto prompts = std::ranges::find(PromptChoices, std::string_view{game.button_prompts},
                                           &decltype(PromptChoices)::value_type::second);
    for (const int id : {IdPrompts, IdPadPrompts}) {
        Select(Item(dialog, id), static_cast<int>(prompts - PromptChoices.begin()));
    }
    const auto on = [&game](const GamePatches::Extra& extra) {
        const auto chosen = game.extras.find(extra.name);
        return chosen != game.extras.end() ? chosen->second : extra.listed_on;
    };
    for (size_t i = 0; i < dialog.extras.size(); ++i) {
        CheckRow(Item(dialog, IdExtras), static_cast<int>(i), on(dialog.extras[i]));
    }
    for (const auto& [id, extra] : dialog.extra_switches) {
        Check(dialog, id, on(extra));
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
    game.slide_motion = Checked(dialog, IdSlideMotion);
    if (const int prompts = Selected(Item(dialog, IdPrompts)); prompts >= 0) {
        game.button_prompts = PromptChoices[prompts].second;
    }
    game.extras.clear();
    const auto keep = [&game](const GamePatches::Extra& extra, bool on) {
        if (on != extra.listed_on) {
            game.extras.emplace(extra.name, on);
        }
    };
    for (size_t i = 0; i < dialog.extras.size(); ++i) {
        keep(dialog.extras[i], RowChecked(Item(dialog, IdExtras), static_cast<int>(i)));
    }
    for (const auto& [id, extra] : dialog.extra_switches) {
        keep(extra, Checked(dialog, id));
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
    for (const GraphicsSwitch& graphics : GraphicsSwitches) {
        values.graphics.*graphics.setting = Checked(dialog, graphics.id);
    }
    if (const int quality = Selected(Item(dialog, IdUpscaleQuality)); quality >= 0) {
        values.graphics.upscale_quality = static_cast<Settings::UpscaleQuality>(quality);
    }
    values.graphics.upscale_sharpening =
        Settings::UpscaleSharpeningLevels[SliderAt(dialog, IdUpscaleSharpening)];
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
    for (const GraphicsSwitch& graphics : GraphicsSwitches) {
        Check(dialog, graphics.id, values.graphics.*graphics.setting);
    }
    Select(Item(dialog, IdUpscaleQuality), static_cast<int>(values.graphics.upscale_quality));
    SetSlider(dialog, IdUpscaleSharpening,
              IndexOf(Settings::UpscaleSharpeningLevels, values.graphics.upscale_sharpening));
    ShowGpuChoices(dialog);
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
    Select(Item(dialog, IdHdr), display.hdr ? 0 : 1);
    SetSlider(dialog, IdHdrPeak, NearestLevel(Settings::HdrPeakLevels, display.hdr_peak_nits));
    SetSlider(dialog, IdHdrWhite,
              NearestLevel(Settings::HdrPaperWhiteLevels, display.hdr_paper_white_nits));
    Select(Item(dialog, IdCrashCatcher), display.gpu_crash_catcher ? 0 : 1);
    UpdateEnabled(dialog);
}

// The primary monitor is stored as none, so it follows the primary monitor when that changes.
Settings::Display Read(const Dialog& dialog) {
    Settings::Display display = dialog.values.display;
    display.fullscreen = Checked(dialog, IdFullscreen);
    display.exclusive = Checked(dialog, IdExclusive);
    display.gpu_crash_catcher = Selected(Item(dialog, IdCrashCatcher)) == 0;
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
    display.hdr = Selected(Item(dialog, IdHdr)) == 0;
    KeepLevel(Settings::HdrPeakLevels, SliderAt(dialog, IdHdrPeak), display.hdr_peak_nits);
    KeepLevel(Settings::HdrPaperWhiteLevels, SliderAt(dialog, IdHdrWhite),
              display.hdr_paper_white_nits);
    return display;
}

struct VideoCard {
    std::wstring name;
    // Its own memory and the RAM the system lends it.
    u64 bytes = 0;
    u64 shared = 0;
    // An integrated GPU, whose memory is all RAM.
    bool integrated = false;
};

// Whether the adapter's memory is the system's RAM.
bool Integrated(IDXGIAdapter1* adapter) {
    ID3D11Device* device = nullptr;
    if (FAILED(D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0,
                                 D3D11_SDK_VERSION, &device, nullptr, nullptr))) {
        return false;
    }
    D3D11_FEATURE_DATA_D3D11_OPTIONS2 options{};
    const bool unified = SUCCEEDED(device->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS2,
                                                               &options, sizeof(options))) &&
                         options.UnifiedMemoryArchitecture;
    device->Release();
    return unified;
}

// The GPU GRRport draws with: the first that is not integrated, else the first; empty for none.
VideoCard FindVideoCard() {
    const GrrPort::HeldSpace held{1ull << 40};
    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory)))) {
        return {};
    }
    std::optional<VideoCard> first;
    std::optional<VideoCard> discrete;
    IDXGIAdapter1* adapter = nullptr;
    for (UINT i = 0; !discrete && SUCCEEDED(factory->EnumAdapters1(i, &adapter)); i++) {
        DXGI_ADAPTER_DESC1 desc{};
        if (SUCCEEDED(adapter->GetDesc1(&desc)) && (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0) {
            const VideoCard card{desc.Description, desc.DedicatedVideoMemory,
                                 desc.SharedSystemMemory, Integrated(adapter)};
            if (!first) {
                first = card;
            }
            if (!card.integrated) {
                discrete = card;
            }
        }
        adapter->Release();
    }
    factory->Release();
    return discrete.value_or(first.value_or(VideoCard{}));
}

// The installed RAM, which includes what firmware keeps for an integrated GPU.
u64 InstalledRam() {
    ULONGLONG kilobytes = 0;
    if (GetPhysicallyInstalledSystemMemory(&kilobytes)) {
        return u64{kilobytes} << 10;
    }
    MEMORYSTATUSEX status{.dwLength = sizeof(MEMORYSTATUSEX)};
    return GlobalMemoryStatusEx(&status) ? status.ullTotalPhys : 0;
}

// A size in MB as GB with at most one decimal.
std::wstring Gigabytes(u64 megabytes) {
    const u64 tenths = (megabytes * 10 + 512) / 1024;
    std::wstring text = std::to_wstring(tenths / 10);
    if (tenths % 10 != 0) {
        text += L"." + std::to_wstring(tenths % 10);
    }
    return text + L" GB";
}

// Auto names the GPU and its memory, or its share of RAM if it is integrated.
Phrase AutomaticStreaming() {
    const VideoCard card = FindVideoCard();
    if (card.integrated) {
        const u64 share = std::min(card.bytes + card.shared, Settings::RamShare(InstalledRam()));
        return {L"Auto ({0} of RAM, {1})", {Gigabytes(share >> 20), card.name}};
    }
    if (card.bytes != 0) {
        return {L"Auto ({0}, {1})", {Gigabytes(card.bytes >> 20), card.name}};
    }
    return L"Auto";
}

// A strip of the game's picture with Kat's head left of the middle, and the logo where it is
// darkened to the right. The strip's pixels are those of a 1920 x 1080 picture.
HBITMAP ComposeBanner(const Art& art, int width, int height) {
    return Art::Render(width, height, [&](Gdiplus::Graphics& graphics) {
        const float scale = art.SplashWidth() / 1920.0f;
        const float full_width = static_cast<float>(width);
        const float full_height = static_cast<float>(height);
        const float part_width = 1500.0f * scale;
        const float part_height = part_width * full_height / full_width;
        art.DrawSplash(
            graphics, {0.0f, 0.0f, full_width, full_height},
            {130.0f * scale, 465.0f * scale - part_height / 2.0f, part_width, part_height});
        Art::Fade(graphics, {full_width * 0.5f, 0.0f, full_width * 0.5f, full_height}, 170);
        const float logo_height = full_height * LogoHeight / BannerHeight;
        const float logo_width = logo_height * art.LogoAspect();
        art.DrawLogo(graphics, {full_width - full_height * LogoRight / BannerHeight - logo_width,
                                (full_height - logo_height) / 2.0f, logo_width, logo_height});
    });
}

// Pixels a page's content is squeezed towards its left edge, so its scroll bar covers none of it.
constexpr int PageSqueeze = 8;

int Squeezed(int x) {
    constexpr int width = TabArea.right - TabArea.left;
    return TabArea.left + MulDiv(x - TabArea.left, width - PageSqueeze, width);
}

// left and top are in the dialog's client area at 96 DPI; origin is the parent's place in it.
HWND MakeControl(const Dialog& dialog, HWND parent, POINT origin, const wchar_t* type,
                 const Phrase& text, DWORD style, int id, int left, int top, int width,
                 int height) {
    if (std::ranges::find(dialog.pages, parent) != dialog.pages.end()) {
        width = Squeezed(left + width) - Squeezed(left);
        left = Squeezed(left);
    }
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
    ShowAutomaticPrompts(dialog);
    ShowTrophyList(dialog);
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

// The wheel over a slider or a closed list scrolls the page instead of changing the setting, and a
// control that takes the focus scrolls into view.
void ScrollPage(HWND page, int distance);

LRESULT CALLBACK WheelToPage(HWND control, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR,
                             DWORD_PTR) {
    if (message == WM_MOUSEWHEEL && !SendMessageW(control, CB_GETDROPPEDSTATE, 0, 0)) {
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

// Paints the closed field of an owner-drawn list as Windows paints the other lists': its own would
// be white, with another arrow.
void PaintGpuField(HWND combo) {
    COMBOBOXINFO info{sizeof(info)};
    GetComboBoxInfo(combo, &info);
    RECT field{};
    GetClientRect(combo, &field);
    POINT pointer{};
    GetCursorPos(&pointer);
    const int state = !IsWindowEnabled(combo)                         ? CBRO_DISABLED
                      : SendMessageW(combo, CB_GETDROPPEDSTATE, 0, 0) ? CBRO_PRESSED
                      : WindowFromPoint(pointer) == combo             ? CBRO_HOT
                                                                      : CBRO_NORMAL;
    PAINTSTRUCT paint{};
    const HDC dc = BeginPaint(combo, &paint);
    const HGDIOBJ old_font =
        SelectObject(dc, reinterpret_cast<HFONT>(SendMessageW(combo, WM_GETFONT, 0, 0)));
    const HTHEME theme = OpenThemeData(combo, VSCLASS_COMBOBOX);
    if (theme != nullptr) {
        DrawThemeBackground(theme, dc, CP_READONLY, state, &field, nullptr);
        const RECT arrow{info.rcButton.left - 2, field.top, field.right, field.bottom};
        DrawThemeBackground(theme, dc, CP_DROPDOWNBUTTONRIGHT,
                            state == CBRO_DISABLED ? CBXSR_DISABLED : CBXSR_NORMAL, &arrow,
                            nullptr);
    } else {
        // Without visual styles, as in some Wine prefixes.
        FillRect(dc, &field, GetSysColorBrush(COLOR_WINDOW));
        DrawEdge(dc, &field, EDGE_SUNKEN, BF_RECT);
        DrawFrameControl(dc, &info.rcButton, DFC_SCROLL,
                         DFCS_SCROLLCOMBOBOX | (state == CBRO_DISABLED ? DFCS_INACTIVE : 0u));
    }
    if (const int entry = Selected(combo); entry >= 0) {
        constexpr DWORD Format = DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX;
        const std::wstring text = g_items.at(combo)[entry].Shown();
        RECT area = info.rcItem;
        area.left += 1;
        if (theme != nullptr) {
            DrawThemeText(theme, dc, CP_READONLY, state, text.c_str(), -1, Format, 0, &area);
        } else {
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc,
                         GetSysColor(state == CBRO_DISABLED ? COLOR_GRAYTEXT : COLOR_WINDOWTEXT));
            DrawTextW(dc, text.c_str(), -1, &area, Format);
        }
    }
    if (GetFocus() == combo && (SendMessageW(combo, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS) == 0) {
        DrawFocusRect(dc, &info.rcItem);
    }
    if (theme != nullptr) {
        CloseThemeData(theme);
    }
    SelectObject(dc, old_font);
    EndPaint(combo, &paint);
}

// Draws an entry of the open list, grey and never marked when the GPU does not run it.
void DrawGpuEntry(HWND combo, const DRAWITEMSTRUCT& item) {
    const int entry = static_cast<int>(item.itemID);
    const bool runs = GpuRuns(GetDlgCtrlID(combo), entry);
    const bool marked = runs && (item.itemState & ODS_SELECTED) != 0;
    FillRect(item.hDC, &item.rcItem, GetSysColorBrush(marked ? COLOR_HIGHLIGHT : COLOR_WINDOW));
    SetBkMode(item.hDC, TRANSPARENT);
    SetTextColor(item.hDC, GetSysColor(marked ? COLOR_HIGHLIGHTTEXT
                                       : runs ? COLOR_WINDOWTEXT
                                              : COLOR_GRAYTEXT));
    RECT area = item.rcItem;
    area.left += 2;
    DrawTextW(item.hDC, g_items.at(combo)[entry].Shown().c_str(), -1, &area,
              DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    if (marked && (item.itemState & (ODS_FOCUS | ODS_NOFOCUSRECT)) == ODS_FOCUS) {
        DrawFocusRect(item.hDC, &item.rcItem);
    }
}

// One of the GpuLists, owner-drawn for the entries the GPU does not run.
// The arrow keys, a controller's directions among them, pass over those.
LRESULT CALLBACK GpuList(HWND combo, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR,
                         DWORD_PTR) {
    switch (message) {
    case WM_PAINT:
        PaintGpuField(combo);
        return 0;
    case WM_DRAWITEM:
        // The open list sends its entries here.
        DrawGpuEntry(combo, *reinterpret_cast<const DRAWITEMSTRUCT*>(lparam));
        return TRUE;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
    case WM_UPDATEUISTATE:
    case CB_SETCURSEL: {
        // Windows draws the field itself for these, or not at all for a new choice.
        const LRESULT result = DefSubclassProc(combo, message, wparam, lparam);
        RedrawWindow(combo, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
        return result;
    }
    case WM_KEYDOWN: {
        const int step = wparam == VK_UP || wparam == VK_LEFT      ? -1
                         : wparam == VK_DOWN || wparam == VK_RIGHT ? 1
                                                                   : 0;
        if (step == 0) {
            break;
        }
        const int list = GetDlgCtrlID(combo);
        const int count = static_cast<int>(SendMessageW(combo, CB_GETCOUNT, 0, 0));
        int entry = Selected(combo) + step;
        while (entry >= 0 && entry < count && !GpuRuns(list, entry)) {
            entry += step;
        }
        if (entry >= 0 && entry < count) {
            Select(combo, entry);
            SendMessageW(GetParent(combo), WM_COMMAND, MAKEWPARAM(list, CBN_SELCHANGE),
                         reinterpret_cast<LPARAM>(combo));
        }
        return 0;
    }
    }
    return DefSubclassProc(combo, message, wparam, lparam);
}

void BuildDisplay(Dialog& dialog, POINT page_origin) {
    const HWND display_page = dialog.pages[DisplayPage];
    std::vector<HWND> page_order;
    page_order.push_back(MakeControl(dialog, display_page, page_origin, WC_BUTTONW, L"Fullscreen",
                                     BS_AUTOCHECKBOX | WS_TABSTOP, IdFullscreen, CheckLeft,
                                     FullscreenTop, CheckWidth, CheckHeight));
    page_order.push_back(MakeControl(dialog, display_page, page_origin, WC_BUTTONW,
                                     L"Exclusive Fullscreen", BS_AUTOCHECKBOX | WS_TABSTOP,
                                     IdExclusive, CheckLeft, ExclusiveTop, CheckWidth,
                                     CheckHeight));
    const auto add_row = [&](const Row& row) {
        page_order.push_back(MakeControl(dialog, display_page, page_origin, WC_STATICW, row.text,
                                         SS_LEFT | SS_CENTERIMAGE, row.label, LabelLeft, row.top,
                                         LabelWidth, ComboHeight));
        const bool gpu = std::ranges::contains(GpuLists, row.combo);
        const HWND combo = MakeControl(dialog, display_page, page_origin, WC_COMBOBOXW, L"",
                                       CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP |
                                           (gpu ? CBS_OWNERDRAWFIXED | CBS_HASSTRINGS : 0),
                                       row.combo, ComboLeft, row.top, ComboWidth, ComboListHeight);
        if (gpu) {
            // The field's height and an entry's, as in the lists that Windows draws.
            for (const int part : {-1, 0}) {
                SendMessageW(combo, CB_SETITEMHEIGHT, static_cast<WPARAM>(part),
                             SendMessageW(Item(dialog, IdMonitor), CB_GETITEMHEIGHT,
                                          static_cast<WPARAM>(part), 0));
            }
            SetWindowSubclass(combo, &GpuList, 0, 0);
        }
        page_order.push_back(combo);
    };
    const auto add_slider = [&](const wchar_t* text, int label, int slider, int value, int top,
                                int high, int value_width = SliderValueWidth) {
        const int right = ComboLeft + ComboWidth;
        page_order.push_back(MakeControl(dialog, display_page, page_origin, WC_STATICW, text,
                                         SS_LEFT, label, LabelLeft, top,
                                         right - value_width - LabelLeft, InfoHeight));
        page_order.push_back(MakeControl(dialog, display_page, page_origin, WC_STATICW, L"",
                                         SS_RIGHT, value, right - value_width, top, value_width,
                                         InfoHeight));
        const HWND bar =
            MakeControl(dialog, display_page, page_origin, TRACKBAR_CLASSW, L"",
                        TBS_HORZ | TBS_NOTICKS | WS_TABSTOP, slider, LabelLeft - SliderOverhang,
                        top + SliderTop, right - LabelLeft + 2 * SliderOverhang, SliderHeight);
        SendMessageW(bar, TBM_SETRANGE, FALSE, MAKELPARAM(0, high));
        page_order.push_back(bar);
    };
    const auto add_rows = [&](std::span<const Row> rows) {
        for (const Row& row : rows) {
            add_row(row);
        }
    };
    add_rows(FirstRows);
    add_slider(L"Upscaler Sharpening", IdUpscaleSharpeningLabel, IdUpscaleSharpening,
               IdUpscaleSharpeningValue, UpscaleSharpeningTop,
               static_cast<int>(Settings::UpscaleSharpeningLevels.size()) - 1);
    add_rows(SecondRows);
    add_slider(L"Volume", IdVolumeLabel, IdVolume, IdVolumeValue, VolumeTop, MaxVolume);
    add_rows(ThirdRows);
    add_slider(L"HDR Peak Brightness", IdHdrPeakLabel, IdHdrPeak, IdHdrPeakValue, HdrPeakTop,
               static_cast<int>(Settings::HdrPeakLevels.size()) - 1, NitValueWidth);
    add_slider(L"HDR Paper White", IdHdrWhiteLabel, IdHdrWhite, IdHdrWhiteValue, HdrWhiteTop,
               static_cast<int>(Settings::HdrPaperWhiteLevels.size()) - 1, NitValueWidth);
    add_rows(LastRows);
    KeepTabOrder(page_order);
}

void BuildGraphics(Dialog& dialog, POINT page_origin) {
    const HWND graphics_page = dialog.pages[GraphicsPage];
    std::vector<HWND> graphics_order;
    const auto add_choice = [&](int label, int combo, const wchar_t* text, int top) {
        graphics_order.push_back(MakeControl(dialog, graphics_page, page_origin, WC_STATICW, text,
                                             SS_LEFT | SS_CENTERIMAGE, label, LabelLeft, top,
                                             ChoiceLabelWidth, ComboHeight));
        graphics_order.push_back(MakeControl(dialog, graphics_page, page_origin, WC_COMBOBOXW, L"",
                                             CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, combo,
                                             ChoiceLeft, top, ChoiceWidth, ComboListHeight));
    };
    add_choice(IdPresetLabel, IdPreset, L"Preset", PresetTop);
    for (const Settings::Preset& preset : Settings::Presets) {
        AddText(Item(dialog, IdPreset), Wide(preset.name));
    }
    AddText(Item(dialog, IdPreset), L"Custom");
    for (size_t i = 0; i < GraphicsRows.size(); ++i) {
        const GraphicsRow& row = GraphicsRows[i];
        add_choice(row.label, row.combo, row.text, PassTop + static_cast<int>(i) * PassStep);
        AddTexts(Item(dialog, row.combo), row.choices);
    }
    SetFirstText(Item(dialog, IdTextureStreaming), AutomaticStreaming());
    SendMessageW(Item(dialog, IdTextureStreaming), CB_SETDROPPEDWIDTH,
                 Scaled(dialog, TextureStreamingListWidth), 0);
    const auto add_switches = [&](const auto& switches, int top) {
        for (size_t i = 0; i < switches.size(); ++i) {
            graphics_order.push_back(
                MakeControl(dialog, graphics_page, page_origin, WC_BUTTONW, switches[i].text,
                            BS_AUTOCHECKBOX | WS_TABSTOP, switches[i].id, SwitchLeft,
                            top + static_cast<int>(i) * SwitchStep, SwitchWidth, CheckHeight));
        }
    };
    add_switches(GraphicsSwitches, PassTop);
    MakeControl(dialog, graphics_page, page_origin, WC_STATICW, L"", SS_GRAYFRAME, IdHudBox,
                HudBox.left, HudBox.top, HudBox.right - HudBox.left, HudBox.bottom - HudBox.top);
    add_switches(HudSwitches, HudBox.top + HudInset);
    graphics_order.push_back(MakeControl(
        dialog, graphics_page, page_origin, WC_STATICW,
        L"Steam Deck also sets Aspect Ratio to 16:10, Render Resolution to 720p (1280 x 800) and "
        L"VSync to Off on the Display tab, and Swap Gyro Yaw/Roll and Invert Gyro Yaw on the "
        L"Controller tab. Changing a choice makes the preset Custom. With Texture Streaming "
        L"below the GPU's memory, textures keep fewer mip levels: first those not drawn for a "
        L"while, then the largest.",
        SS_LEFT, IdGraphicsNote, LabelLeft, GraphicsNoteTop, ContentRight - LabelLeft,
        5 * InfoHeight));
    KeepTabOrder(graphics_order);
}

void BuildController(Dialog& dialog, POINT page_origin) {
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
    const int gyro_left = ControllerGroup.left + GroupInset;
    const int gyro_right = ControllerGroup.right - GroupInset;
    controller_order.push_back(add(
        WC_STATICW, L"Gyro Deadzone", SS_LEFT, IdGyroDeadzoneLabel,
        {gyro_left, GyroDeadzoneTop, gyro_right - SliderValueWidth, GyroDeadzoneTop + InfoHeight}));
    controller_order.push_back(add(WC_STATICW, L"", SS_RIGHT, IdGyroDeadzoneValue,
                                   {gyro_right - SliderValueWidth, GyroDeadzoneTop, gyro_right,
                                    GyroDeadzoneTop + InfoHeight}));
    const int gyro_bar_top = GyroDeadzoneTop + SliderTop;
    const HWND gyro_bar =
        add(TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_NOTICKS | WS_TABSTOP, IdGyroDeadzone,
            {gyro_left - SliderOverhang, gyro_bar_top, gyro_right + SliderOverhang,
             gyro_bar_top + SliderHeight});
    SendMessageW(gyro_bar, TBM_SETRANGE, FALSE, MAKELPARAM(0, MaxGyroDeadzone));
    controller_order.push_back(gyro_bar);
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
    // A slider in its group box: its label, its value and its bar from low to high.
    const auto add_group_slider = [&](const auto& slider, const RECT& group, int low, int high) {
        const int left = group.left + GroupInset;
        const int right = group.right - GroupInset;
        controller_order.push_back(
            add(WC_STATICW, slider.text, SS_LEFT, slider.label,
                {left, slider.top, right - SliderValueWidth, slider.top + InfoHeight}));
        controller_order.push_back(
            add(WC_STATICW, L"", SS_RIGHT, slider.value,
                {right - SliderValueWidth, slider.top, right, slider.top + InfoHeight}));
        const int bar_top = slider.top + SliderTop;
        const HWND bar =
            add(TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_NOTICKS | WS_TABSTOP, slider.bar,
                {left - SliderOverhang, bar_top, right + SliderOverhang, bar_top + SliderHeight});
        SendMessageW(bar, TBM_SETRANGE, FALSE, MAKELPARAM(low, high));
        controller_order.push_back(bar);
    };
    for (const Stick& stick : Sticks) {
        controller_order.push_back(
            add(WC_BUTTONW, stick.text, BS_GROUPBOX, stick.group, stick.area));
        for (const Slider& slider : stick.sliders) {
            add_group_slider(slider, stick.area, slider.low, slider.high);
        }
    }
    controller_order.push_back(add(WC_BUTTONW, L"Controller Sensitivity", BS_GROUPBOX,
                                   IdSensitivityGroup, SensitivityGroup));
    for (const Speed& speed : SpecialCameras) {
        add_group_slider(speed, SensitivityGroup, speed.low, speed.high);
    }
    controller_order.push_back(add(
        WC_BUTTONW, L"Gravity Slide Motion Steering", BS_AUTOCHECKBOX | WS_TABSTOP, IdSlideMotion,
        {SensitivityGroup.left + GroupInset, SlideMotionTop, SensitivityGroup.right - GroupInset,
         SlideMotionTop + CheckHeight}));
    controller_order.push_back(
        add(WC_STATICW, L"Button Prompts", SS_LEFT | SS_CENTERIMAGE, IdPadPromptsLabel,
            {LabelLeft, PadPromptsTop, LabelLeft + LabelWidth, PadPromptsTop + ComboHeight}));
    controller_order.push_back(
        add(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, IdPadPrompts,
            {ComboLeft, PadPromptsTop, ComboLeft + ComboWidth, PadPromptsTop + ComboListHeight}));
    controller_order.push_back(add(WC_BUTTONW, L"Button Bindings...", BS_PUSHBUTTON | WS_TABSTOP,
                                   IdPadBindings, PadBindingsButton));
    controller_order.push_back(add(WC_BUTTONW, L"Test Controller Input...",
                                   BS_PUSHBUTTON | WS_TABSTOP, IdPadTest, PadTestButton));
    KeepTabOrder(controller_order);
}

void BuildMouse(Dialog& dialog, POINT page_origin) {
    const HWND mouse_page = dialog.pages[MousePage];
    const auto add_mouse = [&](const wchar_t* type, const wchar_t* text, DWORD style, int id,
                               const RECT& area) {
        return MakeControl(dialog, mouse_page, page_origin, type, text, style, id, area.left,
                           area.top, area.right - area.left, area.bottom - area.top);
    };
    std::vector<HWND> mouse_order;
    for (const Camera& camera : Cameras) {
        mouse_order.push_back(
            add_mouse(WC_BUTTONW, camera.text, BS_GROUPBOX, camera.group, camera.area));
        const int left = camera.area.left + GroupInset;
        const int right = camera.area.right - GroupInset;
        for (const Speed& speed : camera.speeds) {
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
        }
    }
    // In line with the camera groups' sliders above it.
    const int dpi_left = LabelLeft + GroupInset;
    const int dpi_right = ContentRight - GroupInset;
    mouse_order.push_back(
        add_mouse(WC_STATICW, L"Mouse DPI", SS_LEFT, IdMouseDpiLabel,
                  {dpi_left, MouseDpiTop, dpi_right - SliderValueWidth, MouseDpiTop + InfoHeight}));
    mouse_order.push_back(add_mouse(
        WC_STATICW, L"", SS_RIGHT, IdMouseDpiValue,
        {dpi_right - SliderValueWidth, MouseDpiTop, dpi_right, MouseDpiTop + InfoHeight}));
    const int dpi_bar_top = MouseDpiTop + SliderTop;
    const HWND dpi_bar =
        add_mouse(TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_NOTICKS | WS_TABSTOP, IdMouseDpi,
                  {dpi_left - SliderOverhang, dpi_bar_top, dpi_right + SliderOverhang,
                   dpi_bar_top + SliderHeight});
    SendMessageW(dpi_bar, TBM_SETRANGE, FALSE, MAKELPARAM(MinMouseDpi, MaxMouseDpi));
    SendMessageW(dpi_bar, TBM_SETPAGESIZE, 0, 25);
    mouse_order.push_back(dpi_bar);
    mouse_order.push_back(
        add_mouse(WC_STATICW, L"Button Prompts", SS_LEFT | SS_CENTERIMAGE, IdPromptsLabel,
                  {LabelLeft, PromptsTop, LabelLeft + LabelWidth, PromptsTop + ComboHeight}));
    mouse_order.push_back(
        add_mouse(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, IdPrompts,
                  {ComboLeft, PromptsTop, ComboLeft + ComboWidth, PromptsTop + ComboListHeight}));
    for (const int combo : {IdPrompts, IdPadPrompts}) {
        for (const auto& [name, prompts] : PromptChoices) {
            if (prompts != KeyboardPrompts || PromptPacks::IsBuiltIn(prompts)) {
                AddText(Item(dialog, combo), name);
            }
        }
    }
    mouse_order.push_back(
        add_mouse(WC_STATICW,
                  L"The mouse turns the camera. Automatic follows the controller of player 1, "
                  L"or the keyboard when none is connected.",
                  SS_LEFT, IdMouseNote,
                  {LabelLeft, MouseNoteTop, ContentRight, MouseNoteTop + 3 * InfoHeight}));
    mouse_order.push_back(add_mouse(
        WC_BUTTONW, L"Touchscreen to Touch Pad Swipes", BS_AUTOCHECKBOX | WS_TABSTOP, IdTouchSwipe,
        {LabelLeft, TouchSwipeTop, ContentRight, TouchSwipeTop + CheckHeight}));
    mouse_order.push_back(add_mouse(
        WC_STATICW,
        L"Turns off mouse camera control. Touches and left-button drags become touch pad swipes, "
        L"and the cursor stays free.",
        SS_LEFT, IdTouchSwipeNote,
        {LabelLeft, TouchSwipeNoteTop, ContentRight, TouchSwipeNoteTop + 2 * InfoHeight}));
    mouse_order.push_back(add_mouse(WC_BUTTONW, L"Key Bindings...", BS_PUSHBUTTON | WS_TABSTOP,
                                    IdKeyBindings, KeyBindingsButton));
    KeepTabOrder(mouse_order);
}

void BuildOnline(Dialog& dialog, POINT page_origin) {
    const HWND online_page = dialog.pages[OnlinePage];
    const Phrase sign_up{L"Sign up for shadNet: <a href=\"{0}\">{0}</a>",
                         {Wide(GamePatches::ShadNetSignUp)}};
    KeepTabOrder({
        MakeControl(dialog, online_page, page_origin, WC_LINK, sign_up, WS_TABSTOP, IdSignUp,
                    LabelLeft, FullscreenTop, ContentRight - LabelLeft, CheckHeight),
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
        MakeControl(dialog, online_page, page_origin, WC_BUTTONW, L"More Settings",
                    BS_PUSHBUTTON | WS_TABSTOP, IdMoreSettings, MoreSettingsButton.left,
                    MoreSettingsButton.top, MoreSettingsButton.right - MoreSettingsButton.left,
                    MoreSettingsButton.bottom - MoreSettingsButton.top),
        MakeControl(dialog, online_page, page_origin, WC_BUTTONW, L"SOCKS5 Proxy", BS_GROUPBOX,
                    IdProxyGroup, ProxyGroup.left, ProxyGroup.top,
                    ProxyGroup.right - ProxyGroup.left, ProxyGroup.bottom - ProxyGroup.top),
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
    std::vector<HWND> proxy_order;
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
}

void BuildTrophies(Dialog& dialog, POINT page_origin) {
    const Phrase trophies{L"Sign in to <a href=\"{0}\">shadNet Trophies</a> to view your trophies.",
                          {Wide(GamePatches::ShadNetTrophies)}};
    MakeControl(dialog, dialog.pages[TrophiesPage], page_origin, WC_LINK, trophies, WS_TABSTOP,
                IdTrophies, LabelLeft, FullscreenTop, ContentRight - LabelLeft, CheckHeight);
    MakeControl(dialog, dialog.pages[TrophiesPage], page_origin, WC_BUTTONW, TrophyPopups.text,
                BS_AUTOCHECKBOX | WS_TABSTOP, TrophyPopups.id, LabelLeft, TrophyPopupsTop,
                CheckWidth, CheckHeight);
    MakeControl(dialog, dialog.pages[TrophiesPage], page_origin, WC_BUTTONW, L"View Trophies...",
                BS_PUSHBUTTON | WS_TABSTOP, IdTrophyViewer, TrophyViewerButton.left,
                TrophyViewerButton.top, TrophyViewerButton.right - TrophyViewerButton.left,
                TrophyViewerButton.bottom - TrophyViewerButton.top);
    MakeControl(dialog, dialog.pages[TrophiesPage], page_origin, WC_STATICW, L"Trophy List in Game",
                SS_LEFT, IdTrophyList, LabelLeft, TrophyListTop, ContentRight - LabelLeft,
                CheckHeight);
    struct TrophyRow {
        const wchar_t* label;
        const wchar_t* change;
        const wchar_t* clear;
        int id;
        int top;
    };
    // Each row's controls take the ids from its label's: label, inputs, Change, Clear.
    for (const TrophyRow& row :
         {TrophyRow{L"Keyboard", L"Change Key...", L"Clear Key", IdTrophyKeysLabel, TrophyKeysTop},
          TrophyRow{L"Controller", L"Change Button...", L"Clear Button", IdTrophyButtonsLabel,
                    TrophyButtonsTop}}) {
        MakeControl(dialog, dialog.pages[TrophiesPage], page_origin, WC_STATICW, row.label,
                    SS_LEFT | SS_CENTERIMAGE, row.id, LabelLeft, row.top, LabelWidth, ComboHeight);
        MakeControl(dialog, dialog.pages[TrophiesPage], page_origin, WC_STATICW, L"",
                    SS_CENTER | SS_CENTERIMAGE | SS_SUNKEN, row.id + 1, ComboLeft, row.top,
                    TrophyInputsWidth, ComboHeight);
        MakeControl(dialog, dialog.pages[TrophiesPage], page_origin, WC_BUTTONW, row.change,
                    BS_PUSHBUTTON | WS_TABSTOP, row.id + 2, TrophyChangeLeft, row.top,
                    TrophyChangeWidth, ComboHeight);
        MakeControl(dialog, dialog.pages[TrophiesPage], page_origin, WC_BUTTONW, row.clear,
                    BS_PUSHBUTTON | WS_TABSTOP, row.id + 3, TrophyClearLeft, row.top,
                    TrophyClearWidth, ComboHeight);
    }
}

void BuildExtras(Dialog& dialog, POINT page_origin) {
    const HWND screenshot_group = MakeControl(
        dialog, dialog.pages[ExtrasPage], page_origin, WC_BUTTONW, L"Screenshots", BS_GROUPBOX,
        IdScreenshotGroup, ScreenshotGroup.left, ScreenshotGroup.top,
        ScreenshotGroup.right - ScreenshotGroup.left, ScreenshotGroup.bottom - ScreenshotGroup.top);
    const HWND screenshot_popup =
        MakeControl(dialog, dialog.pages[ExtrasPage], page_origin, WC_BUTTONW, ScreenshotPopup.text,
                    BS_AUTOCHECKBOX | WS_TABSTOP, ScreenshotPopup.id,
                    ScreenshotGroup.left + GroupInset, ScreenshotPopupTop,
                    ScreenshotGroup.right - ScreenshotGroup.left - 2 * GroupInset, CheckHeight);
    const HWND list =
        MakeControl(dialog, dialog.pages[ExtrasPage], page_origin, WC_LISTVIEWW, L"",
                    WS_BORDER | WS_TABSTOP | LVS_REPORT | LVS_NOCOLUMNHEADER | LVS_SINGLESEL,
                    IdExtras, ExtrasList.left, ExtrasList.top, ExtrasList.right - ExtrasList.left,
                    ExtrasList.bottom - ExtrasList.top);
    KeepTabOrder({screenshot_group, screenshot_popup, list});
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
}

void BuildPaths(Dialog& dialog, POINT page_origin) {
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
        MakeControl(dialog, paths_page, page_origin, WC_BUTTONW,
                    L"Import Trophies from shadPS4 or GR2fork", BS_PUSHBUTTON | WS_TABSTOP,
                    IdImportTrophies, ImportTrophiesButton.left, ImportTrophiesButton.top,
                    ImportTrophiesButton.right - ImportTrophiesButton.left,
                    ImportTrophiesButton.bottom - ImportTrophiesButton.top),
        MakeControl(dialog, paths_page, page_origin, WC_BUTTONW, L"Game Files", BS_GROUPBOX,
                    IdVerifyGroup, VerifyGroup.left, VerifyGroup.top,
                    VerifyGroup.right - VerifyGroup.left, VerifyGroup.bottom - VerifyGroup.top),
        MakeControl(dialog, paths_page, page_origin, WC_BUTTONW, L"Verify Game Files",
                    BS_PUSHBUTTON | WS_TABSTOP, IdVerify, VerifyButton.left, VerifyButton.top,
                    VerifyButton.right - VerifyButton.left, VerifyButton.bottom - VerifyButton.top),
    });
    const bool loose_files = GameCheck::LooseFiles();
    MakeControl(dialog, paths_page, page_origin, WC_STATICW,
                loose_files ? L"A dump of loose files is not compared."
                            : L"Reads the game's five archives in full and compares them with a "
                              L"good dump. This takes a few minutes.",
                SS_LEFT, IdVerifyNote, VerifyNoteLeft, VerifyNoteTop,
                paths_left + paths_width - VerifyNoteLeft, 2 * InfoHeight);
    for (int row = 0; row < VerifyRows; ++row) {
        MakeControl(dialog, paths_page, page_origin, WC_STATICW, L"",
                    SS_LEFTNOWORDWRAP | SS_NOPREFIX, IdVerifyRow + row, paths_left,
                    VerifyRowTop + row * VerifyRowHeight, paths_width, VerifyRowHeight);
    }
    SetWindowTextW(Item(dialog, IdPortablePath),
                   (Common::FS::GetExecutableDirectory() / Common::FS::PORTABLE_DIR).c_str());
    SetWindowTextW(Item(dialog, IdGlobalPath), Common::FS::GetGlobalUserFolder().c_str());
    ShowPaths(dialog, PortSettings.GetGameDirectory(),
              Common::FS::GetUserFolderMode() == Common::FS::UserFolderMode::Global);
}

void FillLists(Dialog& dialog) {
    dialog.monitors = ListMonitors();
    for (const Monitor& monitor : dialog.monitors) {
        AddText(Item(dialog, IdMonitor), monitor.label);
    }
    AddTexts(Item(dialog, IdVSync), VSyncNames);
    AddTexts(Item(dialog, IdHdr), SwitchChoices);
    AddTexts(Item(dialog, IdCrashCatcher), SwitchChoices);
    for (const GamePatches::FrameRate& rate : GamePatches::FrameRates) {
        AddText(Item(dialog, IdFrameRate), std::to_wstring(rate.fps) + L" FPS");
    }
    for (const GamePatches::Aspect& aspect : GamePatches::Aspects) {
        AddText(Item(dialog, IdAspect), Wide(aspect.name));
    }
    AddTexts(Item(dialog, IdUpscaler), UpscalerChoices);
    AddTexts(Item(dialog, IdFrameGeneration), FrameGenerationChoices);
    AddTexts(Item(dialog, IdLowLatency), LowLatencyChoices);
    AddText(Item(dialog, IdMenuStyle), L"Original");
    AddText(Item(dialog, IdMenuStyle), L"Remastered");
    for (const std::string_view name : AudioDevices::Backends) {
        AddText(Item(dialog, IdAudioBackend), Wide(name));
    }
    // Each language is named in itself, whatever the language in use.
    for (const int language : Language::Listed()) {
        AddText(Item(dialog, IdLanguage), Phrase{L"{0}", {Language::WideName(language)}});
    }
}

void ShowSaved(Dialog& dialog) {
    ShowLanguage(dialog, Language::Current());
    Show(dialog, dialog.values.display);
    ShowGame(dialog, dialog.values.game);
    const u32 audio_backend = AudioDevices::Backend();
    ShowAudioBackend(dialog, audio_backend, AudioDevices::Get(audio_backend));
    SetSlider(dialog, IdVolume, PortSettings.GetVolumeSlider());
    ShowGraphics(dialog, dialog.values);
    ShowController(dialog);
    ShowTrophyList(dialog);
    ShowOnline(dialog);
    ShowProxy(dialog, dialog.values.proxy);
}

void Build(HWND window, Dialog& dialog) {
    g_texts.clear();
    g_items.clear();
    SetText(window, L"Gravity Rush Remastered - Setup");
    dialog.dpi = GetDpiForWindow(window);
    dialog.frame_dpi = dialog.dpi;
    // Its places and fonts are for this DPI, so another monitor's does not resize it.
    SetDialogDpiChangeBehavior(window, DDC_DISABLE_ALL, DDC_DISABLE_ALL);
    dialog.font =
        CreateFontW(-MulDiv(8, static_cast<int>(dialog.dpi), 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE,
                    FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                    DEFAULT_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Tahoma");
    RECT frame{0, 0, Scaled(dialog, ClientWidth), Scaled(dialog, ClientHeight)};
    AdjustWindowRectExForDpi(&frame, static_cast<DWORD>(GetWindowLongW(window, GWL_STYLE)), FALSE,
                             static_cast<DWORD>(GetWindowLongW(window, GWL_EXSTYLE)), dialog.dpi);
    const int width = frame.right - frame.left;
    const int height = frame.bottom - frame.top;
    // Known before the move, since a monitor with another DPI changes them at once.
    dialog.built = {width, height};
    dialog.tallest = height;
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
            WS_CHILD | (i == DisplayPage ? WS_VISIBLE : 0) |
                (i == DisplayPage || i == GraphicsPage || i == ControllerPage || i == MousePage
                     ? WS_VSCROLL
                     : 0),
            page_area.left, page_area.top, page_area.right - page_area.left,
            page_area.bottom - page_area.top, tab, nullptr, instance, nullptr);
    }
    dialog.page_height = page_area.bottom - page_area.top;
    const POINT page_origin{Scaled(dialog, TabArea.left) + page_area.left,
                            Scaled(dialog, TabArea.top) + page_area.top};

    // Sets the page's scroll bar to scroll it down to bottom, and has its controls scroll it.
    const auto set_scroll = [&](HWND page, int bottom) {
        RECT area{};
        GetClientRect(page, &area);
        SCROLLINFO scroll{sizeof(scroll), SIF_RANGE | SIF_PAGE};
        scroll.nMax = Scaled(dialog, bottom) - page_origin.y - 1;
        scroll.nPage = static_cast<UINT>(area.bottom);
        SetScrollInfo(page, SB_VERT, &scroll, FALSE);
        dialog.tallest = std::max(dialog.tallest, static_cast<int>(dialog.built.cy) + scroll.nMax +
                                                      1 - static_cast<int>(area.bottom));
        for (HWND control = GetWindow(page, GW_CHILD); control != nullptr;
             control = GetWindow(control, GW_HWNDNEXT)) {
            SetWindowSubclass(control, &WheelToPage, 0, 0);
        }
    };
    BuildDisplay(dialog, page_origin);
    set_scroll(dialog.pages[DisplayPage], DisplayPageBottom);
    BuildGraphics(dialog, page_origin);
    set_scroll(dialog.pages[GraphicsPage], GraphicsPageBottom);
    BuildController(dialog, page_origin);
    set_scroll(dialog.pages[ControllerPage], ControllerPageBottom);
    BuildMouse(dialog, page_origin);
    set_scroll(dialog.pages[MousePage], MousePageBottom);
    BuildOnline(dialog, page_origin);
    BuildTrophies(dialog, page_origin);
    BuildExtras(dialog, page_origin);
    BuildPaths(dialog, page_origin);

    KeepTabOrder({
        tab,
        MakeButton(dialog, window, L"Set To Default", BS_PUSHBUTTON, IdDefaults, DefaultsButton),
        MakeButton(dialog, window, L"Ok", BS_DEFPUSHBUTTON, IDOK, OkButton),
        MakeButton(dialog, window, L"Cancel", BS_PUSHBUTTON, IDCANCEL, CancelButton),
    });
    FillLists(dialog);
    ShowSaved(dialog);
    SendMessageW(window, DM_SETDEFID, IDOK, 0);
    SetFocus(GetDlgItem(window, IDOK));
}

void SetDefaults(Dialog& dialog) {
    // The levels' sliders keep a value from the file that they already stand nearest to.
    dialog.values.display.hdr_peak_nits = Settings::Display{}.hdr_peak_nits;
    dialog.values.display.hdr_paper_white_nits = Settings::Display{}.hdr_paper_white_nits;
    // So do the lists of what the GPU may not run.
    dialog.values.graphics = {};
    Show(dialog, Settings::Display{});
    ShowGame(dialog, Settings::Game{});
    ShowAudioBackend(dialog, AudioSettings{}.audio_backend.value, {});
    SetSlider(dialog, IdVolume, GeneralSettings{}.volume_slider.value);
    ShowGraphics(dialog, Settings::Values{});
    for (const Toggle& toggle : Toggles) {
        Check(dialog, toggle.id, toggle.fallback);
    }
    SetSlider(dialog, IdGyroDeadzone, InputSettings{}.gyro_deadzone.value);
    SetSlider(dialog, IdMouseDpi, InputSettings{}.mouse_dpi.value);
    EachSpeed([&](const Speed& speed) { SetSlider(dialog, speed.bar, 100 / speed.step); });
    ShowDeadzones(dialog, DefaultDeadzones());
    Check(dialog, IdTouchSwipe, false);
    dialog.paddles = {};
    dialog.key_bindings = DefaultKeyBindings();
    dialog.pad_bindings = Input::PadBindings::Defaults();
    dialog.hotkeys = DefaultHotkeys();
    dialog.trophy_buttons = Compact(Input::TrophyListButtonsDefault);
    ShowTrophyList(dialog);
    ShowLanguage(dialog, GeneralSettings{}.console_language.value);
    // Another user folder holds other saves, so its mode is no setting to reset.
    ShowPaths(dialog, {}, Checked(dialog, IdGlobalFolder));
}

void ChooseGameFolder(HWND window, const Dialog& dialog) {
    const std::optional<std::filesystem::path> folder = PickFolder(
        window, Language::Text(L"Choose the folder that holds your game and its update"));
    if (!folder) {
        return;
    }
    if (!GameCheck::HoldsGame(*folder)) {
        Tell(window, Phrase{L"No game or update was found in\n{0}", {folder->wstring()}},
             L"Game Folder", MB_OK | MB_ICONWARNING);
        return;
    }
    SetWindowTextW(Item(dialog, IdGameFolder), folder->c_str());
    EnableVerify(dialog);
}

// Ok saves everything the dialog shows.
void Save(HWND window, Dialog& dialog) {
    dialog.values = ReadGraphics(dialog);
    dialog.values.display = Read(dialog);
    dialog.values.proxy = ReadProxy(dialog);
    Settings::Set(dialog.values);
    // The game starts in the language the launcher shows; SaveController saves it, the
    // audio backend and devices and the volume.
    PortSettings.SetConsoleLanguage(Language::Current());
    PortSettings.SetVolumeSlider(SliderAt(dialog, IdVolume));
    const u32 audio_backend = static_cast<u32>(Selected(Item(dialog, IdAudioBackend)));
    PortSettings.SetAudioBackend(audio_backend);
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
}

void Command(HWND window, Dialog& dialog, int id, int code) {
    if (code == CBN_SELCHANGE && (id == IdAspect || id == IdRenderSize ||
                                  std::ranges::contains(GraphicsRows, id, &GraphicsRow::combo))) {
        if (id == IdAspect) {
            FillRenderSizes(dialog, Selected(Item(dialog, IdRenderSize)));
        } else if (id == IdRenderSize) {
            ShowUpscaleSizes(dialog);
        }
        ShowPreset(dialog);
        return;
    }
    if (code == CBN_SELCHANGE && std::ranges::contains(GpuLists, id)) {
        TakeGpuChoice(dialog, id);
        return;
    }
    if (code == BN_CLICKED && std::ranges::contains(GraphicsSwitches, id, &GraphicsSwitch::id)) {
        ShowPreset(dialog);
        return;
    }
    switch (id) {
    case IdFullscreen:
    case IdExclusive:
        if (code == BN_CLICKED) {
            UpdateEnabled(dialog);
        }
        break;
    case IdHdr:
        if (code == CBN_SELCHANGE) {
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
            SetDefaults(dialog);
        }
        break;
    case IdGameFolderBrowse:
        if (code == BN_CLICKED) {
            ChooseGameFolder(window, dialog);
        }
        break;
    case IdMoreSettings:
        if (code == BN_CLICKED) {
            ShowMoreSettings(dialog, !dialog.more_open);
        }
        break;
    case IdPrompts:
    case IdPadPrompts:
        // Both tabs show the one setting.
        if (code == CBN_SELCHANGE) {
            Select(Item(dialog, id == IdPrompts ? IdPadPrompts : IdPrompts),
                   Selected(Item(dialog, id)));
            ShowTrophyList(dialog);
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
    case IdImportTrophies:
        if (code == BN_CLICKED) {
            ImportTrophies(window);
        }
        break;
    case IdVerify:
        if (code == BN_CLICKED) {
            VerifyGameFiles(window, dialog);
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
            TestPad(window, listed ? dialog.pads[pad].guid : std::string{}, PromptsChoice(dialog),
                    static_cast<u32>(Selected(Item(dialog, IdAudioBackend))),
                    dialog.audio_devices[Selected(Item(dialog, IdPadSpeakerDevice))]);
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
            if (auto edited =
                    EditPadBindings(window, buttons, dialog.paddles, PadNamesLayout(dialog))) {
                dialog.pad_bindings = std::move(edited);
            }
        }
        break;
    case IdTrophyKeysChange:
    case IdTrophyButtonsChange:
        if (code == BN_CLICKED) {
            ChangeTrophyInputs(window, dialog, id == IdTrophyButtonsChange);
        }
        break;
    case IdTrophyKeysClear:
    case IdTrophyButtonsClear:
        if (code == BN_CLICKED) {
            (id == IdTrophyButtonsClear ? dialog.trophy_buttons
                                        : dialog.hotkeys[Input::TrophyListHotkey])
                .clear();
            ShowTrophyList(dialog);
        }
        break;
    case IDOK:
        Save(window, dialog);
        EndDialog(window, IDOK);
        break;
    case IDCANCEL:
        Language::Use(PortSettings.GetConsoleLanguage());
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

// Stretches the tab control and its pages to the window's height, with the buttons below them.
void Fit(HWND window, const Dialog& dialog) {
    RECT client{};
    GetClientRect(window, &client);
    const int extra = std::max(0, static_cast<int>(client.bottom) - Scaled(dialog, ClientHeight));
    constexpr UINT Keep = SWP_NOZORDER | SWP_NOACTIVATE;
    SetWindowPos(dialog.tab, nullptr, 0, 0, Scaled(dialog, TabArea.right - TabArea.left),
                 Scaled(dialog, TabArea.bottom - TabArea.top) + extra, SWP_NOMOVE | Keep);
    const int page_height = dialog.page_height + extra;
    for (const HWND page : dialog.pages) {
        SCROLLINFO scroll{sizeof(scroll), SIF_ALL};
        if (GetScrollInfo(page, SB_VERT, &scroll)) {
            const int last = std::max(0, scroll.nMax + 1 - page_height);
            ScrollPage(page, std::min(scroll.nPos, last) - scroll.nPos);
            scroll.fMask = SIF_PAGE;
            scroll.nPage = static_cast<UINT>(page_height);
            SetScrollInfo(page, SB_VERT, &scroll, TRUE);
        }
        RECT area{};
        GetWindowRect(page, &area);
        SetWindowPos(page, nullptr, 0, 0, area.right - area.left, page_height, SWP_NOMOVE | Keep);
    }
    const std::array<std::pair<int, RECT>, 3> buttons{
        {{IdDefaults, DefaultsButton}, {IDOK, OkButton}, {IDCANCEL, CancelButton}}};
    for (const auto& [id, area] : buttons) {
        SetWindowPos(GetDlgItem(window, id), nullptr, Scaled(dialog, area.left),
                     Scaled(dialog, area.top) + extra, 0, 0, SWP_NOSIZE | Keep);
    }
    InvalidateRect(window, nullptr, TRUE);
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
    case WM_GETMINMAXINFO:
        if (dialog->built.cx != 0) {
            auto* const limits = reinterpret_cast<MINMAXINFO*>(lparam);
            limits->ptMinTrackSize = {dialog->built.cx, dialog->built.cy};
            limits->ptMaxTrackSize = {dialog->built.cx, dialog->tallest};
        }
        return TRUE;
    case WM_DPICHANGED: {
        // What the window shows keeps its size; the title bar takes the new monitor's.
        const auto frame = [&](UINT dpi) {
            RECT rect{};
            AdjustWindowRectExForDpi(&rect, static_cast<DWORD>(GetWindowLongW(window, GWL_STYLE)),
                                     FALSE, static_cast<DWORD>(GetWindowLongW(window, GWL_EXSTYLE)),
                                     dpi);
            return SIZE{rect.right - rect.left, rect.bottom - rect.top};
        };
        const SIZE before = frame(dialog->frame_dpi);
        dialog->frame_dpi = HIWORD(wparam);
        const SIZE after = frame(dialog->frame_dpi);
        const LONG wider = after.cx - before.cx;
        const LONG taller = after.cy - before.cy;
        dialog->built.cx += wider;
        dialog->built.cy += taller;
        dialog->tallest += taller;
        RECT area{};
        GetWindowRect(window, &area);
        SetWindowPos(window, nullptr, 0, 0, area.right - area.left + wider,
                     area.bottom - area.top + taller, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        return TRUE;
    }
    case WM_SIZE:
        // Build sizes the window before it makes the pages.
        if (dialog->page_height != 0) {
            Fit(window, *dialog);
        }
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
            if (shown == ControllerPage || shown == MousePage) {
                ShowAutomaticPrompts(*dialog);
            }
            if (shown == TrophiesPage) {
                ShowTrophyList(*dialog);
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
    // A page that shows all of itself has nowhere to scroll.
    const int last = std::max(scroll.nMin, scroll.nMax + 1 - static_cast<int>(scroll.nPage));
    const int position = std::clamp(scroll.nPos + distance, scroll.nMin, last);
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
    // Asked before the dialog, which lists what the GPU runs: a driver's throw through one of vk's
    // noexcept calls reaches no catch, and would end the launcher without a word.
    static constexpr const char* ListingGpus = "listing the GPUs";
    StartError::Run(
        [] {
            DetectedGpu();
            return true;
        },
        ListingGpus);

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
    dialog_template.header.style =
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | DS_MODALFRAME;
    wcscpy_s(dialog_template.title, L"Gravity Rush Remastered - Setup");

    Dialog dialog;
    dialog.art = &art;
    dialog.values = Settings::Get();
    for (GamePatches::Extra& extra : GamePatches::Extras()) {
        const auto own = std::ranges::find(ExtraSwitches, Wide(extra.name), &ExtraSwitch::text);
        if (own != ExtraSwitches.end()) {
            dialog.extra_switches.emplace_back(own->id, std::move(extra));
        } else {
            dialog.extras.push_back(std::move(extra));
        }
    }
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
