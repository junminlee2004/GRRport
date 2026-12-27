// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>
#include <QAbstractItemView>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QEvent>
#include <QFileDialog>
#include <QFocusEvent>
#include <QFrame>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPalette>
#include <QProgressDialog>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QScrollArea>
#include <QScrollBar>
#include <QSlider>
#include <QStandardItemModel>
#include <QTabBar>
#include <QTimer>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_init.h>

#include "common/gravity_rush.h"
#include "common/path_util.h"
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
#include "graphics/grrport/settings.h"
#include "input/input_handler.h"
#include "input/pad_bindings.h"
#include "input/selected_pad.h"
#include "launcher/audio_devices.h"
#include "launcher/input_config.h"
#include "launcher/qt/art.h"
#include "launcher/qt/displays.h"
#include "launcher/qt/key_bindings.h"
#include "launcher/qt/pad_test_dialog.h"
#include "launcher/qt/setup_dialog.h"
#include "launcher/qt/style.h"
#include "launcher/qt/text.h"
#include "launcher/qt/trophy_viewer.h"
#include "launcher/qt/video_card.h"
#include "launcher/save_import.h"
#include "launcher/setup_layout.h"

namespace GrrPort::Launcher {

namespace {

// Pixels at 96 DPI in the dialog's client area, as in the Windows launcher, but with each page's
// controls PageDrop lower and the window as much taller.
constexpr int PageDrop = 8;
constexpr int ClientHeight = 461 + PageDrop;
constexpr Area TabArea{9, 59, 595, 434 + PageDrop};
// The rows a combo box's list shows, as the Windows launcher's 240 pixel lists do.
constexpr int ComboListRows = 14;
// A row of the list of extras, as high as the Windows launcher's.
constexpr int ExtraHeight = 17;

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

// A tab bar draws a single ampersand as an underline.
constexpr std::array<std::string_view, PageCount> PageNames{
    "Display", "Graphics", "Controller",       "Mouse && Keyboard",
    "Online",  "Trophies", "Cheats && Extras", "Paths"};

struct Toggle {
    std::string_view text;
    bool (PortSettingsImpl::*get)() const;
    void (PortSettingsImpl::*set)(bool, bool);
    bool fallback;
};

// The controller check boxes, the settings they show and those settings' defaults.
constexpr std::array Toggles{
    Toggle{"Enable Motion Controls", &PortSettingsImpl::IsMotionControlsEnabled,
           &PortSettingsImpl::SetMotionControlsEnabled, true},
    Toggle{"Swap Gyro Yaw/Roll (Handheld)", &PortSettingsImpl::IsGyroSwapYawRoll,
           &PortSettingsImpl::SetGyroSwapYawRoll, false},
    Toggle{"Invert Gyro Yaw", &PortSettingsImpl::IsGyroInvertYaw,
           &PortSettingsImpl::SetGyroInvertYaw, false},
    Toggle{"Invert Gyro Pitch", &PortSettingsImpl::IsGyroInvertX, &PortSettingsImpl::SetGyroInvertX,
           false},
    Toggle{"Invert Gyro Roll", &PortSettingsImpl::IsGyroInvertRoll,
           &PortSettingsImpl::SetGyroInvertRoll, false},
    Toggle{"Enable Vibration", &PortSettingsImpl::IsVibrationEnabled,
           &PortSettingsImpl::SetVibrationEnabled, true},
    Toggle{"Enable Background Controller Input", &PortSettingsImpl::IsBackgroundControllerInput,
           &PortSettingsImpl::SetBackgroundControllerInput, false},
};
// The toggles a handheld preset checks.
constexpr size_t GyroSwapToggle = 1;
constexpr size_t GyroYawToggle = 2;

struct Slider {
    std::string_view text;
    int fallback;
    int top;
    int high = DeadzoneHigh;
    int low = DeadzoneLow;
};

// A stick or a trigger.
struct Stick {
    std::string_view text;
    Area area;
    std::array<Slider, 2> sliders;
};

// The axes of AxisNames in their order, with their labels and the defaults of the input config the
// game writes. A trigger keeps its maximum above its minimum: moving one past the other moves the
// other with it.
constexpr std::array Sticks{
    Stick{"Left Stick Deadzone",
          LeftStickGroup,
          {Slider{"Min Deadzone (def:25 max:127)", 25, StickMinTop},
           Slider{"Max Deadzone (def:127 max:127)", 127, StickMaxTop}}},
    Stick{"Right Stick Deadzone",
          RightStickGroup,
          {Slider{"Min Deadzone (def:15 max:127)", 15, StickMinTop},
           Slider{"Max Deadzone (def:127 max:127)", 127, StickMaxTop}}},
    Stick{"Left Trigger Deadzone",
          LeftTriggerGroup,
          {Slider{"Min Deadzone (def:1 max:126)", 1, TriggerMinTop, DeadzoneHigh - 1},
           Slider{"Max Deadzone (def:127 max:127)", 127, TriggerMaxTop, DeadzoneHigh,
                  DeadzoneLow + 1}}},
    Stick{"Right Trigger Deadzone",
          RightTriggerGroup,
          {Slider{"Min Deadzone (def:1 max:126)", 1, TriggerMinTop, DeadzoneHigh - 1},
           Slider{"Max Deadzone (def:127 max:127)", 127, TriggerMaxTop, DeadzoneHigh,
                  DeadzoneLow + 1}}},
};
static_assert(Sticks.size() == AxisNames.size());
// The first trigger's place in Sticks.
constexpr size_t FirstTrigger = 2;

// Settings::Game::button_prompts and its choices, which two tabs show.
constexpr std::string_view KeyboardPrompts = "keyboard";
constexpr std::array<std::pair<std::string_view, std::string_view>, 7> PromptChoices{{
    {"Automatic", "auto"},
    {"PlayStation", "playstation"},
    {"Xbox", "xbox"},
    {"Nintendo Switch", "switch"},
    {"Steam Deck", "steamdeck"},
    {"Steam Controller", "steamcontroller"},
    {"Keyboard and Mouse",
     KeyboardPrompts}, // Listed when the program holds its pack, so it stays last.
}};

struct Speed {
    std::string_view text;
    /// The group box it is in.
    Area area;
    int top;
    int (PortSettingsImpl::*get)() const;
    void (PortSettingsImpl::*set)(const int&, bool);
    int low = MinMouseSpeed;
    int high = MaxMouseSpeed;
    // The percent of a slider's place.
    int step = 1;
};

// The mouse's speeds on the Mouse && Keyboard tab, then the Controller tab's, which scale the stick
// and the mouse and show the game's own speed as 50.
constexpr std::array Speeds{
    Speed{"Horizontal Sensitivity", FootGroup, HorizontalTop,
          &PortSettingsImpl::GetMouseFootHorizontal, &PortSettingsImpl::SetMouseFootHorizontal},
    Speed{"Vertical Sensitivity", FootGroup, VerticalTop, &PortSettingsImpl::GetMouseFootVertical,
          &PortSettingsImpl::SetMouseFootVertical},
    Speed{"Horizontal Sensitivity", ShiftGroup, HorizontalTop,
          &PortSettingsImpl::GetMouseShiftHorizontal, &PortSettingsImpl::SetMouseShiftHorizontal},
    Speed{"Vertical Sensitivity", ShiftGroup, VerticalTop, &PortSettingsImpl::GetMouseShiftVertical,
          &PortSettingsImpl::SetMouseShiftVertical},
    Speed{"Special Attack Camera Sensitivity", SensitivityGroup, AttackCameraTop,
          &PortSettingsImpl::GetSpecialAttackCameraSensitivity,
          &PortSettingsImpl::SetSpecialAttackCameraSensitivity, 0, MaxCameraSpeed / 2, 2},
    Speed{"Gravity Slide Camera Sensitivity", SensitivityGroup, SlideCameraTop,
          &PortSettingsImpl::GetSlideCameraSensitivity,
          &PortSettingsImpl::SetSlideCameraSensitivity, 0, MaxCameraSpeed / 2, 2},
};
// The first of the Controller tab's.
constexpr size_t FirstSpecialSpeed = 4;

struct Pad {
    std::string name;
    std::string guid;
};

constexpr int MaxVolume = 500; // The volume hotkeys' limit.

// In the order of Settings::VSync.
constexpr std::array<std::string_view, 3> VSyncNames{"Off", "Double Buffered", "Triple Buffered"};

// In the order of Settings::Upscaler, UpscaleQuality, FrameGeneration and LowLatency.
constexpr std::array<std::string_view, 7> UpscalerChoices{"Off",  "FSR 3.1", "FSR 4", "DLSS",
                                                          "XeSS", "SGSR 2",  "FSR 1"};
constexpr std::array<std::string_view, 5> UpscaleQualityChoices{"Native AA", "Quality", "Balanced",
                                                                "Performance", "Ultra Performance"};
constexpr std::array<std::string_view, 3> FrameGenerationChoices{"Off", "FSR 3.1.4", "FSR 3.1.6"};
constexpr std::array<std::string_view, 4> LowLatencyChoices{"Off", "NVIDIA Reflex",
                                                            "AMD Anti-Lag 2", "Universal"};

// In the order of Settings::Quality.
constexpr std::array<std::string_view, 7> QualityChoices{"Max", "High",   "PS4 Original", "Medium",
                                                         "Low", "Lowest", "Off"};
// In the order of Settings::OcclusionQualities.
constexpr std::array<std::string_view, 3> OcclusionChoices{"PS4 Original", "Half Resolution",
                                                           "Off"};
// In the order of Settings::PedestrianDensities.
constexpr std::array<std::string_view, 3> PedestrianChoices{"PS4 Original", "Low", "Lowest"};
constexpr std::array<std::string_view, 2> SwitchChoices{"On", "Off"};
// In the order of Settings::AnisotropyLevels.
constexpr std::array<std::string_view, 5> AnisotropyChoices{"Off", "2x", "4x", "8x", "16x (PS4)"};
constexpr std::array<std::string_view, 2> ParticleChoices{"Full Resolution", "Half Resolution"};
// Settings::DetailLevels from the finest.
constexpr std::array<std::string_view, 7> DetailChoices{"250%", "200%", "150%", "PS4 Original",
                                                        "75%",  "50%",  "25%"};
// Settings::FarDetailLevels from the farthest.
constexpr std::array<std::string_view, 4> FarDetailChoices{"400%", "200%", "150%", "PS4 Original"};
// In the order of Settings::FieldOfViewLevels.
constexpr std::array<std::string_view, 15> FieldOfViewChoices{
    "80%",  "85%",  "90%",  "95%",  "PS4 Original", "105%", "110%", "115%",
    "120%", "125%", "130%", "135%", "140%",         "145%", "150%"};
// In the order of Settings::ScreenShakeLevels.
constexpr std::array<std::string_view, 11> ScreenShakeChoices{
    "Off", "10%", "20%", "30%", "40%", "50%", "60%", "70%", "80%", "90%", "PS4 Original"};
// In MB; 0 for the memory the driver gives.
constexpr std::array<u32, 14> TextureStreamingSizes{0,    1024,  1536,  2048,  3072,  4096,  6144,
                                                    8192, 10240, 11264, 12288, 16384, 24576, 32768};
constexpr std::array<std::string_view, 14> TextureStreamingChoices{
    "Auto", "1 GB",  "1.5 GB", "2 GB",  "3 GB",  "4 GB",  "6 GB",
    "8 GB", "10 GB", "11 GB",  "12 GB", "16 GB", "24 GB", "32 GB"};

// The index of value in values, or -1, for which a combo box shows nothing.
template <typename Value, size_t Count>
constexpr int IndexOf(const std::array<Value, Count>& values, Value value) {
    const auto found = std::ranges::find(values, value);
    return found != values.end() ? static_cast<int>(found - values.begin()) : -1;
}

// A setting's choice in a list, and the setting for a choice.
struct GraphicsRow {
    std::string_view text;
    std::span<const std::string_view> choices;
    int (*get)(const Settings::Values&);
    void (*set)(Settings::Values&, int);
};

// Top to bottom.
constexpr std::array GraphicsRows{
    GraphicsRow{
        "Shadows", QualityChoices,
        [](const Settings::Values& values) { return static_cast<int>(values.graphics.shadows); },
        [](Settings::Values& values, int choice) {
            values.graphics.shadows = static_cast<Settings::Quality>(choice);
        }},
    GraphicsRow{"Ambient Occlusion", OcclusionChoices,
                [](const Settings::Values& values) {
                    return IndexOf(Settings::OcclusionQualities, values.graphics.ambient_occlusion);
                },
                [](Settings::Values& values, int choice) {
                    values.graphics.ambient_occlusion = Settings::OcclusionQualities[choice];
                }},
    GraphicsRow{"Anisotropic Filtering", AnisotropyChoices,
                [](const Settings::Values& values) {
                    return IndexOf(Settings::AnisotropyLevels,
                                   values.graphics.anisotropic_filtering);
                },
                [](Settings::Values& values, int choice) {
                    values.graphics.anisotropic_filtering = Settings::AnisotropyLevels[choice];
                }},
    GraphicsRow{"Texture Streaming", TextureStreamingChoices,
                [](const Settings::Values& values) {
                    return IndexOf(TextureStreamingSizes, values.texture_streaming_mb);
                },
                [](Settings::Values& values, int choice) {
                    values.texture_streaming_mb = TextureStreamingSizes[choice];
                }},
    GraphicsRow{"Particles", ParticleChoices,
                [](const Settings::Values& values) {
                    return values.graphics.half_resolution_particles ? 1 : 0;
                },
                [](Settings::Values& values, int choice) {
                    values.graphics.half_resolution_particles = choice == 1;
                }},
    GraphicsRow{"Near Environment LOD Quality", DetailChoices,
                [](const Settings::Values& values) {
                    return static_cast<int>(DetailChoices.size()) - 1 -
                           IndexOf(Settings::DetailLevels, values.graphics.near_environment_detail);
                },
                [](Settings::Values& values, int choice) {
                    values.graphics.near_environment_detail =
                        Settings::DetailLevels[DetailChoices.size() - 1 - choice];
                }},
    GraphicsRow{"Far Environment LOD Quality", FarDetailChoices,
                [](const Settings::Values& values) {
                    return static_cast<int>(FarDetailChoices.size()) - 1 -
                           IndexOf(Settings::FarDetailLevels,
                                   values.graphics.far_environment_detail);
                },
                [](Settings::Values& values, int choice) {
                    values.graphics.far_environment_detail =
                        Settings::FarDetailLevels[FarDetailChoices.size() - 1 - choice];
                }},
    GraphicsRow{"Character Detail", DetailChoices,
                [](const Settings::Values& values) {
                    return static_cast<int>(DetailChoices.size()) - 1 -
                           IndexOf(Settings::DetailLevels, values.graphics.character_detail);
                },
                [](Settings::Values& values, int choice) {
                    values.graphics.character_detail =
                        Settings::DetailLevels[DetailChoices.size() - 1 - choice];
                }},
    GraphicsRow{"Object Draw Distance", DetailChoices,
                [](const Settings::Values& values) {
                    return static_cast<int>(DetailChoices.size()) - 1 -
                           IndexOf(Settings::DetailLevels, values.graphics.object_distance);
                },
                [](Settings::Values& values, int choice) {
                    values.graphics.object_distance =
                        Settings::DetailLevels[DetailChoices.size() - 1 - choice];
                }},
    GraphicsRow{"Pedestrian Density", PedestrianChoices,
                [](const Settings::Values& values) {
                    return IndexOf(Settings::PedestrianDensities,
                                   values.graphics.pedestrian_density);
                },
                [](Settings::Values& values, int choice) {
                    values.graphics.pedestrian_density = Settings::PedestrianDensities[choice];
                }},
    GraphicsRow{"Field of View", FieldOfViewChoices,
                [](const Settings::Values& values) {
                    return IndexOf(Settings::FieldOfViewLevels, values.graphics.field_of_view);
                },
                [](Settings::Values& values, int choice) {
                    values.graphics.field_of_view = Settings::FieldOfViewLevels[choice];
                }},
    GraphicsRow{"Screen Shake", ScreenShakeChoices,
                [](const Settings::Values& values) {
                    return IndexOf(Settings::ScreenShakeLevels, values.graphics.screen_shake);
                },
                [](Settings::Values& values, int choice) {
                    values.graphics.screen_shake = Settings::ScreenShakeLevels[choice];
                }},
};

// The check boxes right of the lists.
struct GraphicsSwitch {
    std::string_view text;
    bool Settings::Graphics::* setting;
};
constexpr std::array GraphicsSwitches{
    GraphicsSwitch{"Depth of Field", &Settings::Graphics::depth_of_field},
    GraphicsSwitch{"Bloom", &Settings::Graphics::bloom},
    GraphicsSwitch{"Anti-Aliasing", &Settings::Graphics::antialiasing},
    GraphicsSwitch{"Outlines", &Settings::Graphics::outlines},
    GraphicsSwitch{"Distortion", &Settings::Graphics::distortion},
};
// The index of Anti-Aliasing, which an upscaler replaces.
constexpr size_t AntialiasSwitch = 2;

// The extras with a check box of their own, by their names, which are its texts: the HUD's in the
// Graphics tab's grey box, then the Trophies tab's and the screenshots'. The list of extras
// leaves them out.
constexpr std::array<std::string_view, 3> HudSwitches{"HUD Gravity Meter", "HUD Health Bar",
                                                      "HUD Crosshair"};
constexpr std::string_view TrophyPopups = "Show Trophy Pop-ups";
constexpr std::string_view ScreenshotPopup = "Disable F12 Screenshot Popup";

// English text and the values its {N} markers name, shown in the language in use.
struct Phrase {
    std::string english;
    std::vector<std::string> values;

    /// Text shown after the translation as it is.
    std::string after;

    Phrase(const char* text) : english{text} {}
    Phrase(std::string_view text) : english{text} {}
    Phrase(std::string text) : english{std::move(text)} {}
    Phrase(std::string text, std::vector<std::string> named)
        : english{std::move(text)}, values{std::move(named)} {}

    QString Shown() const {
        return Tr(english, values) + QString::fromStdString(after);
    }
};

// The wheel over a slider or a list scrolls the page instead of changing the setting, and a control
// that Tab reaches scrolls into view, from outside the page too.
class WheelToPage : public QObject {
public:
    WheelToPage(QObject* parent, QScrollArea* area_) : QObject{parent}, area{area_} {}

    bool eventFilter(QObject* control, QEvent* event) override {
        if (event->type() == QEvent::FocusIn) {
            const Qt::FocusReason reason = static_cast<QFocusEvent*>(event)->reason();
            if (reason == Qt::TabFocusReason || reason == Qt::BacktabFocusReason) {
                area->ensureWidgetVisible(static_cast<QWidget*>(control), 0, 0);
            }
        }
        if (event->type() != QEvent::Wheel) {
            return QObject::eventFilter(control, event);
        }
        // An ignored wheel event goes on to the control's parent.
        event->ignore();
        return true;
    }

private:
    QScrollArea* area;
};

// Runs resized each time the watched widget changes size.
class ResizeWatch : public QObject {
public:
    ResizeWatch(QObject* parent, std::function<void()> resized_)
        : QObject{parent}, resized{std::move(resized_)} {}

    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::Resize) {
            resized();
        }
        return QObject::eventFilter(watched, event);
    }

private:
    std::function<void()> resized;
};

struct Dialog {
    const Art* art = nullptr;
    QDialog* window = nullptr;
    Settings::Values values;
    std::vector<Monitor> monitors;
    Modes modes;
    QTabBar* tab = nullptr;
    std::array<QWidget*, PageCount> pages{};
    // The list's extras, and those with a check box of their own.
    std::vector<GamePatches::Extra> extras;
    std::vector<std::pair<QCheckBox*, GamePatches::Extra>> extra_switches;
    // What each control and combo box item says in English, so a change of language can show it
    // again.
    std::unordered_map<QWidget*, Phrase> texts;
    std::unordered_map<QComboBox*, std::vector<Phrase>> items;
    // The audio device rows' choices, by the names the audio backend opens them by.
    std::vector<std::string> audio_devices;
    // The audio backend the devices are of.
    u32 shown_backend = 0;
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

    QCheckBox* fullscreen = nullptr;
    QCheckBox* exclusive = nullptr;
    QComboBox* monitor = nullptr;
    QLabel* resolution_label = nullptr;
    QComboBox* resolution = nullptr;
    QLabel* refresh_label = nullptr;
    QComboBox* refresh = nullptr;
    QComboBox* vsync = nullptr;
    QComboBox* frame_rate = nullptr;
    QComboBox* aspect = nullptr;
    QComboBox* render_size = nullptr;
    QComboBox* upscaler = nullptr;
    QLabel* upscale_quality_label = nullptr;
    QComboBox* upscale_quality = nullptr;
    QSlider* upscale_sharpening = nullptr;
    QComboBox* frame_generation = nullptr;
    QComboBox* low_latency = nullptr;
    QComboBox* language = nullptr;
    QComboBox* hdr = nullptr;
    QSlider* hdr_peak = nullptr;
    QSlider* hdr_white = nullptr;
    // The HDR sliders with their labels and values, off while HDR is off.
    std::vector<QWidget*> hdr_controls;
    QComboBox* menu_style = nullptr;
    QComboBox* crash_catcher = nullptr;
    QComboBox* preset = nullptr;
    std::array<QComboBox*, GraphicsRows.size()> graphics{};
    std::array<QCheckBox*, GraphicsSwitches.size()> graphics_switches{};
    std::array<QCheckBox*, Toggles.size()> toggles{};
    QComboBox* active_pad = nullptr;
    QLabel* active_pad_id = nullptr;
    QLabel* default_pad_name = nullptr;
    QLabel* default_pad_id = nullptr;
    QPushButton* set_default_pad = nullptr;
    std::array<std::array<QSlider*, 2>, Sticks.size()> deadzone_bars{};
    QSlider* gyro_deadzone = nullptr;
    // The one button prompts setting on the Controller and the Mouse && Keyboard tab.
    QComboBox* pad_prompts = nullptr;
    QComboBox* prompts = nullptr;
    QCheckBox* touch_swipe_box = nullptr;
    QSlider* mouse_dpi = nullptr;
    std::array<QSlider*, Speeds.size()> speed_bars{};
    QCheckBox* slide_motion = nullptr;
    QComboBox* audio_backend = nullptr;
    QComboBox* audio_device = nullptr;
    QComboBox* pad_speaker_device = nullptr;
    QSlider* volume = nullptr;
    // The account's controls, off without a user.
    std::vector<QWidget*> account_controls;
    QLineEdit* online_id = nullptr;
    QLineEdit* password = nullptr;
    QPushButton* more_settings = nullptr;
    // What More Settings shows: the proxy's group and the controls in it.
    std::vector<QWidget*> more_controls;
    QLineEdit* proxy_host = nullptr;
    QLineEdit* proxy_port = nullptr;
    QLineEdit* proxy_username = nullptr;
    QLineEdit* proxy_password = nullptr;
    // The keys and the pad buttons that open the trophy list in the game.
    std::array<QLabel*, 2> trophy_inputs{};
    QListWidget* extras_list = nullptr;
    QLineEdit* game_folder = nullptr;
    QRadioButton* portable_folder = nullptr;
    QRadioButton* global_folder = nullptr;
    QPushButton* verify = nullptr;
    std::array<QLabel*, VerifyRows> verify_rows{};
};

void Apply(QWidget* control, const QString& text) {
    if (auto* const label = qobject_cast<QLabel*>(control)) {
        label->setText(text);
    } else if (auto* const button = qobject_cast<QAbstractButton*>(control)) {
        button->setText(text);
    } else if (auto* const group = qobject_cast<QGroupBox*>(control)) {
        group->setTitle(text);
    } else {
        control->setWindowTitle(text);
    }
}

void SetText(Dialog& dialog, QWidget* control, Phrase text) {
    Apply(control, text.Shown());
    dialog.texts.insert_or_assign(control, std::move(text));
}

void AddText(Dialog& dialog, QComboBox* combo, Phrase text) {
    combo->addItem(text.Shown());
    dialog.items[combo].push_back(std::move(text));
}

void AddTexts(Dialog& dialog, QComboBox* combo, std::span<const std::string_view> texts) {
    for (const std::string_view text : texts) {
        AddText(dialog, combo, text);
    }
}

void ClearItems(Dialog& dialog, QComboBox* combo) {
    combo->clear();
    dialog.items.erase(combo);
}

void Tell(const Dialog& dialog, std::string_view text, std::string_view title) {
    QMessageBox::warning(dialog.window, Tr(title), Tr(text));
}

QString Shown(const std::filesystem::path& path) {
    return QString::fromStdString(Common::FS::PathToUTF8String(path));
}

std::filesystem::path PathOf(const QString& shown) {
    return {shown.toStdU16String()};
}

// The Online tab shows player 1's shadNet account.
void ShowOnline(Dialog& dialog) {
    UserManager& users = UserManagement;
    dialog.player = users.GetUserByPlayerIndex(1);
    if (dialog.player == nullptr && !users.GetUsers().user.empty()) {
        dialog.player = &users.GetUsers().user.front();
    }
    for (QWidget* const control : dialog.account_controls) {
        control->setEnabled(dialog.player != nullptr);
    }
    if (dialog.player == nullptr) {
        return;
    }
    dialog.online_id->setText(QString::fromStdString(dialog.player->shadnet_npid));
    dialog.password->setText(QString::fromStdString(dialog.player->shadnet_password));
}

// Shows or hides the controls below More Settings.
void ShowMoreSettings(Dialog& dialog, bool open) {
    Phrase text{"More Settings"};
    text.after = open ? " \u25B2" : " \u25BC";
    SetText(dialog, dialog.more_settings, std::move(text));
    for (QWidget* const control : dialog.more_controls) {
        control->setVisible(open);
    }
}

// The proxy online play connects through. More Settings opens on one that is set.
void ShowProxy(Dialog& dialog, const Settings::Proxy& proxy) {
    dialog.proxy_host->setText(QString::fromStdString(proxy.host));
    dialog.proxy_port->setText(QString::number(proxy.port));
    dialog.proxy_username->setText(QString::fromStdString(proxy.username));
    dialog.proxy_password->setText(QString::fromStdString(proxy.password));
    ShowMoreSettings(dialog, !proxy.host.empty());
}

// A port that is none reads as the default one.
Settings::Proxy ReadProxy(const Dialog& dialog) {
    Settings::Proxy proxy;
    proxy.host = dialog.proxy_host->text().trimmed().toStdString();
    if (const u32 port = dialog.proxy_port->text().toUInt(); port >= 1 && port <= 65535) {
        proxy.port = port;
    }
    proxy.username = dialog.proxy_username->text().toStdString();
    proxy.password = dialog.proxy_password->text().toStdString();
    return proxy;
}

// Writes player 1's account to users.json.
void SaveOnline(const Dialog& dialog) {
    if (dialog.player == nullptr) {
        return;
    }
    dialog.player->shadnet_npid = dialog.online_id->text().toStdString();
    dialog.player->shadnet_password = dialog.password->text().toStdString();
    dialog.player->shadnet_enabled =
        !dialog.player->shadnet_npid.empty() && !dialog.player->shadnet_password.empty();
    UserSettings.Save();
}

// The folder for a game directory of the settings: none stands for the executable's.
std::filesystem::path GameFolder(const std::filesystem::path& game) {
    return game.empty() ? Common::FS::GetExecutableDirectory() : game;
}

// Verify Game Files reads the game found at start, so it waits for the restart when another
// folder is shown.
void EnableVerify(const Dialog& dialog) {
    dialog.verify->setEnabled(!GameCheck::LooseFiles() &&
                              PathOf(dialog.game_folder->text()) ==
                                  GameFolder(PortSettings.GetGameDirectory()));
}

void ShowPaths(const Dialog& dialog, const std::filesystem::path& game, bool global) {
    dialog.game_folder->setText(Shown(GameFolder(game)));
    (global ? dialog.global_folder : dialog.portable_folder)->setChecked(true);
    EnableVerify(dialog);
}

// Sets the game's folder, which SaveController saves, and asks for the user folder's mode.
// Returns whether either changed.
bool SavePaths(const Dialog& dialog) {
    std::filesystem::path game = PathOf(dialog.game_folder->text());
    // No folder stands for the executable's.
    if (game == Common::FS::GetExecutableDirectory()) {
        game.clear();
    }
    const bool game_changed = game != PortSettings.GetGameDirectory();
    if (game_changed) {
        PortSettings.SetGameDirectory(game);
    }
    const auto mode = dialog.global_folder->isChecked() ? Common::FS::UserFolderMode::Global
                                                        : Common::FS::UserFolderMode::Portable;
    const bool mode_changed = mode != Common::FS::GetUserFolderMode();
    if (mode_changed) {
        Common::FS::RequestUserFolderMode(mode);
    }
    return game_changed || mode_changed;
}

// Asks for a shadPS4 or GR2fork folder and, on the player's word, puts the saves found from it
// in the place of GRRport's, which stay beside them.
void ImportSave(const Dialog& dialog) {
    const QString folder = QFileDialog::getExistingDirectory(
        dialog.window, Tr("Choose your shadPS4 or GR2fork folder"));
    if (folder.isEmpty()) {
        return;
    }
    const Titles titles{Common::GravityRushRemasteredSerials.begin(),
                        Common::GravityRushRemasteredSerials.end()};
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const std::filesystem::path found =
        FindUserData(PathOf(folder), ShadPs4Folder(), "savedata", titles);
    QApplication::restoreOverrideCursor();
    if (found.empty()) {
        Tell(dialog, "No savedata found.", "Import Save");
        return;
    }
    if (QMessageBox::question(dialog.window, Tr("Import Save"),
                              Tr("Import save?\n{0}\n\nYour current save folder will be backed up.",
                                 {Common::FS::PathToUTF8String(found)}),
                              QMessageBox::Yes | QMessageBox::No,
                              QMessageBox::Yes) != QMessageBox::Yes) {
        return;
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const std::optional<std::filesystem::path> backup =
        ImportSaveData(found, Common::FS::GetUserPath(Common::FS::PathType::SaveDataDir), titles);
    QApplication::restoreOverrideCursor();
    if (!backup) {
        Tell(dialog, "The save could not be imported. Your saves are unchanged.", "Import Save");
        return;
    }
    QMessageBox::information(dialog.window, Tr("Import Save"),
                             backup->empty()
                                 ? Tr("The save was imported.")
                                 : Tr("The save was imported. Your earlier saves are in\n{0}",
                                      {Common::FS::PathToUTF8String(*backup)}));
}

// Asks for a shadPS4 or GR2fork folder and, on the player's word, adds the trophies earned there
// to GRRport's.
void ImportTrophies(const Dialog& dialog) {
    const QString folder = QFileDialog::getExistingDirectory(
        dialog.window, Tr("Choose your shadPS4 or GR2fork folder"));
    if (folder.isEmpty()) {
        return;
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const std::filesystem::path found =
        FindUserData(PathOf(folder), ShadPs4Folder(), "trophy", Trophies::ProgressFiles());
    QApplication::restoreOverrideCursor();
    if (found.empty()) {
        Tell(dialog, "No trophy data found.", "Import Trophies");
        return;
    }
    if (QMessageBox::question(
            dialog.window, Tr("Import Trophies"),
            Tr("Import trophies?\n{0}\n\nTrophies you have already earned are kept.",
               {Common::FS::PathToUTF8String(found)}),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes) != QMessageBox::Yes) {
        return;
    }
    const std::optional<size_t> added = Trophies::Import(found);
    if (!added) {
        Tell(dialog, "The trophies could not be imported.", "Import Trophies");
        return;
    }
    QMessageBox::information(dialog.window, Tr("Import Trophies"),
                             *added == 0 ? Tr("There are no new trophies to import.")
                                         : Tr("Trophies imported: {0}", {std::to_string(*added)}));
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
            dialog.deadzone_bars[i][j]->setValue(deadzones[i][j]);
        }
    }
}

Deadzones ShownDeadzones(const Dialog& dialog) {
    Deadzones deadzones{};
    for (size_t i = 0; i < Sticks.size(); ++i) {
        for (size_t j = 0; j < Sticks[i].sliders.size(); ++j) {
            deadzones[i][j] = dialog.deadzone_bars[i][j]->value();
        }
    }
    return deadzones;
}

// The Automatic choice names the prompts it picks, from the pads connected now.
void ShowAutomaticPrompts(Dialog& dialog) {
    const auto choice = std::ranges::find(PromptChoices, PromptPacks::AutomaticLayout(),
                                          &decltype(PromptChoices)::value_type::second);
    const std::string_view name = choice != PromptChoices.end() ? choice->first : "PlayStation";
    const Phrase text{"Automatic ({0})", {Tr(name).toStdString()}};
    for (QComboBox* const combo : {dialog.prompts, dialog.pad_prompts}) {
        combo->setItemText(0, text.Shown());
        dialog.items[combo].front() = text;
    }
}

// The Button Prompts choice: "auto" for Automatic.
std::string_view PromptsChoice(const Dialog& dialog) {
    const int chosen = dialog.prompts->currentIndex();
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
    dialog.trophy_inputs[0]->setText(
        CombinationText(dialog.hotkeys[Input::TrophyListHotkey], false, {}));
    dialog.trophy_inputs[1]->setText(
        CombinationText(dialog.trophy_buttons, true, PadNamesLayout(dialog)));
}

// Takes keys or pad buttons for the trophy list. The game gives an input that does something else
// already to that, so such an input is turned down.
void ChangeTrophyInputs(Dialog& dialog, bool pad) {
    const QString label = Tr("Trophy List in Game");
    std::string inputs = CaptureCombination(dialog.window, label, pad);
    if (inputs.empty()) {
        return;
    }
    const KeyBindings keys =
        dialog.key_bindings ? *dialog.key_bindings : ReadKeyBindings(dialog.input_config);
    const QString use =
        pad ? ButtonUse(dialog.pad_bindings ? *dialog.pad_bindings
                                            : Input::PadBindings::Read(dialog.input_config),
                        dialog.paddles, inputs)
            : Tr(InputOwner(keys, dialog.hotkeys, inputs, keys.size() + Input::TrophyListHotkey));
    if (!use.isEmpty()) {
        QMessageBox::warning(dialog.window, Tr("Trophies"),
                             Tr("{0} is already used by {1}; {2} keeps its key.",
                                {CombinationText(inputs, pad, PadNamesLayout(dialog)).toStdString(),
                                 use.toStdString(), label.toStdString()}));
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
        pads.push_back({Input::SelectedPad::NameOf(ids[i]), Input::SelectedPad::GuidOf(ids[i])});
    }
    SDL_free(ids);
    return pads;
}

// The last 16 digits of a GUID.
Phrase PadId(std::string_view guid) {
    return {"ID: {0}", {std::string(guid.substr(guid.size() > 16 ? guid.size() - 16 : 0))}};
}

void ShowActivePadId(Dialog& dialog) {
    const int pad = dialog.active_pad->currentIndex();
    const bool listed = pad >= 0 && pad < static_cast<int>(dialog.pads.size());
    SetText(dialog, dialog.active_pad_id, listed ? PadId(dialog.pads[pad].guid) : Phrase{"n/a"});
}

void ShowDefaultPad(Dialog& dialog) {
    const auto pad = std::ranges::find(dialog.pads, dialog.default_pad, &Pad::guid);
    if (dialog.default_pad.empty() || pad == dialog.pads.end()) {
        SetText(dialog, dialog.default_pad_name,
                dialog.default_pad.empty() ? "No default selected"
                                           : "Default controller not connected");
        SetText(dialog, dialog.default_pad_id, "n/a");
        return;
    }
    // A gamepad's name is shown as SDL gives it, cut at the end when it is too long for the line.
    const QString name = dialog.default_pad_name->fontMetrics().elidedText(
        QString::fromStdString(pad->name), Qt::ElideRight, dialog.default_pad_name->width());
    SetText(dialog, dialog.default_pad_name, Phrase{"{0}", {name.toStdString()}});
    SetText(dialog, dialog.default_pad_id, PadId(pad->guid));
}

// Lists the gamepads again. The one shown stays chosen; at first it is the one player 1 gets.
void ShowPads(Dialog& dialog) {
    if (!dialog.gamepads_started) {
        dialog.gamepads_started = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
    }
    const int shown = dialog.active_pad->currentIndex();
    const std::string kept = shown >= 0 && shown < static_cast<int>(dialog.pads.size())
                                 ? dialog.pads[shown].guid
                                 : Input::SelectedPad::Guid();
    dialog.pads = dialog.gamepads_started ? ListPads() : std::vector<Pad>{};
    ClearItems(dialog, dialog.active_pad);
    if (dialog.pads.empty()) {
        AddText(dialog, dialog.active_pad, "No gamepads detected");
    }
    for (size_t i = 0; i < dialog.pads.size(); ++i) {
        AddText(dialog, dialog.active_pad,
                Phrase{"{0}: {1}", {std::to_string(i + 1), dialog.pads[i].name}});
    }
    const auto pad = std::ranges::find(dialog.pads, kept, &Pad::guid);
    dialog.active_pad->setCurrentIndex(
        pad != dialog.pads.end() ? static_cast<int>(pad - dialog.pads.begin()) : 0);
    dialog.set_default_pad->setEnabled(!dialog.pads.empty());
    ShowActivePadId(dialog);
    ShowDefaultPad(dialog);
}

// The Controller tab shows config.json's controller settings and the deadzones of the input
// config the game reads, and the Mouse && Keyboard tab config.json's mouse speeds and the input
// config's touch pad swipe switch. The gamepads are listed when the tab is shown.
void ShowController(Dialog& dialog) {
    for (size_t i = 0; i < Toggles.size(); ++i) {
        dialog.toggles[i]->setChecked((PortSettings.*Toggles[i].get)());
    }
    dialog.mouse_dpi->setValue(PortSettings.GetMouseDpi());
    for (size_t i = 0; i < Speeds.size(); ++i) {
        dialog.speed_bars[i]->setValue((PortSettings.*Speeds[i].get)() / Speeds[i].step);
    }
    dialog.gyro_deadzone->setValue(PortSettings.GetGyroDeadzone());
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
    dialog.touch_swipe_box->setChecked(dialog.touch_swipe);
    dialog.default_pad = PortSettings.GetDefaultControllerId();
}

// Saves the check boxes, the gyro deadzone, the mouse speeds and the default gamepad to config.json
// and the stick and trigger deadzones and the touch pad swipe switch to the input config. The
// gamepad picked plays as player 1 in this run.
void SaveController(const Dialog& dialog) {
    for (size_t i = 0; i < Toggles.size(); ++i) {
        (PortSettings.*Toggles[i].set)(dialog.toggles[i]->isChecked(), false);
    }
    PortSettings.SetGyroDeadzone(dialog.gyro_deadzone->value(), false);
    PortSettings.SetMouseDpi(dialog.mouse_dpi->value(), false);
    for (size_t i = 0; i < Speeds.size(); ++i) {
        // A saved value between the slider's steps stays until the slider moves.
        const Speed& speed = Speeds[i];
        if (const int at = dialog.speed_bars[i]->value();
            at != (PortSettings.*speed.get)() / speed.step) {
            (PortSettings.*speed.set)(at * speed.step, false);
        }
    }
    PortSettings.SetDefaultControllerId(dialog.default_pad);
    PortSettings.Save();
    const int pad = dialog.active_pad->currentIndex();
    if (dialog.pad_picked && pad >= 0 && pad < static_cast<int>(dialog.pads.size())) {
        Input::SelectedPad::Set(dialog.pads[pad].guid);
    }
    std::vector<ConfigLine> lines;
    const Deadzones deadzones = ShownDeadzones(dialog);
    if (deadzones != dialog.deadzones) {
        lines = DeadzoneLines(deadzones);
    }
    const bool touch_swipe = dialog.touch_swipe_box->isChecked();
    if (touch_swipe != dialog.touch_swipe) {
        lines.push_back(TouchSwipeLine(touch_swipe));
    }
    if ((!lines.empty() && !SaveConfigLines(dialog.input_config, lines)) ||
        (dialog.paddles != dialog.paddles_saved &&
         !SavePaddles(dialog.input_config, dialog.paddles))) {
        Tell(dialog, "The input config could not be saved.", "Controller");
    }
}

// The audio device rows list the backend's devices, each named as the system names it.
void ShowAudioBackend(Dialog& dialog, u32 backend, const AudioDevices::Chosen& chosen) {
    dialog.shown_backend = backend;
    dialog.audio_backend->setCurrentIndex(static_cast<int>(backend));
    dialog.audio_devices = AudioDevices::List(backend, chosen);
    for (QComboBox* const combo : {dialog.audio_device, dialog.pad_speaker_device}) {
        ClearItems(dialog, combo);
        for (const std::string& name : dialog.audio_devices) {
            AddText(dialog, combo,
                    name == AudioDevices::Default ? Phrase{"Default Device"}
                                                  : Phrase{"{0}", {name}});
        }
    }
    const auto index = [&](const std::string& name) {
        return static_cast<int>(std::ranges::find(dialog.audio_devices, name) -
                                dialog.audio_devices.begin());
    };
    dialog.audio_device->setCurrentIndex(index(chosen.main));
    dialog.pad_speaker_device->setCurrentIndex(index(chosen.pad_speaker));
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
    ClearItems(dialog, dialog.resolution);
    AddText(dialog, dialog.resolution,
            Phrase{"Automatic ({0})",
                   {std::to_string(dialog.modes.current_width) + " x " +
                    std::to_string(dialog.modes.current_height)}});
    int chosen = 0;
    for (size_t i = 0; i < dialog.modes.sizes.size(); ++i) {
        const Size& size = dialog.modes.sizes[i];
        AddText(dialog, dialog.resolution,
                std::to_string(size.width) + " x " + std::to_string(size.height));
        if (!display.automatic_size && size.width == display.width &&
            size.height == display.height) {
            chosen = 1 + static_cast<int>(i);
        }
    }
    dialog.resolution->setCurrentIndex(chosen);
}

// The index in the monitor's sizes of the size Monitor Resolution shows, or -1 for none.
int ShownMode(const Dialog& dialog) {
    const int shown = dialog.resolution->currentIndex();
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
    ClearItems(dialog, dialog.refresh);
    const int size = ShownMode(dialog);
    if (size < 0) {
        return;
    }
    const std::vector<u32>& rates = dialog.modes.sizes[size].rates;
    int chosen = -1;
    int current = -1;
    for (size_t i = 0; i < rates.size(); ++i) {
        AddText(dialog, dialog.refresh, std::to_string(rates[i]) + " Hz");
        if (rates[i] == rate) {
            chosen = static_cast<int>(i);
        }
        if (rates[i] == dialog.modes.current_rate) {
            current = static_cast<int>(i);
        }
    }
    dialog.refresh->setCurrentIndex(chosen >= 0    ? chosen
                                    : current >= 0 ? current
                                                   : static_cast<int>(rates.size()) - 1);
}

// The rate the Refresh Rate list shows, read from its text; 0 for none.
u32 ShownRate(const Dialog& dialog) {
    return dialog.refresh->currentText().section(QLatin1Char(' '), 0, 0).toUInt();
}

void UpdateEnabled(const Dialog& dialog) {
    const bool fullscreen = dialog.fullscreen->isChecked();
    const bool exclusive = fullscreen && dialog.exclusive->isChecked();
    dialog.exclusive->setEnabled(fullscreen);
    dialog.resolution_label->setEnabled(!fullscreen || exclusive);
    dialog.resolution->setEnabled(!fullscreen || exclusive);
    dialog.refresh_label->setEnabled(exclusive);
    dialog.refresh->setEnabled(exclusive);
    for (QWidget* const control : dialog.hdr_controls) {
        control->setEnabled(dialog.hdr->currentIndex() == 0);
    }
}

std::string_view ShownAspect(const Dialog& dialog) {
    const int aspect = dialog.aspect->currentIndex();
    return aspect >= 0 ? GamePatches::Aspects[aspect].name : std::string_view{};
}

// The size Automatic takes on the monitor and at the aspect ratio shown.
const GamePatches::RenderSize& AutomaticRenderSize(const Dialog& dialog) {
    return GamePatches::NearestSize(ShownAspect(dialog), dialog.modes.current_width,
                                    dialog.modes.current_height);
}

// Lists the upscaler's qualities, each with the scene's size at the aspect ratio and the render
// size shown, and enables what the upscaler shown leaves a use for.
void ShowUpscaleSizes(Dialog& dialog) {
    const int size = dialog.render_size->currentIndex();
    const GamePatches::RenderSize& shown =
        size > 0 ? GamePatches::RenderSizes[size - 1] : AutomaticRenderSize(dialog);
    const GamePatches::Picture picture =
        GamePatches::PictureOf(ShownAspect(dialog), std::string(shown.name));
    const auto upscaler = static_cast<Settings::Upscaler>(dialog.upscaler->currentIndex());
    const auto scene = [round_up = upscaler == Settings::Upscaler::Xess](u32 output, size_t i) {
        const float ratio = Settings::UpscaleRatio(static_cast<Settings::UpscaleQuality>(i));
        return std::to_string(Settings::SceneSize(output, ratio, round_up));
    };
    const int selected = dialog.upscale_quality->currentIndex();
    ClearItems(dialog, dialog.upscale_quality);
    for (size_t i = 0; i < UpscaleQualityChoices.size(); ++i) {
        Phrase item{UpscaleQualityChoices[i]};
        item.after = " (" + scene(picture.width, i) + " x " + scene(picture.height, i) + ")";
        AddText(dialog, dialog.upscale_quality, std::move(item));
    }
    dialog.upscale_quality->setCurrentIndex(selected);
    dialog.upscale_quality_label->setEnabled(upscaler != Settings::Upscaler::Off);
    dialog.upscale_quality->setEnabled(upscaler != Settings::Upscaler::Off);
    dialog.graphics_switches[AntialiasSwitch]->setEnabled(
        !Settings::ReplacesAntialiasing(upscaler));
}

// Lists Automatic, with the size it takes, then the render sizes.
void FillRenderSizes(Dialog& dialog, int chosen) {
    ClearItems(dialog, dialog.render_size);
    AddText(dialog, dialog.render_size,
            Phrase{"Automatic ({0})", {std::string(AutomaticRenderSize(dialog).name)}});
    for (const GamePatches::RenderSize& size : GamePatches::RenderSizes) {
        AddText(dialog, dialog.render_size, size.name);
    }
    dialog.render_size->setCurrentIndex(chosen);
    ShowUpscaleSizes(dialog);
}

// A frame rate the list does not hold shows as the game's own, which it runs at.
void ShowGame(Dialog& dialog, const Settings::Game& game) {
    auto rate =
        std::ranges::find(GamePatches::FrameRates, game.frame_rate, &GamePatches::FrameRate::fps);
    if (rate == GamePatches::FrameRates.end()) {
        rate = std::ranges::find(GamePatches::FrameRates, GamePatches::OwnFrameRate,
                                 &GamePatches::FrameRate::fps);
    }
    dialog.frame_rate->setCurrentIndex(static_cast<int>(rate - GamePatches::FrameRates.begin()));
    const auto aspect = std::ranges::find(GamePatches::Aspects, std::string_view{game.aspect},
                                          &GamePatches::Aspect::name);
    dialog.aspect->setCurrentIndex(aspect != GamePatches::Aspects.end()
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
    dialog.menu_style->setCurrentIndex(game.vita_menus ? 0 : 1);
    dialog.slide_motion->setChecked(game.slide_motion);
    // Prompts the list lacks select none.
    const auto prompts = std::ranges::find(PromptChoices, std::string_view{game.button_prompts},
                                           &decltype(PromptChoices)::value_type::second);
    for (QComboBox* const combo : {dialog.prompts, dialog.pad_prompts}) {
        combo->setCurrentIndex(static_cast<int>(prompts - PromptChoices.begin()));
    }
    const auto on = [&game](const GamePatches::Extra& extra) {
        const auto chosen = game.extras.find(extra.name);
        return chosen != game.extras.end() ? chosen->second : extra.listed_on;
    };
    for (size_t i = 0; i < dialog.extras.size(); ++i) {
        dialog.extras_list->item(static_cast<int>(i))
            ->setCheckState(on(dialog.extras[i]) ? Qt::Checked : Qt::Unchecked);
    }
    for (const auto& [check, extra] : dialog.extra_switches) {
        check->setChecked(on(extra));
    }
}

// Extras keep only the choices that differ from the patch file's flags.
Settings::Game ReadGame(const Dialog& dialog) {
    Settings::Game game = dialog.values.game;
    const int rate = dialog.frame_rate->currentIndex();
    if (rate >= 0 && rate < static_cast<int>(GamePatches::FrameRates.size())) {
        game.frame_rate = GamePatches::FrameRates[rate].fps;
    }
    const int aspect = dialog.aspect->currentIndex();
    if (aspect >= 0 && aspect < static_cast<int>(GamePatches::Aspects.size())) {
        game.aspect = std::string(GamePatches::Aspects[aspect].name);
    }
    const int size = dialog.render_size->currentIndex();
    if (size == 0) {
        game.render_size = std::string(GamePatches::AutomaticSize);
    } else if (size > 0 && size <= static_cast<int>(GamePatches::RenderSizes.size())) {
        game.render_size = std::string(GamePatches::RenderSizes[size - 1].name);
    }
    game.vita_menus = dialog.menu_style->currentIndex() == 0;
    game.slide_motion = dialog.slide_motion->isChecked();
    if (const int prompts = dialog.prompts->currentIndex(); prompts >= 0) {
        game.button_prompts = PromptChoices[prompts].second;
    }
    game.extras.clear();
    const auto keep = [&game](const GamePatches::Extra& extra, bool on) {
        if (on != extra.listed_on) {
            game.extras.emplace(extra.name, on);
        }
    };
    for (size_t i = 0; i < dialog.extras.size(); ++i) {
        keep(dialog.extras[i],
             dialog.extras_list->item(static_cast<int>(i))->checkState() == Qt::Checked);
    }
    for (const auto& [check, extra] : dialog.extra_switches) {
        keep(extra, check->isChecked());
    }
    return game;
}

// The settings as the Display and Graphics tabs show them, for their preset.
Settings::Values ReadGraphics(const Dialog& dialog) {
    Settings::Values values = dialog.values;
    values.game = ReadGame(dialog);
    for (size_t i = 0; i < GraphicsRows.size(); ++i) {
        if (const int choice = dialog.graphics[i]->currentIndex(); choice >= 0) {
            GraphicsRows[i].set(values, choice);
        }
    }
    for (size_t i = 0; i < GraphicsSwitches.size(); ++i) {
        values.graphics.*GraphicsSwitches[i].setting = dialog.graphics_switches[i]->isChecked();
    }
    if (const int quality = dialog.upscale_quality->currentIndex(); quality >= 0) {
        values.graphics.upscale_quality = static_cast<Settings::UpscaleQuality>(quality);
    }
    values.graphics.upscale_sharpening =
        Settings::UpscaleSharpeningLevels[dialog.upscale_sharpening->value()];
    return values;
}

// The preset the choices match, or Custom, the entry after the presets.
void ShowPreset(const Dialog& dialog) {
    dialog.preset->setCurrentIndex(static_cast<int>(Settings::MatchPreset(ReadGraphics(dialog))));
}

// An upscaler, a frame generation or a low latency mode the GPU does not run shows as Off and stays
// saved until another is picked.
void ShowGraphics(Dialog& dialog, const Settings::Values& values) {
    for (size_t i = 0; i < GraphicsRows.size(); ++i) {
        dialog.graphics[i]->setCurrentIndex(GraphicsRows[i].get(values));
    }
    for (size_t i = 0; i < GraphicsSwitches.size(); ++i) {
        dialog.graphics_switches[i]->setChecked(values.graphics.*GraphicsSwitches[i].setting);
    }
    const auto shown = [](auto choice) {
        return DetectedGpu().Runs(choice) ? static_cast<int>(choice) : 0;
    };
    dialog.upscaler->setCurrentIndex(shown(values.graphics.upscaler));
    dialog.frame_generation->setCurrentIndex(shown(values.graphics.frame_generation));
    dialog.low_latency->setCurrentIndex(shown(values.graphics.low_latency));
    dialog.upscale_quality->setCurrentIndex(static_cast<int>(values.graphics.upscale_quality));
    dialog.upscale_sharpening->setValue(
        IndexOf(Settings::UpscaleSharpeningLevels, values.graphics.upscale_sharpening));
    ShowUpscaleSizes(dialog);
    ShowPreset(dialog);
}

// Shows a preset's choices, on the other tabs as well for a handheld's.
void ApplyPreset(Dialog& dialog, int index) {
    if (index >= 0 && index < static_cast<int>(Settings::Presets.size())) {
        const Settings::Preset& preset = Settings::Presets[index];
        const Settings::Values values = Settings::WithPreset(ReadGraphics(dialog), preset);
        ShowGame(dialog, values.game);
        if (preset.handheld) {
            dialog.vsync->setCurrentIndex(static_cast<int>(values.display.vsync));
            dialog.toggles[GyroSwapToggle]->setChecked(true);
            dialog.toggles[GyroYawToggle]->setChecked(true);
        }
        ShowGraphics(dialog, values);
    }
    ShowPreset(dialog);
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

void Show(Dialog& dialog, const Settings::Display& display) {
    dialog.fullscreen->setChecked(display.fullscreen);
    dialog.exclusive->setChecked(display.exclusive);
    int monitor = 0;
    for (size_t i = 0; i < dialog.monitors.size(); ++i) {
        bool chosen = dialog.monitors[i].primary;
        if (display.monitor) {
            const SDL_Point point{display.monitor->x, display.monitor->y};
            chosen = SDL_PointInRect(&point, &dialog.monitors[i].area);
        }
        if (chosen) {
            monitor = static_cast<int>(i);
        }
    }
    dialog.monitor->setCurrentIndex(monitor);
    dialog.modes = dialog.monitors.empty() ? Modes{} : ListModes(dialog.monitors[monitor].id);
    FillResolutions(dialog, display);
    FillRates(dialog, display.refresh_rate);
    dialog.vsync->setCurrentIndex(static_cast<int>(display.vsync));
    dialog.hdr->setCurrentIndex(display.hdr ? 0 : 1);
    dialog.hdr_peak->setValue(NearestLevel(Settings::HdrPeakLevels, display.hdr_peak_nits));
    dialog.hdr_white->setValue(
        NearestLevel(Settings::HdrPaperWhiteLevels, display.hdr_paper_white_nits));
    dialog.crash_catcher->setCurrentIndex(display.gpu_crash_catcher ? 0 : 1);
    UpdateEnabled(dialog);
}

// The primary monitor is stored as none, so it follows the primary monitor when that changes.
Settings::Display Read(const Dialog& dialog) {
    Settings::Display display = dialog.values.display;
    display.fullscreen = dialog.fullscreen->isChecked();
    display.exclusive = dialog.exclusive->isChecked();
    display.gpu_crash_catcher = dialog.crash_catcher->currentIndex() == 0;
    const int monitor = dialog.monitor->currentIndex();
    if (monitor >= 0 && monitor < static_cast<int>(dialog.monitors.size())) {
        const Monitor& chosen = dialog.monitors[monitor];
        display.monitor.reset();
        if (!chosen.primary) {
            display.monitor = Settings::Point{chosen.area.x + chosen.area.w / 2,
                                              chosen.area.y + chosen.area.h / 2};
        }
    }
    display.automatic_size = dialog.resolution->currentIndex() == 0;
    const int size = ShownMode(dialog);
    if (size >= 0 && size < static_cast<int>(dialog.modes.sizes.size())) {
        display.width = dialog.modes.sizes[size].width;
        display.height = dialog.modes.sizes[size].height;
    }
    display.refresh_rate = ShownRate(dialog);
    const int vsync = dialog.vsync->currentIndex();
    if (vsync >= 0 && vsync < static_cast<int>(VSyncNames.size())) {
        display.vsync = static_cast<Settings::VSync>(vsync);
    }
    display.hdr = dialog.hdr->currentIndex() == 0;
    KeepLevel(Settings::HdrPeakLevels, dialog.hdr_peak->value(), display.hdr_peak_nits);
    KeepLevel(Settings::HdrPaperWhiteLevels, dialog.hdr_white->value(),
              display.hdr_paper_white_nits);
    return display;
}

// A size in MB as GB with at most one decimal.
std::string Gigabytes(u64 megabytes) {
    const u64 tenths = (megabytes * 10 + 512) / 1024;
    std::string text = std::to_string(tenths / 10);
    if (tenths % 10 != 0) {
        text += "." + std::to_string(tenths % 10);
    }
    return text + " GB";
}

// Auto names the GPU and its memory, or its share of RAM if it is integrated.
Phrase AutomaticStreaming() {
    const VideoCard card = FindVideoCard();
    if (card.integrated) {
        const u64 share = std::min(card.bytes + card.shared, Settings::RamShare(InstalledRam()));
        return {"Auto ({0} of RAM, {1})", {Gigabytes(share >> 20), card.name}};
    }
    if (card.bytes != 0) {
        return {"Auto ({0}, {1})", {Gigabytes(card.bytes >> 20), card.name}};
    }
    return "Auto";
}

// A strip of the game's picture with Kat's head left of the middle, and the logo where it is
// darkened to the right. The strip's pixels are those of a 1920 x 1080 picture.
QPixmap ComposeBanner(const Art& art, int width, int height, qreal ratio) {
    return Art::Render(width, height, ratio, [&](QPainter& painter) {
        const qreal scale = art.SplashWidth() / 1920.0;
        const qreal part_width = 1500.0 * scale;
        const qreal part_height = part_width * height / width;
        art.DrawSplash(painter, QRectF(0, 0, width, height),
                       {130.0 * scale, 465.0 * scale - part_height / 2.0, part_width, part_height});
        Art::Fade(painter, {width * 0.5, 0.0, width * 0.5, qreal(height)}, 170);
        const qreal logo_width = LogoHeight * art.LogoAspect();
        art.DrawLogo(painter, {width - LogoRight - logo_width, (height - LogoHeight) / 2.0,
                               logo_width, LogoHeight});
    });
}

// The place in page of a rectangle given in the dialog's client area, PageDrop lower.
QRect Place(const QWidget* page, int left, int top, int width, int height) {
    return {left - page->x(), top + PageDrop - page->y(), width, height};
}

QRect Place(const QWidget* page, const Area& area) {
    return Place(page, area.left, area.top, area.right - area.left, area.bottom - area.top);
}

QLabel* MakeLabel(Dialog& dialog, QWidget* page, const Phrase& text, Qt::Alignment alignment,
                  const QRect& place) {
    auto* const label = new QLabel{page};
    label->setGeometry(place);
    label->setAlignment(alignment | Qt::AlignAbsolute);
    if (!text.english.empty()) {
        SetText(dialog, label, text);
    }
    return label;
}

// A note of several lines, which wraps at the page's edge.
QLabel* MakeNote(Dialog& dialog, QWidget* page, const Phrase& text, const QRect& place) {
    QLabel* const note = MakeLabel(dialog, page, text, Qt::AlignLeft | Qt::AlignTop, place);
    note->setWordWrap(true);
    return note;
}

// A link opens in the browser.
void MakeLink(Dialog& dialog, QWidget* page, const Phrase& text, const QRect& place) {
    QLabel* const link = MakeLabel(dialog, page, text, Qt::AlignLeft | Qt::AlignTop, place);
    link->setTextFormat(Qt::RichText);
    link->setOpenExternalLinks(true);
    link->setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
}

QCheckBox* MakeCheck(Dialog& dialog, QWidget* page, const Phrase& text, const QRect& place) {
    auto* const check = new QCheckBox{page};
    check->setGeometry(place);
    SetText(dialog, check, text);
    return check;
}

// The check box of an extra by its name, which leaves the list of extras.
void MakeExtraCheck(Dialog& dialog, QWidget* page, std::string_view name, const QRect& place) {
    QCheckBox* const check = MakeCheck(dialog, page, name, place);
    const auto extra = std::ranges::find(dialog.extras, name, &GamePatches::Extra::name);
    if (extra != dialog.extras.end()) {
        dialog.extra_switches.emplace_back(check, std::move(*extra));
        dialog.extras.erase(extra);
    }
}

QComboBox* MakeCombo(QWidget* page, const QRect& place) {
    auto* const combo = new QComboBox{page};
    combo->setGeometry(place);
    combo->setMaxVisibleItems(ComboListRows);
    return combo;
}

QGroupBox* MakeGroup(Dialog& dialog, QWidget* page, const Phrase& text, const Area& area) {
    auto* const group = new QGroupBox{page};
    group->setGeometry(Place(page, area));
    SetText(dialog, group, text);
    return group;
}

// Enter presses the dialog's Ok wherever the focus is.
QPushButton* MakeButton(Dialog& dialog, QWidget* page, const Phrase& text, const Area& area) {
    auto* const button = new QPushButton{page};
    button->setGeometry(Place(page, area));
    button->setAutoDefault(false);
    SetText(dialog, button, text);
    return button;
}

// A label and its combo box in a row, at the Display tab's places.
QComboBox* MakeRow(Dialog& dialog, QWidget* page, const Phrase& text, int top,
                   QLabel** label = nullptr) {
    QLabel* const made = MakeLabel(dialog, page, text, Qt::AlignLeft | Qt::AlignVCenter,
                                   Place(page, LabelLeft, top, LabelWidth, ComboHeight));
    if (label != nullptr) {
        *label = made;
    }
    return MakeCombo(page, Place(page, ComboLeft, top, ComboWidth, ComboHeight));
}

// A label from left on and its text field in a row, which go into made.
QLineEdit* MakeField(Dialog& dialog, QWidget* page, const Phrase& text, int left, int top,
                     int width, std::vector<QWidget*>& made) {
    QLabel* const label = MakeLabel(dialog, page, text, Qt::AlignLeft | Qt::AlignVCenter,
                                    Place(page, left, top, ComboLeft - left, ComboHeight));
    auto* const field = new QLineEdit{page};
    field->setGeometry(Place(page, ComboLeft, top, width, ComboHeight));
    made.insert(made.end(), {label, field});
    return field;
}

// A slider between left and right with its label above it and its value at the label's right, as
// shown gives it. The three go into made if it is given.
QSlider* MakeSlider(Dialog& dialog, QWidget* page, const Phrase& text, int left, int right, int top,
                    int low, int high, const std::function<QString(int)>& shown,
                    int value_width = SliderValueWidth, std::vector<QWidget*>* made = nullptr) {
    QLabel* const label = MakeLabel(dialog, page, text, Qt::AlignLeft | Qt::AlignTop,
                                    Place(page, left, top, right - value_width - left, InfoHeight));
    QLabel* const value = MakeLabel(dialog, page, "", Qt::AlignRight | Qt::AlignTop,
                                    Place(page, right - value_width, top, value_width, InfoHeight));
    auto* const bar = new QSlider{Qt::Horizontal, page};
    bar->setGeometry(Place(page, left - SliderOverhang, top + SliderTop,
                           right - left + 2 * SliderOverhang, SliderHeight));
    bar->setRange(low, high);
    // A page is a fifth of the range, as a Windows slider's.
    bar->setPageStep(std::max((high - low) / 5, 1));
    const auto show = [value, shown](int position) { value->setText(shown(position)); };
    QObject::connect(bar, &QSlider::valueChanged, value, show);
    show(bar->value());
    if (made != nullptr) {
        made->insert(made->end(), {label, value, bar});
    }
    return bar;
}

QString Number(int value) {
    return QString::number(value);
}

QString Percent(int value) {
    return QString::number(value) + QLatin1Char('%');
}

QSlider* MakeSpeed(Dialog& dialog, QWidget* page, const Speed& speed) {
    QSlider* const bar = MakeSlider(dialog, page, speed.text, speed.area.left + GroupInset,
                                    speed.area.right - GroupInset, speed.top, speed.low, speed.high,
                                    speed.step == 1 ? Percent : Number);
    if (speed.step == 1) {
        bar->setPageStep(10);
    }
    return bar;
}

// Takes the same share of the space around its name from every tab when a language's names need
// more than the bar's width, which otherwise scrolls the last tabs out of sight.
void FitTabs(QTabBar* tab) {
    const auto lay_out = [tab](int taken) {
        tab->setProperty(TabSpaceTaken, taken);
        // The bar lays its tabs out again when its style changes.
        QEvent change{QEvent::StyleChange};
        QApplication::sendEvent(tab, &change);
    };
    lay_out(0);
    const int needed = tab->sizeHint().width();
    if (needed > tab->width()) {
        lay_out((needed - tab->width() + tab->count() - 1) / tab->count());
    }
}

// Shows every text again in the language in use.
void Retranslate(Dialog& dialog) {
    for (const auto& [control, text] : dialog.texts) {
        Apply(control, text.Shown());
    }
    for (const auto& [combo, items] : dialog.items) {
        for (size_t i = 0; i < items.size(); ++i) {
            combo->setItemText(static_cast<int>(i), items[i].Shown());
        }
    }
    for (size_t i = 0; i < PageCount; ++i) {
        dialog.tab->setTabText(static_cast<int>(i), Tr(PageNames[i]));
    }
    FitTabs(dialog.tab);
    for (size_t i = 0; i < dialog.extras.size(); ++i) {
        dialog.extras_list->item(static_cast<int>(i))->setText(Tr(dialog.extras[i].name));
    }
    ShowAutomaticPrompts(dialog);
    ShowTrophyList(dialog);
}

// Picks a console language in the Language list and shows the texts in it.
void ShowLanguage(Dialog& dialog, int language) {
    const auto listed = Language::Listed();
    const auto found = std::ranges::find(listed, language);
    if (found == listed.end()) {
        return;
    }
    dialog.language->setCurrentIndex(static_cast<int>(found - listed.begin()));
    if (language != Language::Current()) {
        Language::Use(language);
        Retranslate(dialog);
    }
}

// Tab order follows creation on every tab.
void BuildDisplay(Dialog& dialog, QWidget* page) {
    dialog.fullscreen = MakeCheck(dialog, page, "Fullscreen",
                                  Place(page, CheckLeft, FullscreenTop, CheckWidth, CheckHeight));
    dialog.exclusive = MakeCheck(dialog, page, "Exclusive Fullscreen",
                                 Place(page, CheckLeft, ExclusiveTop, CheckWidth, CheckHeight));
    dialog.monitor = MakeRow(dialog, page, "Monitor", MonitorTop);
    dialog.resolution =
        MakeRow(dialog, page, "Monitor Resolution", ResolutionTop, &dialog.resolution_label);
    dialog.refresh = MakeRow(dialog, page, "Refresh Rate", RefreshTop, &dialog.refresh_label);
    dialog.vsync = MakeRow(dialog, page, "VSync", VSyncTop);
    dialog.frame_rate = MakeRow(dialog, page, "FPS Cap", FrameRateTop);
    dialog.aspect = MakeRow(dialog, page, "Aspect Ratio", AspectTop);
    dialog.render_size = MakeRow(dialog, page, "Render Resolution", RenderSizeTop);
    dialog.upscaler = MakeRow(dialog, page, "Upscaler", UpscalerTop);
    dialog.upscale_quality =
        MakeRow(dialog, page, "Upscaler Quality", UpscaleQualityTop, &dialog.upscale_quality_label);
    const int right = ComboLeft + ComboWidth;
    dialog.upscale_sharpening =
        MakeSlider(dialog, page, "Upscaler Sharpening", LabelLeft, right, UpscaleSharpeningTop, 0,
                   static_cast<int>(Settings::UpscaleSharpeningLevels.size()) - 1, [](int level) {
                       return Percent(static_cast<int>(Settings::UpscaleSharpeningLevels[level]));
                   });
    dialog.frame_generation = MakeRow(dialog, page, "Frame Generation", FrameGenerationTop);
    dialog.low_latency = MakeRow(dialog, page, "Low Latency", LowLatencyTop);
    dialog.menu_style = MakeRow(dialog, page, "Menu Style", MenuStyleTop);
    dialog.language = MakeRow(dialog, page, "Language", LanguageTop);
    dialog.volume =
        MakeSlider(dialog, page, "Volume", LabelLeft, right, VolumeTop, 0, MaxVolume, Percent);
    dialog.audio_backend = MakeRow(dialog, page, "Audio Backend", AudioBackendTop);
    dialog.hdr = MakeRow(dialog, page, "HDR", HdrTop);
    const auto nits = [&](const Phrase& text, int top, std::span<const u32> levels) {
        return MakeSlider(
            dialog, page, text, LabelLeft, right, top, 0, static_cast<int>(levels.size()) - 1,
            [levels](int level) {
                return QString::number(levels[level]) + QStringLiteral(" nits");
            },
            NitValueWidth, &dialog.hdr_controls);
    };
    dialog.hdr_peak = nits("HDR Peak Brightness", HdrPeakTop, Settings::HdrPeakLevels);
    dialog.hdr_white = nits("HDR Paper White", HdrWhiteTop, Settings::HdrPaperWhiteLevels);
    dialog.crash_catcher = MakeRow(dialog, page, "GPU Crash Catcher", CrashCatcherTop);
    dialog.audio_device = MakeRow(dialog, page, "Audio Device", AudioDeviceTop);
    dialog.pad_speaker_device = MakeRow(dialog, page, "DS4 Speaker Device", PadSpeakerDeviceTop);
}

// A frame in the grey of the buttons' and tabs' edges, which Fusion draws 140% darker than the
// window.
void MakeBox(QWidget* page, const Area& area) {
    auto* const box = new QFrame{page};
    box->setFrameStyle(QFrame::Box | QFrame::Plain);
    QPalette edge = box->palette();
    edge.setColor(QPalette::WindowText, edge.color(QPalette::Window).darker(140));
    box->setPalette(edge);
    box->setGeometry(Place(page, area));
}

void BuildGraphics(Dialog& dialog, QWidget* page) {
    const auto add_choice = [&](const Phrase& text, int top) {
        MakeLabel(dialog, page, text, Qt::AlignLeft | Qt::AlignVCenter,
                  Place(page, LabelLeft, top, ChoiceLabelWidth, ComboHeight));
        return MakeCombo(page, Place(page, ChoiceLeft, top, ChoiceWidth, ComboHeight));
    };
    dialog.preset = add_choice("Preset", PresetTop);
    for (const Settings::Preset& preset : Settings::Presets) {
        AddText(dialog, dialog.preset, preset.name);
    }
    AddText(dialog, dialog.preset, "Custom");
    for (size_t i = 0; i < GraphicsRows.size(); ++i) {
        const GraphicsRow& row = GraphicsRows[i];
        dialog.graphics[i] = add_choice(row.text, PassTop + static_cast<int>(i) * PassStep);
        AddTexts(dialog, dialog.graphics[i], row.choices);
        if (row.choices.data() == TextureStreamingChoices.data()) {
            const Phrase automatic = AutomaticStreaming();
            dialog.graphics[i]->setItemText(0, automatic.Shown());
            dialog.items[dialog.graphics[i]].front() = automatic;
            dialog.graphics[i]->view()->setMinimumWidth(TextureStreamingListWidth);
        }
    }
    const auto place = [&](int top, size_t row) {
        return Place(page, SwitchLeft, top + static_cast<int>(row) * SwitchStep, SwitchWidth,
                     CheckHeight);
    };
    for (size_t i = 0; i < GraphicsSwitches.size(); ++i) {
        dialog.graphics_switches[i] =
            MakeCheck(dialog, page, GraphicsSwitches[i].text, place(PassTop, i));
    }
    MakeBox(page, HudBox);
    for (size_t i = 0; i < HudSwitches.size(); ++i) {
        MakeExtraCheck(dialog, page, HudSwitches[i], place(HudBox.top + HudInset, i));
    }
    MakeNote(dialog, page,
             "Steam Deck also sets Aspect Ratio to 16:10, Render Resolution to 720p (1280 x 800) "
             "and VSync to Off on the Display tab, and Swap Gyro Yaw/Roll and Invert Gyro Yaw on "
             "the Controller tab. Changing a choice makes the preset Custom. With Texture "
             "Streaming below the GPU's memory, textures keep fewer mip levels: first those not "
             "drawn for a while, then the largest.",
             Place(page, LabelLeft, GraphicsNoteTop, ContentRight - LabelLeft, 7 * InfoHeight));
}

void BuildController(Dialog& dialog, QWidget* page) {
    MakeGroup(dialog, page, "Controller", ControllerGroup);
    for (size_t i = 0; i < Toggles.size(); ++i) {
        const int top = ToggleTop + static_cast<int>(i) * ToggleStep;
        dialog.toggles[i] = MakeCheck(
            dialog, page, Toggles[i].text,
            Place(page, ControllerGroup.left + GroupInset, top,
                  ControllerGroup.right - ControllerGroup.left - 2 * GroupInset, CheckHeight));
    }
    dialog.gyro_deadzone =
        MakeSlider(dialog, page, "Gyro Deadzone", ControllerGroup.left + GroupInset,
                   ControllerGroup.right - GroupInset, GyroDeadzoneTop, 0, MaxGyroDeadzone,
                   [](int value) { return QString::number(value) + QStringLiteral("\u00b0/s"); });
    const int pad_left = ActivePadGroup.left + GroupInset;
    const int pad_width = ActivePadGroup.right - GroupInset - pad_left;
    const auto add_info = [&](int top) {
        return MakeLabel(dialog, page, "", Qt::AlignLeft | Qt::AlignTop,
                         Place(page, pad_left, top, pad_width, InfoHeight));
    };
    MakeGroup(dialog, page, "Active Gamepad", ActivePadGroup);
    dialog.active_pad = MakeCombo(page, Place(page, pad_left, PadTop, pad_width, ComboHeight));
    dialog.active_pad_id = add_info(PadIdTop);
    MakeGroup(dialog, page, "Default Gamepad", DefaultPadGroup);
    dialog.default_pad_name = add_info(DefaultPadNameTop);
    dialog.default_pad_id = add_info(DefaultPadIdTop);
    dialog.set_default_pad =
        MakeButton(dialog, page, "Set Active Gamepad as Default", SetDefaultPadButton);
    QPushButton* const remove_default_pad =
        MakeButton(dialog, page, "Remove Default Gamepad", RemoveDefaultPadButton);
    for (size_t i = 0; i < Sticks.size(); ++i) {
        const Stick& stick = Sticks[i];
        MakeGroup(dialog, page, stick.text, stick.area);
        for (size_t j = 0; j < stick.sliders.size(); ++j) {
            const Slider& slider = stick.sliders[j];
            dialog.deadzone_bars[i][j] = MakeSlider(
                dialog, page, slider.text, stick.area.left + GroupInset,
                stick.area.right - GroupInset, slider.top, slider.low, slider.high, Number);
        }
        if (i < FirstTrigger) {
            continue;
        }
        QSlider* const low = dialog.deadzone_bars[i][0];
        QSlider* const high = dialog.deadzone_bars[i][1];
        QObject::connect(low, &QSlider::valueChanged, high,
                         [high](int value) { high->setValue(std::max(high->value(), value + 1)); });
        QObject::connect(high, &QSlider::valueChanged, low,
                         [low](int value) { low->setValue(std::min(low->value(), value - 1)); });
    }
    MakeGroup(dialog, page, "Controller Sensitivity", SensitivityGroup);
    for (size_t i = FirstSpecialSpeed; i < Speeds.size(); ++i) {
        dialog.speed_bars[i] = MakeSpeed(dialog, page, Speeds[i]);
    }
    dialog.slide_motion = MakeCheck(
        dialog, page, "Gravity Slide Motion Steering",
        Place(page, SensitivityGroup.left + GroupInset, SlideMotionTop,
              SensitivityGroup.right - SensitivityGroup.left - 2 * GroupInset, CheckHeight));
    dialog.pad_prompts = MakeRow(dialog, page, "Button Prompts", PadPromptsTop);
    QPushButton* const pad_bindings =
        MakeButton(dialog, page, "Button Bindings...", PadBindingsButton);
    QPushButton* const pad_test =
        MakeButton(dialog, page, "Test Controller Input...", PadTestButton);

    QObject::connect(dialog.active_pad, &QComboBox::activated, dialog.window, [&dialog] {
        dialog.pad_picked = true;
        ShowActivePadId(dialog);
    });
    QObject::connect(dialog.set_default_pad, &QPushButton::clicked, dialog.window, [&dialog] {
        const int pad = dialog.active_pad->currentIndex();
        if (pad >= 0 && pad < static_cast<int>(dialog.pads.size())) {
            dialog.default_pad = dialog.pads[pad].guid;
            ShowDefaultPad(dialog);
        }
    });
    QObject::connect(remove_default_pad, &QPushButton::clicked, dialog.window, [&dialog] {
        dialog.default_pad.clear();
        ShowDefaultPad(dialog);
    });
    // The test starts on the active gamepad, and its sound plays on the Display tab's choices.
    QObject::connect(pad_test, &QPushButton::clicked, dialog.window, [&dialog] {
        const int pad = dialog.active_pad->currentIndex();
        const bool listed = pad >= 0 && pad < static_cast<int>(dialog.pads.size());
        TestPad(dialog.window, listed ? dialog.pads[pad].guid : std::string{},
                PromptsChoice(dialog), static_cast<u32>(dialog.audio_backend->currentIndex()),
                dialog.audio_devices[dialog.pad_speaker_device->currentIndex()]);
    });
    QObject::connect(pad_bindings, &QPushButton::clicked, dialog.window, [&dialog] {
        const Input::PadBindings::Map buttons = dialog.pad_bindings
                                                    ? *dialog.pad_bindings
                                                    : Input::PadBindings::Read(dialog.input_config);
        if (auto edited =
                EditPadBindings(dialog.window, buttons, dialog.paddles, PadNamesLayout(dialog))) {
            dialog.pad_bindings = std::move(edited);
        }
    });
}

void BuildMouse(Dialog& dialog, QWidget* page) {
    const int width = ContentRight - LabelLeft;
    MakeGroup(dialog, page, "On Foot Camera", FootGroup);
    MakeGroup(dialog, page, "Gravity Shift Camera", ShiftGroup);
    for (size_t i = 0; i < FirstSpecialSpeed; ++i) {
        dialog.speed_bars[i] = MakeSpeed(dialog, page, Speeds[i]);
    }
    // In line with the camera groups' sliders above it.
    dialog.mouse_dpi =
        MakeSlider(dialog, page, "Mouse DPI", LabelLeft + GroupInset, ContentRight - GroupInset,
                   MouseDpiTop, MinMouseDpi, MaxMouseDpi, Percent);
    dialog.mouse_dpi->setPageStep(25);
    dialog.prompts = MakeRow(dialog, page, "Button Prompts", PromptsTop);
    MakeNote(dialog, page,
             "The mouse turns the camera. Automatic follows the controller of player 1, "
             "or the keyboard when none is connected.",
             Place(page, LabelLeft, MouseNoteTop, width, 3 * InfoHeight));
    dialog.touch_swipe_box = MakeCheck(dialog, page, "Touchscreen to Touch Pad Swipes",
                                       Place(page, LabelLeft, TouchSwipeTop, width, CheckHeight));
    MakeNote(dialog, page,
             "Turns off mouse camera control. Touches and left-button drags become touch pad "
             "swipes, and the cursor stays free.",
             Place(page, LabelLeft, TouchSwipeNoteTop, width, 2 * InfoHeight));
    QPushButton* const key_bindings =
        MakeButton(dialog, page, "Key Bindings...", KeyBindingsButton);
    QObject::connect(key_bindings, &QPushButton::clicked, dialog.window, [&dialog] {
        const KeyBindings keys =
            dialog.key_bindings ? *dialog.key_bindings : ReadKeyBindings(dialog.input_config);
        if (auto edited = EditKeyBindings(dialog.window, keys, dialog.hotkeys)) {
            dialog.key_bindings = std::move(edited);
        }
    });
}

void BuildOnline(Dialog& dialog, QWidget* page) {
    MakeLink(dialog, page,
             Phrase{"Sign up for shadNet: <a href=\"{0}\">{0}</a>",
                    {std::string(GamePatches::ShadNetSignUp)}},
             Place(page, LabelLeft, FullscreenTop, ContentRight - LabelLeft, CheckHeight));
    dialog.online_id = MakeField(dialog, page, "Online ID", LabelLeft, OnlineIdTop, ComboWidth,
                                 dialog.account_controls);
    dialog.password = MakeField(dialog, page, "Password", LabelLeft, PasswordTop, ComboWidth,
                                dialog.account_controls);
    dialog.password->setEchoMode(QLineEdit::Password);

    dialog.more_settings = MakeButton(dialog, page, "More Settings", MoreSettingsButton);
    const int left = ProxyGroup.left + GroupInset;
    dialog.more_controls.push_back(MakeGroup(dialog, page, "SOCKS5 Proxy", ProxyGroup));
    const auto field = [&](std::string_view text, int top, int width = ComboWidth) {
        return MakeField(dialog, page, text, left, top, width, dialog.more_controls);
    };
    dialog.proxy_host = field("Host", ProxyHostTop);
    dialog.proxy_port = field("Port", ProxyPortTop, ProxyPortWidth);
    dialog.proxy_port->setMaxLength(5);
    dialog.proxy_port->setValidator(new QRegularExpressionValidator{
        QRegularExpression{QStringLiteral("[0-9]*")}, dialog.proxy_port});
    dialog.proxy_username = field("Username", ProxyUsernameTop);
    dialog.proxy_password = field("Password", ProxyPasswordTop);
    dialog.proxy_password->setEchoMode(QLineEdit::Password);
    for (QLineEdit* const text :
         {dialog.proxy_host, dialog.proxy_username, dialog.proxy_password}) {
        text->setMaxLength(static_cast<int>(Settings::ProxyTextLongest));
    }
    dialog.more_controls.push_back(MakeNote(
        dialog, page,
        "Online play connects through this proxy. Leave Host empty to connect directly.",
        Place(page, left, ProxyNoteTop, ProxyGroup.right - GroupInset - left, ProxyNoteHeight)));
    QObject::connect(dialog.more_settings, &QPushButton::clicked, dialog.window, [&dialog] {
        ShowMoreSettings(dialog, dialog.more_controls.front()->isHidden());
    });
}

void BuildTrophies(Dialog& dialog, QWidget* page) {
    const int width = ContentRight - LabelLeft;
    MakeLink(dialog, page,
             Phrase{"Sign in to <a href=\"{0}\">shadNet Trophies</a> to view your trophies.",
                    {std::string(GamePatches::ShadNetTrophies)}},
             Place(page, LabelLeft, FullscreenTop, width, CheckHeight));
    MakeExtraCheck(dialog, page, TrophyPopups,
                   Place(page, LabelLeft, TrophyPopupsTop, CheckWidth, CheckHeight));
    QPushButton* const viewer = MakeButton(dialog, page, "View Trophies...", TrophyViewerButton);
    QObject::connect(viewer, &QPushButton::clicked, dialog.window, [&dialog] {
        Trophies::Extract();
        ShowTrophies(dialog.window);
    });
    MakeLabel(dialog, page, "Trophy List in Game", Qt::AlignLeft | Qt::AlignTop,
              Place(page, LabelLeft, TrophyListTop, width, CheckHeight));
    const auto add_row = [&](std::string_view label, std::string_view change_text,
                             std::string_view clear_text, int top, bool pad) {
        MakeLabel(dialog, page, label, Qt::AlignLeft | Qt::AlignVCenter,
                  Place(page, LabelLeft, top, LabelWidth, ComboHeight));
        QLabel* const inputs =
            MakeLabel(dialog, page, "", Qt::AlignCenter,
                      Place(page, ComboLeft, top, TrophyInputsWidth, ComboHeight));
        inputs->setFrameStyle(QFrame::Panel | QFrame::Sunken);
        dialog.trophy_inputs[pad] = inputs;
        QPushButton* const change = MakeButton(
            dialog, page, change_text,
            {TrophyChangeLeft, top, TrophyChangeLeft + TrophyChangeWidth, top + ComboHeight});
        QPushButton* const clear = MakeButton(
            dialog, page, clear_text,
            {TrophyClearLeft, top, TrophyClearLeft + TrophyClearWidth, top + ComboHeight});
        QObject::connect(change, &QPushButton::clicked, dialog.window,
                         [&dialog, pad] { ChangeTrophyInputs(dialog, pad); });
        QObject::connect(clear, &QPushButton::clicked, dialog.window, [&dialog, pad] {
            (pad ? dialog.trophy_buttons : dialog.hotkeys[Input::TrophyListHotkey]).clear();
            ShowTrophyList(dialog);
        });
    };
    add_row("Keyboard", "Change Key...", "Clear Key", TrophyKeysTop, false);
    add_row("Controller", "Change Button...", "Clear Button", TrophyButtonsTop, true);
}

// Made after the pages with a check box of an extra, which leaves the list of extras.
void BuildExtras(Dialog& dialog, QWidget* page) {
    MakeGroup(dialog, page, "Screenshots", ScreenshotGroup);
    MakeExtraCheck(dialog, page, ScreenshotPopup,
                   Place(page, ScreenshotGroup.left + GroupInset, ScreenshotPopupTop,
                         ScreenshotGroup.right - ScreenshotGroup.left - 2 * GroupInset,
                         CheckHeight));
    dialog.extras_list = new QListWidget{page};
    dialog.extras_list->setGeometry(Place(page, ExtrasList));
    for (const GamePatches::Extra& extra : dialog.extras) {
        auto* const item = new QListWidgetItem{Tr(extra.name), dialog.extras_list};
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(Qt::Unchecked);
        item->setSizeHint({0, ExtraHeight});
    }
}

// An archive's line in a whole read: its share read so far, or its answer.
Phrase VerifyLine(const GameCheck::WholeArchive& archive) {
    using State = GameCheck::WholeArchive::State;
    switch (archive.state) {
    case State::Reading:
        return {"{0}: {1}%", {archive.name, std::to_string(archive.read * 100 / archive.size)}};
    case State::Good:
        return {"{0}: good", {archive.name}};
    case State::Differs:
        return {"{0}: differs from a good dump", {archive.name}};
    case State::NoReference:
        return {"{0}: no reference for this title", {archive.name}};
    case State::Unread:
        return {"{0}: could not be read", {archive.name}};
    default:
        return "";
    }
}

void ShowWholeRead(Dialog& dialog, const std::vector<GameCheck::WholeArchive>& archives) {
    for (int i = 0; i < VerifyRows; ++i) {
        SetText(dialog, dialog.verify_rows[i], VerifyLine(archives[i]));
    }
}

// Reads the game's archives whole behind a window with a progress bar, whose Cancel ends the read,
// and tells the answers in a box. The page's lines keep them.
void VerifyGameFiles(Dialog& dialog) {
    using State = GameCheck::WholeArchive::State;
    const std::unique_ptr<GameCheck::WholeRead> read = GameCheck::StartWholeRead();
    std::vector<GameCheck::WholeArchive> archives = read->Read();
    ShowWholeRead(dialog, archives);
    QProgressDialog progress{Tr("Verifying the game's files..."), Tr("Cancel"), 0, 100,
                             dialog.window};
    progress.setWindowTitle(Tr("Verify Game Files"));
    progress.setFont(DialogFont());
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(0);
    progress.setAutoClose(false);
    progress.setAutoReset(false);
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, &progress, [&] {
        archives = read->Read();
        ShowWholeRead(dialog, archives);
        progress.setValue(static_cast<int>(GameCheck::ReadShare(archives) * 100));
        if (GameCheck::Answered(archives)) {
            progress.accept();
        }
    });
    timer.start(200);
    progress.exec();
    timer.stop();
    if (!GameCheck::Answered(archives)) {
        // The archive that Cancel stopped loses its line.
        for (GameCheck::WholeArchive& archive : archives) {
            if (archive.state == State::Reading) {
                archive.state = State::Waiting;
            }
        }
        ShowWholeRead(dialog, archives);
        return;
    }
    QStringList lines;
    for (const GameCheck::WholeArchive& archive : archives) {
        lines << VerifyLine(archive).Shown();
    }
    const bool bad = std::ranges::any_of(archives, [](const auto& archive) {
        return archive.state == State::Differs || archive.state == State::Unread;
    });
    if (bad) {
        QMessageBox::warning(dialog.window, Tr("Verify Game Files"), lines.join('\n'));
    } else {
        QMessageBox::information(dialog.window, Tr("Verify Game Files"), lines.join('\n'));
    }
}

void BuildPaths(Dialog& dialog, QWidget* page) {
    const int left = GameFolderGroup.left + GroupInset;
    const int right = GameFolderGroup.right - GroupInset;
    MakeGroup(dialog, page, "Game Folder", GameFolderGroup);
    dialog.game_folder = new QLineEdit{page};
    dialog.game_folder->setGeometry(
        Place(page, left, GameFolderTop, BrowseButton.left - 8 - left, ComboHeight));
    dialog.game_folder->setReadOnly(true);
    QPushButton* const browse = MakeButton(dialog, page, "Browse...", BrowseButton);
    MakeGroup(dialog, page, "User Data Folder", UserFolderGroup);
    // Each mode's folder is under its name, cut in the middle when it is too long for the line.
    const auto make_mode = [&](const Phrase& name, int top, const std::filesystem::path& folder) {
        auto* const mode = new QRadioButton{page};
        mode->setGeometry(Place(page, left, top, right - left, CheckHeight));
        SetText(dialog, mode, name);
        QLabel* const path = MakeLabel(dialog, page, "", Qt::AlignLeft | Qt::AlignTop,
                                       Place(page, left + FolderPathInset, top + FolderPathDrop,
                                             right - left - FolderPathInset, InfoHeight));
        path->setText(
            path->fontMetrics().elidedText(Shown(folder), Qt::ElideMiddle, path->width()));
        path->setToolTip(Shown(folder));
        return mode;
    };
    dialog.portable_folder = make_mode(
        "Portable", PortableTop, Common::FS::GetExecutableDirectory() / Common::FS::PORTABLE_DIR);
    dialog.global_folder = make_mode("Global", GlobalTop, Common::FS::GetGlobalUserFolder());
    MakeLabel(dialog, page, "The launcher restarts when Ok saves a change on this tab.",
              Qt::AlignLeft | Qt::AlignTop,
              Place(page, LabelLeft, PathsNoteTop, right - LabelLeft, InfoHeight));
    QPushButton* const import_save =
        MakeButton(dialog, page, "Import Save from shadPS4 or GR2fork", ImportSaveButton);
    QPushButton* const import_trophies =
        MakeButton(dialog, page, "Import Trophies from shadPS4 or GR2fork", ImportTrophiesButton);
    MakeGroup(dialog, page, "Game Files", VerifyGroup);
    dialog.verify = MakeButton(dialog, page, "Verify Game Files", VerifyButton);
    const bool loose_files = GameCheck::LooseFiles();
    MakeNote(dialog, page,
             loose_files ? "A dump of loose files is not compared."
                         : "Reads the game's five archives in full and compares them with a good "
                           "dump. This takes a few minutes.",
             Place(page, VerifyNoteLeft, VerifyNoteTop, right - VerifyNoteLeft, 2 * InfoHeight));
    for (int row = 0; row < VerifyRows; ++row) {
        dialog.verify_rows[row] = MakeLabel(
            dialog, page, "", Qt::AlignLeft | Qt::AlignTop,
            Place(page, left, VerifyRowTop + row * VerifyRowHeight, right - left, VerifyRowHeight));
    }
    QObject::connect(dialog.verify, &QPushButton::clicked, dialog.window,
                     [&dialog] { VerifyGameFiles(dialog); });
    ShowPaths(dialog, PortSettings.GetGameDirectory(),
              Common::FS::GetUserFolderMode() == Common::FS::UserFolderMode::Global);
    QObject::connect(browse, &QPushButton::clicked, dialog.window, [&dialog] {
        const QString folder = QFileDialog::getExistingDirectory(
            dialog.window, Tr("Choose the folder that holds your game and its update"),
            dialog.game_folder->text());
        if (folder.isEmpty()) {
            return;
        }
        if (!GameCheck::HoldsGame(PathOf(folder))) {
            QMessageBox::warning(dialog.window, Tr("Game Folder"),
                                 Tr("No game or update was found in\n{0}", {folder.toStdString()}));
            return;
        }
        dialog.game_folder->setText(folder);
        EnableVerify(dialog);
    });
    QObject::connect(import_save, &QPushButton::clicked, dialog.window,
                     [&dialog] { ImportSave(dialog); });
    QObject::connect(import_trophies, &QPushButton::clicked, dialog.window,
                     [&dialog] { ImportTrophies(dialog); });
}

// Ok saves everything the dialog shows.
void Save(Dialog& dialog) {
    dialog.values = ReadGraphics(dialog);
    dialog.values.display = Read(dialog);
    dialog.values.proxy = ReadProxy(dialog);
    Settings::Set(dialog.values);
    // The game starts in the language the launcher shows; SaveController saves it, the audio
    // backend and devices and the volume.
    PortSettings.SetConsoleLanguage(Language::Current());
    PortSettings.SetVolumeSlider(dialog.volume->value());
    const u32 audio_backend = static_cast<u32>(dialog.audio_backend->currentIndex());
    PortSettings.SetAudioBackend(audio_backend);
    AudioDevices::Set(audio_backend,
                      {dialog.audio_devices[dialog.audio_device->currentIndex()],
                       dialog.audio_devices[dialog.pad_speaker_device->currentIndex()]});
    dialog.restart = SavePaths(dialog);
    SaveOnline(dialog);
    SaveController(dialog);
    if (dialog.key_bindings && !SaveKeyBindings(dialog.input_config, *dialog.key_bindings)) {
        Tell(dialog, "The key bindings could not be saved.", "Key Bindings");
    }
    if (dialog.pad_bindings &&
        !Input::PadBindings::Save(dialog.input_config, *dialog.pad_bindings)) {
        Tell(dialog, "The button bindings could not be saved.", "Button Bindings");
    }
    if (!SaveHotkeys(dialog)) {
        Tell(dialog, "The input config could not be saved.", "Key Bindings");
    }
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
    dialog.volume->setValue(GeneralSettings{}.volume_slider.value);
    ShowGraphics(dialog, Settings::Values{});
    for (size_t i = 0; i < Toggles.size(); ++i) {
        dialog.toggles[i]->setChecked(Toggles[i].fallback);
    }
    dialog.gyro_deadzone->setValue(InputSettings{}.gyro_deadzone.value);
    dialog.mouse_dpi->setValue(InputSettings{}.mouse_dpi.value);
    for (size_t i = 0; i < Speeds.size(); ++i) {
        dialog.speed_bars[i]->setValue(100 / Speeds[i].step);
    }
    ShowDeadzones(dialog, DefaultDeadzones());
    dialog.paddles = {};
    dialog.touch_swipe_box->setChecked(false);
    dialog.key_bindings = DefaultKeyBindings();
    dialog.pad_bindings = Input::PadBindings::Defaults();
    dialog.hotkeys = DefaultHotkeys();
    dialog.trophy_buttons = Compact(Input::TrophyListButtonsDefault);
    ShowTrophyList(dialog);
    ShowLanguage(dialog, GeneralSettings{}.console_language.value);
    // Another user folder holds other saves, so its mode is no setting to reset.
    ShowPaths(dialog, {}, dialog.global_folder->isChecked());
}

void FillLists(Dialog& dialog) {
    dialog.monitors = ListMonitors();
    for (const Monitor& monitor : dialog.monitors) {
        AddText(dialog, dialog.monitor, monitor.label);
    }
    AddTexts(dialog, dialog.vsync, VSyncNames);
    AddTexts(dialog, dialog.hdr, SwitchChoices);
    AddTexts(dialog, dialog.crash_catcher, SwitchChoices);
    for (const GamePatches::FrameRate& rate : GamePatches::FrameRates) {
        AddText(dialog, dialog.frame_rate, std::to_string(rate.fps) + " FPS");
    }
    for (const GamePatches::Aspect& aspect : GamePatches::Aspects) {
        AddText(dialog, dialog.aspect, aspect.name);
    }
    AddTexts(dialog, dialog.upscaler, UpscalerChoices);
    AddTexts(dialog, dialog.frame_generation, FrameGenerationChoices);
    AddTexts(dialog, dialog.low_latency, LowLatencyChoices);
    // The keys and a controller pass over the entries the GPU does not run, which are grey.
    const auto offer = [](QComboBox* combo, auto last) {
        const auto* const entries = qobject_cast<QStandardItemModel*>(combo->model());
        for (int i = 0; i <= static_cast<int>(last); ++i) {
            entries->item(i)->setEnabled(DetectedGpu().Runs(static_cast<decltype(last)>(i)));
        }
    };
    offer(dialog.upscaler, Settings::Upscaler::Fsr1);
    offer(dialog.frame_generation, Settings::FrameGeneration::Fsr316);
    offer(dialog.low_latency, Settings::LowLatency::Universal);
    AddText(dialog, dialog.menu_style, "Original");
    AddText(dialog, dialog.menu_style, "Remastered");
    for (const auto& [name, prompts] : PromptChoices) {
        if (prompts != KeyboardPrompts || PromptPacks::IsBuiltIn(prompts)) {
            AddText(dialog, dialog.prompts, name);
            AddText(dialog, dialog.pad_prompts, name);
        }
    }
    for (const std::string_view name : AudioDevices::Backends) {
        AddText(dialog, dialog.audio_backend, name);
    }
    // Each language is named in itself, whatever the language in use.
    for (const int language : Language::Listed()) {
        AddText(dialog, dialog.language, Phrase{"{0}", {Language::Name(language)}});
    }
}

void ShowSaved(Dialog& dialog) {
    ShowLanguage(dialog, Language::Current());
    Show(dialog, dialog.values.display);
    ShowGame(dialog, dialog.values.game);
    const u32 audio_backend = AudioDevices::Backend();
    ShowAudioBackend(dialog, audio_backend, AudioDevices::Get(audio_backend));
    dialog.volume->setValue(PortSettings.GetVolumeSlider());
    ShowGraphics(dialog, dialog.values);
    ShowController(dialog);
    ShowTrophyList(dialog);
    ShowOnline(dialog);
    ShowProxy(dialog, dialog.values.proxy);
}

void ConnectControls(Dialog& dialog) {
    QDialog* const window = dialog.window;
    QObject::connect(dialog.tab, &QTabBar::currentChanged, window, [&dialog](int shown) {
        if (shown == ControllerPage) {
            ShowPads(dialog);
        }
        if (shown == ControllerPage || shown == MousePage) {
            ShowAutomaticPrompts(dialog);
        }
        if (shown == TrophiesPage) {
            ShowTrophyList(dialog);
        }
        for (size_t i = 0; i < PageCount; ++i) {
            dialog.pages[i]->setVisible(static_cast<int>(i) == shown);
        }
    });
    for (QCheckBox* const check : {dialog.fullscreen, dialog.exclusive}) {
        QObject::connect(check, &QCheckBox::clicked, window, [&dialog] { UpdateEnabled(dialog); });
    }
    QObject::connect(dialog.hdr, &QComboBox::activated, window,
                     [&dialog] { UpdateEnabled(dialog); });
    // Both tabs show the one button prompts setting.
    QObject::connect(dialog.prompts, &QComboBox::activated, dialog.pad_prompts,
                     &QComboBox::setCurrentIndex);
    QObject::connect(dialog.pad_prompts, &QComboBox::activated, dialog.prompts,
                     &QComboBox::setCurrentIndex);
    QObject::connect(dialog.monitor, &QComboBox::activated, window, [&dialog](int monitor) {
        const Settings::Display shown = Read(dialog);
        if (monitor >= 0 && monitor < static_cast<int>(dialog.monitors.size())) {
            dialog.modes = ListModes(dialog.monitors[monitor].id);
        }
        FillResolutions(dialog, shown);
        FillRates(dialog, shown.refresh_rate);
        FillRenderSizes(dialog, dialog.render_size->currentIndex());
    });
    QObject::connect(dialog.resolution, &QComboBox::activated, window,
                     [&dialog] { FillRates(dialog, ShownRate(dialog)); });
    QObject::connect(dialog.aspect, &QComboBox::activated, window, [&dialog] {
        FillRenderSizes(dialog, dialog.render_size->currentIndex());
        ShowPreset(dialog);
    });
    QObject::connect(dialog.render_size, &QComboBox::activated, window, [&dialog] {
        ShowUpscaleSizes(dialog);
        ShowPreset(dialog);
    });
    QObject::connect(dialog.upscaler, &QComboBox::activated, window, [&dialog](int chosen) {
        dialog.values.graphics.upscaler = static_cast<Settings::Upscaler>(chosen);
        ShowUpscaleSizes(dialog);
    });
    QObject::connect(dialog.frame_generation, &QComboBox::activated, window, [&dialog](int chosen) {
        dialog.values.graphics.frame_generation = static_cast<Settings::FrameGeneration>(chosen);
    });
    QObject::connect(dialog.low_latency, &QComboBox::activated, window, [&dialog](int chosen) {
        dialog.values.graphics.low_latency = static_cast<Settings::LowLatency>(chosen);
    });
    for (QComboBox* const combo : dialog.graphics) {
        QObject::connect(combo, &QComboBox::activated, window, [&dialog] { ShowPreset(dialog); });
    }
    for (QCheckBox* const check : dialog.graphics_switches) {
        QObject::connect(check, &QCheckBox::clicked, window, [&dialog] { ShowPreset(dialog); });
    }
    QObject::connect(dialog.preset, &QComboBox::activated, window,
                     [&dialog](int index) { ApplyPreset(dialog, index); });
    QObject::connect(dialog.language, &QComboBox::activated, window, [&dialog](int chosen) {
        const auto listed = Language::Listed();
        if (chosen >= 0 && chosen < static_cast<int>(listed.size())) {
            ShowLanguage(dialog, listed[chosen]);
        }
    });
    QObject::connect(dialog.audio_backend, &QComboBox::activated, window, [&dialog](int chosen) {
        // Picking the shown one again must not bring back the saved devices.
        const u32 backend = static_cast<u32>(chosen);
        if (backend != dialog.shown_backend) {
            ShowAudioBackend(dialog, backend, AudioDevices::Get(backend));
        }
    });
}

void Build(Dialog& dialog) {
    QDialog* const window = dialog.window;
    // The window stretches down, up to the height that shows the longest page whole.
    window->setFixedWidth(ClientWidth);
    window->setMinimumHeight(ClientHeight);
    window->resize(ClientWidth, ClientHeight);
    int tallest = ClientHeight;
    window->setFont(DialogFont());
    SetText(dialog, window, "Gravity Rush Remastered - Setup");

    auto* const banner = new QLabel{window};
    banner->setGeometry(0, 0, ClientWidth, BannerHeight);
    banner->setPixmap(
        ComposeBanner(*dialog.art, ClientWidth, BannerHeight, window->devicePixelRatioF()));

    // The tabs sit on the frame that holds the pages, as a tab control's do.
    dialog.tab = new QTabBar{window};
    dialog.tab->setExpanding(false);
    dialog.tab->setUsesScrollButtons(true);
    for (const std::string_view name : PageNames) {
        dialog.tab->addTab(Tr(name));
    }
    const int tab_width = TabArea.right - TabArea.left;
    const int tab_height = dialog.tab->sizeHint().height();
    dialog.tab->setGeometry(TabArea.left, TabArea.top, tab_width, tab_height);
    FitTabs(dialog.tab);
    auto* const frame = new QFrame{window};
    frame->setFrameShape(QFrame::StyledPanel);
    frame->setGeometry(TabArea.left, TabArea.top + tab_height - 1, tab_width,
                       TabArea.bottom - TabArea.top - tab_height + 1);
    dialog.tab->raise();
    for (size_t i = 0; i < PageCount; ++i) {
        dialog.pages[i] = new QWidget{window};
        dialog.pages[i]->setGeometry(frame->geometry().adjusted(1, 1, -1, -1));
        dialog.pages[i]->setVisible(i == DisplayPage);
    }

    // Puts the page in an area that scrolls it down to bottom.
    const auto scroll = [&](size_t index, int bottom) {
        QWidget* const page = dialog.pages[index];
        auto* const area = new QScrollArea{window};
        auto* const wheel = new WheelToPage{page, area};
        for (QWidget* const control :
             page->findChildren<QWidget*>(QString{}, Qt::FindDirectChildrenOnly)) {
            control->installEventFilter(wheel);
        }
        area->setGeometry(page->geometry());
        area->setFrameShape(QFrame::NoFrame);
        // Tab stops at the page's controls only.
        area->setFocusPolicy(Qt::NoFocus);
        area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        area->setWidgetResizable(true);
        // A wheel notch is wheelScrollLines single steps.
        area->verticalScrollBar()->setSingleStep(
            std::max(RowStep / std::max(QApplication::wheelScrollLines(), 1), 1));
        page->setMinimumHeight(bottom + PageDrop - page->y());
        tallest = std::max(tallest, ClientHeight + page->minimumHeight() - area->height());
        area->setWidget(page);
        area->setVisible(index == DisplayPage);
        dialog.pages[index] = area;
    };
    BuildDisplay(dialog, dialog.pages[DisplayPage]);
    scroll(DisplayPage, DisplayPageBottom);
    BuildGraphics(dialog, dialog.pages[GraphicsPage]);
    scroll(GraphicsPage, GraphicsPageBottom);
    BuildController(dialog, dialog.pages[ControllerPage]);
    scroll(ControllerPage, ControllerPageBottom);
    BuildMouse(dialog, dialog.pages[MousePage]);
    scroll(MousePage, MousePageBottom);
    BuildOnline(dialog, dialog.pages[OnlinePage]);
    BuildTrophies(dialog, dialog.pages[TrophiesPage]);
    BuildExtras(dialog, dialog.pages[ExtrasPage]);
    BuildPaths(dialog, dialog.pages[PathsPage]);

    QPushButton* const defaults = MakeButton(dialog, window, "Set To Default", DefaultsButton);
    QPushButton* const ok = MakeButton(dialog, window, "Ok", OkButton);
    QPushButton* const cancel = MakeButton(dialog, window, "Cancel", CancelButton);
    window->setMaximumHeight(tallest);
    // Stretches the frame and the pages down to the window's bottom, with the buttons below them.
    std::array<QRect, PageCount> page_areas;
    for (size_t i = 0; i < PageCount; ++i) {
        page_areas[i] = dialog.pages[i]->geometry();
    }
    const QRect frame_area = frame->geometry();
    const std::array<std::pair<QPushButton*, QRect>, 3> buttons{
        {{defaults, defaults->geometry()}, {ok, ok->geometry()}, {cancel, cancel->geometry()}}};
    window->installEventFilter(new ResizeWatch{
        window, [&dialog, window, frame, frame_area, page_areas, buttons] {
            const int extra = std::max(0, window->height() - ClientHeight);
            frame->setGeometry(frame_area.adjusted(0, 0, 0, extra));
            for (size_t i = 0; i < PageCount; ++i) {
                dialog.pages[i]->setGeometry(page_areas[i].adjusted(0, 0, 0, extra));
            }
            for (const auto& [button, area] : buttons) {
                button->setGeometry(area.translated(0, extra));
            }
        }});

    FillLists(dialog);
    ShowSaved(dialog);
    ConnectControls(dialog);
    QObject::connect(defaults, &QPushButton::clicked, window, [&dialog] { SetDefaults(dialog); });
    QObject::connect(ok, &QPushButton::clicked, window, [&dialog] {
        Save(dialog);
        dialog.window->accept();
    });
    QObject::connect(cancel, &QPushButton::clicked, window, &QDialog::reject);
    // Cancel, and closing the window, go back to the saved language.
    QObject::connect(window, &QDialog::rejected, window,
                     [] { Language::Use(PortSettings.GetConsoleLanguage()); });
    ok->setDefault(true);
    ok->setFocus();
}

} // namespace

bool ShowSetup(QWidget* owner, const Art& art) {
    // The monitors, their modes and the GPU come from SDL, as the game's window finds them.
    const bool video_started = SDL_InitSubSystem(SDL_INIT_VIDEO);
    bool restart = false;
    {
        QDialog window{owner};
        Dialog dialog;
        dialog.art = &art;
        dialog.window = &window;
        dialog.values = Settings::Get();
        dialog.extras = GamePatches::Extras();
        Build(dialog);
        window.exec();
        restart = dialog.restart;
        // The game starts SDL's gamepads again, with its own hints.
        if (dialog.gamepads_started) {
            SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
        }
    }
    if (video_started) {
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }
    return restart;
}

} // namespace GrrPort::Launcher
