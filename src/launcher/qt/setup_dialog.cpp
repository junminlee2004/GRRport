// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QEvent>
#include <QFileDialog>
#include <QFrame>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpressionValidator>
#include <QScrollArea>
#include <QSlider>
#include <QTabBar>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_init.h>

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
#include "launcher/save_import.h"

namespace GrrPort::Launcher {

namespace {

// A rectangle by its edges; the right and bottom edges lie outside it.
struct Area {
    int left;
    int top;
    int right;
    int bottom;
};

// Pixels at 96 DPI in the dialog's client area, as in the Windows launcher, which measured them
// from Rise of the Tomb Raider's Setup dialog. CheckWidth and LabelWidth reach up to the controls
// at the right, since Noto Sans is wider than Tahoma.
constexpr int ClientWidth = 602;
constexpr int ClientHeight = 461;
constexpr int BannerHeight = 50;
constexpr Area TabArea{9, 59, 595, 434};
constexpr int CheckLeft = 198;
constexpr int CheckWidth = 235;
constexpr int CheckHeight = 17;
constexpr int FullscreenTop = 88;
constexpr int ExclusiveTop = 111;
constexpr int LabelLeft = 18;
constexpr int LabelWidth = 180;
constexpr int ComboLeft = 198;
constexpr int ComboWidth = 225;
constexpr int ComboHeight = 22;
// The rows a combo box's list shows, as the Windows launcher's 240 pixel lists do.
constexpr int ComboListRows = 14;
constexpr Area DefaultsButton{10, 437, 143, 459};
constexpr Area OkButton{433, 437, 506, 459};
constexpr Area CancelButton{514, 437, 587, 459};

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

// A tab bar draws a single ampersand as an underline.
constexpr std::array<std::string_view, PageCount> PageNames{
    "Display",  "Graphics",         "Controller", "Mouse && Keyboard", "Sound", "Online",
    "Trophies", "Cheats && Extras", "Paths"};

constexpr Area ExtrasList{18, 88, 577, 424};
constexpr int ExtraHeight = 17;
constexpr Area TrophyViewerButton{18, 146, 178, 169};
constexpr int OnlineIdTop = 121;
constexpr int PasswordTop = 150;
constexpr Area ProxyGroup{18, 192, 577, 369};
constexpr int ProxyHostTop = 214;
constexpr int ProxyPortTop = 243;
constexpr int ProxyUsernameTop = 272;
constexpr int ProxyPasswordTop = 301;
constexpr int ProxyPortWidth = 70;
constexpr int ProxyPortLongest = 5;
constexpr int ProxyNoteTop = 331;
constexpr int ProxyNoteHeight = 32;

// The Paths tab: the game's folder, and the user folder's two modes with the folder of each.
constexpr Area GameFolderGroup{18, 88, 577, 146};
constexpr int GameFolderTop = 111;
constexpr Area BrowseButton{477, 110, 565, 133};
constexpr Area UserFolderGroup{18, 156, 577, 258};
constexpr int PortableTop = 177;
constexpr int GlobalTop = 219;
constexpr int FolderPathInset = 18;
constexpr int FolderPathDrop = 18;
constexpr int PathsNoteTop = 262;
constexpr Area ImportSaveButton{18, 281, 288, 304};

// The Trophies tab: the pad buttons that open the trophy list in the game, below their heading.
constexpr int TrophyListTop = 192;
constexpr int TrophyButtonsTop = 214;
constexpr int TrophyInputsWidth = 150;
constexpr Area TrophyChangeButton{356, 214, 466, 236};
constexpr Area TrophyClearButton{472, 214, 562, 236};

// The Controller tab: the controller settings in two columns of group boxes.
constexpr Area ControllerGroup{18, 88, 290, 280};
constexpr Area ActivePadGroup{300, 88, 577, 154};
constexpr Area DefaultPadGroup{300, 160, 577, 280};
constexpr Area SetDefaultPadButton{312, 220, 565, 243};
constexpr Area RemoveDefaultPadButton{312, 249, 565, 272};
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
constexpr Area PadTestButton{300, 622, 577, 645};

struct Toggle {
    std::string_view text;
    bool (EmulatorSettingsImpl::*get)() const;
    void (EmulatorSettingsImpl::*set)(bool, bool);
    bool fallback;
};

// The controller check boxes, the settings they show and those settings' defaults.
constexpr std::array Toggles{
    Toggle{"Enable Motion Controls", &EmulatorSettingsImpl::IsMotionControlsEnabled,
           &EmulatorSettingsImpl::SetMotionControlsEnabled, true},
    Toggle{"Swap Gyro Yaw/Roll (Handheld)", &EmulatorSettingsImpl::IsGyroSwapYawRoll,
           &EmulatorSettingsImpl::SetGyroSwapYawRoll, false},
    Toggle{"Invert Gyro Yaw", &EmulatorSettingsImpl::IsGyroInvertYaw,
           &EmulatorSettingsImpl::SetGyroInvertYaw, false},
    Toggle{"Invert Gyro Pitch", &EmulatorSettingsImpl::IsGyroInvertX,
           &EmulatorSettingsImpl::SetGyroInvertX, false},
    Toggle{"Invert Gyro Roll", &EmulatorSettingsImpl::IsGyroInvertRoll,
           &EmulatorSettingsImpl::SetGyroInvertRoll, false},
    Toggle{"Enable Vibration", &EmulatorSettingsImpl::IsVibrationEnabled,
           &EmulatorSettingsImpl::SetVibrationEnabled, true},
    Toggle{"Enable Background Controller Input", &EmulatorSettingsImpl::IsBackgroundControllerInput,
           &EmulatorSettingsImpl::SetBackgroundControllerInput, false},
};
// The toggles a handheld preset checks.
constexpr size_t GyroSwapToggle = 1;
constexpr size_t GyroYawToggle = 2;

struct Slider {
    std::string_view text;
    int fallback;
    int top;
    int high = DeadzoneHigh;
};

// A stick or a trigger.
struct Stick {
    std::string_view text;
    Area area;
    std::array<Slider, 2> sliders;
};

// The axes of AxisNames in their order, with their labels and the defaults of the input config the
// game writes.
constexpr std::array Sticks{
    Stick{"Left Stick Deadzone",
          {18, 288, 290, 396},
          {Slider{"Min Deadzone (def:25 max:127)", 25, 306},
           Slider{"Max Deadzone (def:127 max:127)", 127, 348}}},
    Stick{"Right Stick Deadzone",
          {300, 288, 577, 396},
          {Slider{"Min Deadzone (def:15 max:127)", 15, 306},
           Slider{"Max Deadzone (def:127 max:127)", 127, 348}}},
    Stick{"Left Trigger Deadzone",
          {18, 402, 290, 510},
          {Slider{"Min Deadzone (def:1 max:126)", 1, 420, 126},
           Slider{"Max Deadzone (def:127 max:127)", 127, 462}}},
    Stick{"Right Trigger Deadzone",
          {300, 402, 577, 510},
          {Slider{"Min Deadzone (def:1 max:126)", 1, 420, 126},
           Slider{"Max Deadzone (def:127 max:127)", 127, 462}}},
};
static_assert(Sticks.size() == AxisNames.size());

constexpr Area GyroDeadzoneGroup{18, 516, 290, 582};
constexpr int GyroDeadzoneTop = 534;

// The back paddles, in the order of PaddleNames.
struct Paddle {
    std::string_view text;
    int left;
    int top;
};

constexpr Area PaddleGroup{300, 516, 577, 582};
constexpr int PaddleLabelWidth = 22;
constexpr int PaddleWidth = 98;
constexpr std::array Paddles{
    Paddle{"L4", 312, 531},
    Paddle{"R4", 445, 531},
    Paddle{"L5", 312, 556},
    Paddle{"R5", 445, 556},
};
static_assert(Paddles.size() == PaddleNames.size());

// In the order of PaddleButtons.
constexpr std::array<std::string_view, PaddleButtons.size()> PaddleTexts{
    "None",      "Cross",    "Circle",     "Square",     "Triangle",   "L1",
    "R1",        "L2",       "R2",         "L3",         "R3",         "OPTIONS",
    "Touch Pad", "D-pad up", "D-pad down", "D-pad left", "D-pad right"};

// The button prompts, below the paddles: Settings::Game::button_prompts and its choices.
constexpr int PromptsTop = 592;
constexpr Area PadBindingsButton{433, 592, 577, 614};
constexpr std::string_view KeyboardPrompts = "keyboard";
constexpr std::array<std::pair<std::string_view, std::string_view>, 7> PromptChoices{{
    {"Automatic", "auto"},
    {"PlayStation", "playstation"},
    {"Xbox", "xbox"},
    {"Nintendo Switch", "switch"},
    {"Steam Deck", "steamdeck"},
    {"Steam Controller", "steamcontroller"},
    {"Keyboard", KeyboardPrompts}, // Listed when the program holds its pack, so it stays last.
}};

// The page scrolls down to it.
constexpr int ControllerPageBottom = 653;

// The Mouse && Keyboard tab.
constexpr int TouchSwipeTop = 88;
constexpr int TouchSwipeNoteTop = 108;
constexpr int MouseDpiTop = 154;
constexpr Area KeyBindingsButton{18, 396, 178, 419};

struct Camera {
    std::string_view text;
    Area area;
};

constexpr std::array Cameras{
    Camera{"On Foot Camera", {18, 202, 290, 322}},
    Camera{"Gravity Shift Camera", {300, 202, 577, 322}},
};

struct Speed {
    std::string_view text;
    /// The camera whose group box it is in, or below.
    size_t camera;
    int top;
    int (EmulatorSettingsImpl::*get)() const;
    void (EmulatorSettingsImpl::*set)(const int&, bool);
    int low = MinMouseSpeed;
    int high = MaxMouseSpeed;
};

// The mouse's speeds, then those of the stick and the mouse below the groups.
constexpr std::array Speeds{
    Speed{"Horizontal Sensitivity", 0, 220, &EmulatorSettingsImpl::GetMouseFootHorizontal,
          &EmulatorSettingsImpl::SetMouseFootHorizontal},
    Speed{"Vertical Sensitivity", 0, 268, &EmulatorSettingsImpl::GetMouseFootVertical,
          &EmulatorSettingsImpl::SetMouseFootVertical},
    Speed{"Horizontal Sensitivity", 1, 220, &EmulatorSettingsImpl::GetMouseShiftHorizontal,
          &EmulatorSettingsImpl::SetMouseShiftHorizontal},
    Speed{"Vertical Sensitivity", 1, 268, &EmulatorSettingsImpl::GetMouseShiftVertical,
          &EmulatorSettingsImpl::SetMouseShiftVertical},
    Speed{"Special Attack Camera Sensitivity", 0, 334,
          &EmulatorSettingsImpl::GetSpecialAttackCameraSensitivity,
          &EmulatorSettingsImpl::SetSpecialAttackCameraSensitivity, 0, MaxCameraSpeed},
    Speed{"Gravity Slide Camera Sensitivity", 1, 334,
          &EmulatorSettingsImpl::GetSlideCameraSensitivity,
          &EmulatorSettingsImpl::SetSlideCameraSensitivity, 0, MaxCameraSpeed},
};

struct Pad {
    std::string name;
    std::string guid;
};

// The Display tab's rows 29 to 30 pixels apart, the original's spacing.
constexpr int MonitorTop = 182;
constexpr int ResolutionTop = 211;
constexpr int RefreshTop = 241;
constexpr int VSyncTop = 270;
constexpr int FrameRateTop = 299;
constexpr int AspectTop = 328;
constexpr int RenderSizeTop = 357;
constexpr int LanguageTop = 386;
constexpr int CrashCatcherTop = 413;
// The HDR settings right of the rows, on their lines: a check box, then each list below its label.
constexpr int HdrLeft = 433;
constexpr int HdrWidth = 144;
constexpr int HdrTop = 184;
constexpr int HdrListDrop = 29;
constexpr int HdrPeakTop = 212;
constexpr int HdrWhiteTop = 270;
constexpr int MenuStyleTop = 328;

// The Sound tab.
constexpr int AudioBackendTop = 88;
constexpr int AudioDeviceTop = 117;
constexpr int PadSpeakerDeviceTop = 146;
constexpr int VolumeTop = 186;
constexpr int MaxVolume = 500; // The volume hotkeys' limit.

// In the order of Settings::VSync.
constexpr std::array<std::string_view, 3> VSyncNames{"Off", "Double Buffered", "Triple Buffered"};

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

// Each column's labels fit their longest translation, 130 and 174 pixels.
constexpr GraphicsColumn LeftColumn{LabelLeft, 130, 152, 122};
constexpr GraphicsColumn RightColumn{280, 174, 454, 123};

// In the order of Settings::Quality.
constexpr std::array<std::string_view, 6> QualityChoices{"Max",    "High", "PS4 Original",
                                                         "Medium", "Low",  "Off"};
constexpr std::array<std::string_view, 2> SwitchChoices{"On", "Off"};
// In the order of Settings::AnisotropyLevels.
constexpr std::array<std::string_view, 5> AnisotropyChoices{"Off", "2x", "4x", "8x", "16x"};
// In the order of Settings::DetailLevels.
constexpr std::array<std::string_view, 7> DetailChoices{"25%",  "50%",  "75%", "PS4 Original",
                                                        "150%", "200%", "250%"};
// In the order of Settings::FieldOfViewLevels.
constexpr std::array<std::string_view, 15> FieldOfViewChoices{
    "80%",  "85%",  "90%",  "95%",  "PS4 Original", "105%", "110%", "115%",
    "120%", "125%", "130%", "135%", "140%",         "145%", "150%"};
// In the order of Settings::ScreenShakeLevels.
constexpr std::array<std::string_view, 11> ScreenShakeChoices{
    "Off", "10%", "20%", "30%", "40%", "50%", "60%", "70%", "80%", "90%", "PS4 Original"};
// In MB; 0 for the memory the driver gives.
constexpr std::array<u32, 9> TextureStreamingSizes{0,    1024, 2048,  3072, 4096,
                                                   6144, 8192, 12288, 16384};
constexpr std::array<std::string_view, 9> TextureStreamingChoices{
    "Auto", "1 GB", "2 GB", "3 GB", "4 GB", "6 GB", "8 GB", "12 GB", "16 GB"};

// The index of value in values, or -1, for which a combo box shows nothing.
template <typename Value, size_t Count>
constexpr int IndexOf(const std::array<Value, Count>& values, Value value) {
    const auto found = std::ranges::find(values, value);
    return found != values.end() ? static_cast<int>(found - values.begin()) : -1;
}

// A setting's choice in a list, and the setting for a choice.
struct GraphicsRow {
    std::string_view text;
    GraphicsColumn column;
    int row;
    std::span<const std::string_view> choices;
    int (*get)(const Settings::Values&);
    void (*set)(Settings::Values&, int);
};

template <bool Settings::Graphics::* Switch>
constexpr GraphicsRow SwitchRow(std::string_view text, int row) {
    return {text,
            LeftColumn,
            row,
            SwitchChoices,
            [](const Settings::Values& values) { return values.graphics.*Switch ? 0 : 1; },
            [](Settings::Values& values, int choice) { values.graphics.*Switch = choice == 0; }};
}

using Settings::Graphics;

constexpr std::array GraphicsRows{
    GraphicsRow{
        "Shadows", LeftColumn, 0, QualityChoices,
        [](const Settings::Values& values) { return static_cast<int>(values.graphics.shadows); },
        [](Settings::Values& values, int choice) {
            values.graphics.shadows = static_cast<Settings::Quality>(choice);
        }},
    SwitchRow<&Graphics::ambient_occlusion>("Ambient Occlusion", 1),
    SwitchRow<&Graphics::depth_of_field>("Depth of Field", 2),
    SwitchRow<&Graphics::bloom>("Bloom", 3),
    SwitchRow<&Graphics::antialiasing>("Anti-Aliasing", 4),
    GraphicsRow{"Anisotropic Filtering", RightColumn, 0, AnisotropyChoices,
                [](const Settings::Values& values) {
                    return IndexOf(Settings::AnisotropyLevels,
                                   values.graphics.anisotropic_filtering);
                },
                [](Settings::Values& values, int choice) {
                    values.graphics.anisotropic_filtering = Settings::AnisotropyLevels[choice];
                }},
    GraphicsRow{"Texture Streaming", RightColumn, 1, TextureStreamingChoices,
                [](const Settings::Values& values) {
                    return IndexOf(TextureStreamingSizes, values.texture_streaming_mb);
                },
                [](Settings::Values& values, int choice) {
                    values.texture_streaming_mb = TextureStreamingSizes[choice];
                }},
    GraphicsRow{"Level of Detail", RightColumn, 2, DetailChoices,
                [](const Settings::Values& values) {
                    return IndexOf(Settings::DetailLevels, values.graphics.detail_distance);
                },
                [](Settings::Values& values, int choice) {
                    values.graphics.detail_distance = Settings::DetailLevels[choice];
                }},
    GraphicsRow{"Field of View", RightColumn, 3, FieldOfViewChoices,
                [](const Settings::Values& values) {
                    return IndexOf(Settings::FieldOfViewLevels, values.graphics.field_of_view);
                },
                [](Settings::Values& values, int choice) {
                    values.graphics.field_of_view = Settings::FieldOfViewLevels[choice];
                }},
    GraphicsRow{"Screen Shake", RightColumn, 4, ScreenShakeChoices,
                [](const Settings::Values& values) {
                    return IndexOf(Settings::ScreenShakeLevels, values.graphics.screen_shake);
                },
                [](Settings::Values& values, int choice) {
                    values.graphics.screen_shake = Settings::ScreenShakeLevels[choice];
                }},
};

// English text and the values its {N} markers name, shown in the language in use.
struct Phrase {
    std::string english;
    std::vector<std::string> values;

    Phrase(const char* text) : english{text} {}
    Phrase(std::string_view text) : english{text} {}
    Phrase(std::string text) : english{std::move(text)} {}
    Phrase(std::string text, std::vector<std::string> named)
        : english{std::move(text)}, values{std::move(named)} {}

    QString Shown() const {
        return Tr(english, values);
    }
};

// The wheel over a slider or a list scrolls the page instead of changing the setting.
class WheelToPage : public QObject {
public:
    using QObject::QObject;

    bool eventFilter(QObject* control, QEvent* event) override {
        if (event->type() != QEvent::Wheel) {
            return QObject::eventFilter(control, event);
        }
        // An ignored wheel event goes on to the control's parent.
        event->ignore();
        return true;
    }
};

struct Dialog {
    const Art* art = nullptr;
    QDialog* window = nullptr;
    Settings::Values values;
    std::vector<Monitor> monitors;
    Modes modes;
    QTabBar* tab = nullptr;
    std::array<QWidget*, PageCount> pages{};
    std::vector<GamePatches::Extra> extras;
    // What each control and combo box item says in English, so a change of language can show it
    // again.
    std::unordered_map<QWidget*, Phrase> texts;
    std::unordered_map<QComboBox*, std::vector<Phrase>> items;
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
    QComboBox* language = nullptr;
    QCheckBox* hdr = nullptr;
    QLabel* hdr_peak_label = nullptr;
    QComboBox* hdr_peak = nullptr;
    QLabel* hdr_white_label = nullptr;
    QComboBox* hdr_white = nullptr;
    QComboBox* menu_style = nullptr;
    QCheckBox* crash_catcher = nullptr;
    QComboBox* preset = nullptr;
    std::array<QComboBox*, GraphicsRows.size()> graphics{};
    std::array<QCheckBox*, Toggles.size()> toggles{};
    QComboBox* active_pad = nullptr;
    QLabel* active_pad_id = nullptr;
    QLabel* default_pad_name = nullptr;
    QLabel* default_pad_id = nullptr;
    QPushButton* set_default_pad = nullptr;
    std::array<std::array<QSlider*, 2>, Sticks.size()> deadzone_bars{};
    QSlider* gyro_deadzone = nullptr;
    std::array<QComboBox*, Paddles.size()> paddle_lists{};
    QComboBox* prompts = nullptr;
    QCheckBox* touch_swipe_box = nullptr;
    QSlider* mouse_dpi = nullptr;
    std::array<QSlider*, Speeds.size()> speed_bars{};
    QComboBox* audio_backend = nullptr;
    QComboBox* audio_device = nullptr;
    QComboBox* pad_speaker_device = nullptr;
    QSlider* volume = nullptr;
    QLabel* online_id_label = nullptr;
    QLineEdit* online_id = nullptr;
    QLabel* password_label = nullptr;
    QLineEdit* password = nullptr;
    QLineEdit* proxy_host = nullptr;
    QLineEdit* proxy_port = nullptr;
    QLineEdit* proxy_username = nullptr;
    QLineEdit* proxy_password = nullptr;
    QLabel* trophy_inputs = nullptr;
    QListWidget* extras_list = nullptr;
    QLineEdit* game_folder = nullptr;
    QRadioButton* portable_folder = nullptr;
    QRadioButton* global_folder = nullptr;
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
    for (QWidget* const control : std::array<QWidget*, 4>{dialog.online_id_label, dialog.online_id,
                                                          dialog.password_label, dialog.password}) {
        control->setEnabled(dialog.player != nullptr);
    }
    if (dialog.player == nullptr) {
        return;
    }
    dialog.online_id->setText(QString::fromStdString(dialog.player->shadnet_npid));
    dialog.password->setText(QString::fromStdString(dialog.player->shadnet_password));
}

// The proxy online play connects through.
void ShowProxy(const Dialog& dialog, const Settings::Proxy& proxy) {
    dialog.proxy_host->setText(QString::fromStdString(proxy.host));
    dialog.proxy_port->setText(QString::number(proxy.port));
    dialog.proxy_username->setText(QString::fromStdString(proxy.username));
    dialog.proxy_password->setText(QString::fromStdString(proxy.password));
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

void ShowPaths(const Dialog& dialog, const std::filesystem::path& game, bool global) {
    dialog.game_folder->setText(Shown(game.empty() ? Common::FS::GetExecutableDirectory() : game));
    (global ? dialog.global_folder : dialog.portable_folder)->setChecked(true);
}

// Sets the game's folder, which SaveController saves, and asks for the user folder's mode.
// Returns whether either changed.
bool SavePaths(const Dialog& dialog) {
    std::filesystem::path game = PathOf(dialog.game_folder->text());
    // No folder stands for the executable's.
    if (game == Common::FS::GetExecutableDirectory()) {
        game.clear();
    }
    const bool game_changed = game != EmulatorSettings.GetGameDirectory();
    if (game_changed) {
        EmulatorSettings.SetGameDirectory(game);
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
    const std::filesystem::path found = FindSaveData(PathOf(folder), ShadPs4Folder(), titles);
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

void ShowPaddles(const Dialog& dialog, const PaddleBindings& paddles) {
    for (size_t i = 0; i < paddles.size(); ++i) {
        dialog.paddle_lists[i]->setCurrentIndex(paddles[i]);
    }
}

PaddleBindings ShownPaddles(const Dialog& dialog) {
    PaddleBindings paddles{};
    for (size_t i = 0; i < paddles.size(); ++i) {
        paddles[i] = std::max(dialog.paddle_lists[i]->currentIndex(), 0);
    }
    return paddles;
}

// The prompts whose names the Button Bindings dialog gives the pad's buttons: the Button Prompts
// choice, PlayStation for the keyboard's.
std::string PadNamesLayout(const Dialog& dialog) {
    const int chosen = dialog.prompts->currentIndex();
    std::string_view layout = chosen >= 0 ? PromptChoices[chosen].second : "auto";
    if (layout == "auto") {
        layout = PromptPacks::AutomaticLayout();
    }
    return std::string(layout == KeyboardPrompts ? "playstation" : layout);
}

void ShowTrophyButtons(Dialog& dialog) {
    SetText(
        dialog, dialog.trophy_inputs,
        Phrase{"{0}", {ButtonsText(dialog.trophy_buttons, PadNamesLayout(dialog)).toStdString()}});
}

// Takes pad buttons for the trophy list. The game gives a single button that does something else
// already to that, so such a button is turned down.
void ChangeTrophyButtons(Dialog& dialog) {
    const QString label = Tr("Trophy List in Game");
    std::string inputs = CaptureButtons(dialog.window, label);
    if (inputs.empty()) {
        return;
    }
    QString use = ButtonUse(dialog.pad_bindings ? *dialog.pad_bindings
                                                : Input::PadBindings::Read(dialog.input_config),
                            inputs);
    const PaddleBindings paddles = ShownPaddles(dialog);
    for (size_t i = 0; i < paddles.size(); ++i) {
        if (paddles[i] > 0 && inputs == PaddleNames[i].name) {
            use = Tr(PaddleTexts[paddles[i]]);
        }
    }
    if (!use.isEmpty()) {
        QMessageBox::warning(dialog.window, label,
                             Tr("{0} is already used by {1}; {2} keeps its key.",
                                {ButtonsText(inputs, PadNamesLayout(dialog)).toStdString(),
                                 use.toStdString(), label.toStdString()}));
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
        dialog.toggles[i]->setChecked((EmulatorSettings.*Toggles[i].get)());
    }
    dialog.mouse_dpi->setValue(EmulatorSettings.GetMouseDpi());
    for (size_t i = 0; i < Speeds.size(); ++i) {
        dialog.speed_bars[i]->setValue((EmulatorSettings.*Speeds[i].get)());
    }
    dialog.gyro_deadzone->setValue(EmulatorSettings.GetGyroDeadzone());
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
    dialog.touch_swipe_box->setChecked(dialog.touch_swipe);
    dialog.default_pad = EmulatorSettings.GetDefaultControllerId();
}

// Saves the check boxes, the gyro deadzone, the mouse speeds and the default gamepad to config.json
// and the stick and trigger deadzones and the touch pad swipe switch to the input config. The
// gamepad picked plays as player 1 in this run.
void SaveController(const Dialog& dialog) {
    for (size_t i = 0; i < Toggles.size(); ++i) {
        (EmulatorSettings.*Toggles[i].set)(dialog.toggles[i]->isChecked(), false);
    }
    EmulatorSettings.SetGyroDeadzone(dialog.gyro_deadzone->value(), false);
    EmulatorSettings.SetMouseDpi(dialog.mouse_dpi->value(), false);
    for (size_t i = 0; i < Speeds.size(); ++i) {
        (EmulatorSettings.*Speeds[i].set)(dialog.speed_bars[i]->value(), false);
    }
    EmulatorSettings.SetDefaultControllerId(dialog.default_pad);
    EmulatorSettings.Save();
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
    const PaddleBindings paddles = ShownPaddles(dialog);
    if ((!lines.empty() && !SaveConfigLines(dialog.input_config, lines)) ||
        (paddles != dialog.paddles && !SavePaddles(dialog.input_config, paddles))) {
        Tell(dialog, "The input config could not be saved.", "Controller");
    }
}

// The audio device rows list the backend's devices, each named as the system names it.
void ShowAudioBackend(Dialog& dialog, u32 backend, const AudioDevices::Chosen& chosen) {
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
    const bool hdr = dialog.hdr->isChecked();
    dialog.hdr_peak_label->setEnabled(hdr);
    dialog.hdr_peak->setEnabled(hdr);
    dialog.hdr_white_label->setEnabled(hdr);
    dialog.hdr_white->setEnabled(hdr);
}

// Lists Automatic, with the size it takes on the monitor and at the aspect ratio shown, then the
// render sizes.
void FillRenderSizes(Dialog& dialog, int chosen) {
    const int aspect = dialog.aspect->currentIndex();
    const GamePatches::RenderSize& nearest = GamePatches::NearestSize(
        aspect >= 0 ? GamePatches::Aspects[aspect].name : std::string_view{},
        dialog.modes.current_width, dialog.modes.current_height);
    ClearItems(dialog, dialog.render_size);
    AddText(dialog, dialog.render_size, Phrase{"Automatic ({0})", {std::string(nearest.name)}});
    for (const GamePatches::RenderSize& size : GamePatches::RenderSizes) {
        AddText(dialog, dialog.render_size, size.name);
    }
    dialog.render_size->setCurrentIndex(chosen);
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
    // Prompts the list lacks select none.
    const auto prompts = std::ranges::find(PromptChoices, std::string_view{game.button_prompts},
                                           &decltype(PromptChoices)::value_type::second);
    dialog.prompts->setCurrentIndex(static_cast<int>(prompts - PromptChoices.begin()));
    for (size_t i = 0; i < dialog.extras.size(); ++i) {
        const auto chosen = game.extras.find(dialog.extras[i].name);
        const bool on = chosen != game.extras.end() ? chosen->second : dialog.extras[i].listed_on;
        dialog.extras_list->item(static_cast<int>(i))
            ->setCheckState(on ? Qt::Checked : Qt::Unchecked);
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
    if (const int prompts = dialog.prompts->currentIndex(); prompts >= 0) {
        game.button_prompts = PromptChoices[prompts].second;
    }
    game.extras.clear();
    for (size_t i = 0; i < dialog.extras.size(); ++i) {
        const bool on = dialog.extras_list->item(static_cast<int>(i))->checkState() == Qt::Checked;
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
    for (size_t i = 0; i < GraphicsRows.size(); ++i) {
        if (const int choice = dialog.graphics[i]->currentIndex(); choice >= 0) {
            GraphicsRows[i].set(values, choice);
        }
    }
    return values;
}

// The preset the choices match, or Custom, the entry after the presets.
void ShowPreset(const Dialog& dialog) {
    dialog.preset->setCurrentIndex(static_cast<int>(Settings::MatchPreset(ReadGraphics(dialog))));
}

void ShowGraphics(const Dialog& dialog, const Settings::Values& values) {
    for (size_t i = 0; i < GraphicsRows.size(); ++i) {
        dialog.graphics[i]->setCurrentIndex(GraphicsRows[i].get(values));
    }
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
    dialog.hdr->setChecked(display.hdr);
    dialog.hdr_peak->setCurrentIndex(IndexOf(Settings::HdrPeakLevels, display.hdr_peak_nits));
    dialog.hdr_white->setCurrentIndex(
        IndexOf(Settings::HdrPaperWhiteLevels, display.hdr_paper_white_nits));
    dialog.crash_catcher->setChecked(display.gpu_crash_catcher);
    UpdateEnabled(dialog);
}

// The primary monitor is stored as none, so it follows the primary monitor when that changes.
Settings::Display Read(const Dialog& dialog) {
    Settings::Display display = dialog.values.display;
    display.fullscreen = dialog.fullscreen->isChecked();
    display.exclusive = dialog.exclusive->isChecked();
    display.gpu_crash_catcher = dialog.crash_catcher->isChecked();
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
    display.hdr = dialog.hdr->isChecked();
    if (const int peak = dialog.hdr_peak->currentIndex(); peak >= 0) {
        display.hdr_peak_nits = Settings::HdrPeakLevels[peak];
    }
    if (const int white = dialog.hdr_white->currentIndex(); white >= 0) {
        display.hdr_paper_white_nits = Settings::HdrPaperWhiteLevels[white];
    }
    return display;
}

// A strip across the middle of the game's picture.
QPixmap ComposeBanner(const Art& art, int width, int height, qreal ratio) {
    return Art::Render(width, height, ratio, [&](QPainter& painter) {
        const qreal full_width = width;
        const qreal full_height = height;
        const qreal part_height = art.SplashWidth() * full_height / full_width;
        art.DrawSplash(
            painter, {0.0, 0.0, full_width, full_height},
            {0.0, (art.SplashHeight() - part_height) / 2.0, art.SplashWidth(), part_height});
    });
}

// The place in page of a rectangle given in the dialog's client area.
QRect Place(const QWidget* page, int left, int top, int width, int height) {
    return {left - page->x(), top - page->y(), width, height};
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
void MakeNote(Dialog& dialog, QWidget* page, const Phrase& text, const QRect& place) {
    MakeLabel(dialog, page, text, Qt::AlignLeft | Qt::AlignTop, place)->setWordWrap(true);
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

QComboBox* MakeCombo(QWidget* page, const QRect& place) {
    auto* const combo = new QComboBox{page};
    combo->setGeometry(place);
    combo->setMaxVisibleItems(ComboListRows);
    return combo;
}

void MakeGroup(Dialog& dialog, QWidget* page, const Phrase& text, const Area& area) {
    auto* const group = new QGroupBox{page};
    group->setGeometry(Place(page, area));
    SetText(dialog, group, text);
}

QPushButton* MakeButton(Dialog& dialog, QWidget* page, const Phrase& text, const Area& area) {
    auto* const button = new QPushButton{page};
    button->setGeometry(Place(page, area));
    SetText(dialog, button, text);
    return button;
}

// A label and its combo box in a row, at the Display tab's places.
QComboBox* MakeRow(Dialog& dialog, QWidget* page, const Phrase& text, int top,
                   QLabel** label = nullptr, int width = ComboWidth) {
    QLabel* const made = MakeLabel(dialog, page, text, Qt::AlignLeft | Qt::AlignVCenter,
                                   Place(page, LabelLeft, top, LabelWidth, ComboHeight));
    if (label != nullptr) {
        *label = made;
    }
    return MakeCombo(page, Place(page, ComboLeft, top, width, ComboHeight));
}

// A label from left on and its text field in a row.
QLineEdit* MakeField(Dialog& dialog, QWidget* page, const Phrase& text, int left, int top,
                     QLabel** label = nullptr, int width = ComboWidth) {
    QLabel* const made = MakeLabel(dialog, page, text, Qt::AlignLeft | Qt::AlignVCenter,
                                   Place(page, left, top, ComboLeft - left, ComboHeight));
    if (label != nullptr) {
        *label = made;
    }
    auto* const field = new QLineEdit{page};
    field->setGeometry(Place(page, ComboLeft, top, width, ComboHeight));
    return field;
}

// A slider between left and right with its label above it and its value at the label's right,
// which follows the slider with suffix after the number.
QSlider* MakeSlider(Dialog& dialog, QWidget* page, const Phrase& text, int left, int right, int top,
                    int low, int high, const QString& suffix) {
    MakeLabel(dialog, page, text, Qt::AlignLeft | Qt::AlignTop,
              Place(page, left, top, right - SliderValueWidth - left, InfoHeight));
    QLabel* const value =
        MakeLabel(dialog, page, "", Qt::AlignRight | Qt::AlignTop,
                  Place(page, right - SliderValueWidth, top, SliderValueWidth, InfoHeight));
    auto* const bar = new QSlider{Qt::Horizontal, page};
    bar->setGeometry(Place(page, left - SliderOverhang, top + SliderTop,
                           right - left + 2 * SliderOverhang, SliderHeight));
    bar->setRange(low, high);
    // A page is a fifth of the range, as a Windows slider's.
    bar->setPageStep((high - low) / 5);
    const auto show = [value, suffix](int position) {
        value->setText(QString::number(position) + suffix);
    };
    QObject::connect(bar, &QSlider::valueChanged, value, show);
    show(bar->value());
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
        const int selected = combo->currentIndex();
        combo->clear();
        for (const Phrase& item : items) {
            combo->addItem(item.Shown());
        }
        combo->setCurrentIndex(selected);
    }
    for (size_t i = 0; i < PageCount; ++i) {
        dialog.tab->setTabText(static_cast<int>(i), Tr(PageNames[i]));
    }
    FitTabs(dialog.tab);
    for (size_t i = 0; i < dialog.extras.size(); ++i) {
        dialog.extras_list->item(static_cast<int>(i))->setText(Tr(dialog.extras[i].name));
    }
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
    dialog.language = MakeRow(dialog, page, "Language", LanguageTop);
    dialog.hdr =
        MakeCheck(dialog, page, "HDR", Place(page, HdrLeft, HdrTop, HdrWidth, CheckHeight));
    const auto below = [&](const Phrase& text, int top, QComboBox*& combo) {
        QLabel* const label = MakeLabel(dialog, page, text, Qt::AlignLeft | Qt::AlignVCenter,
                                        Place(page, HdrLeft, top, HdrWidth, ComboHeight));
        combo = MakeCombo(page, Place(page, HdrLeft, top + HdrListDrop, HdrWidth, ComboHeight));
        return label;
    };
    dialog.hdr_peak_label = below("HDR Peak Brightness", HdrPeakTop, dialog.hdr_peak);
    dialog.hdr_white_label = below("HDR Paper White", HdrWhiteTop, dialog.hdr_white);
    below("Menu Style", MenuStyleTop, dialog.menu_style);
    dialog.crash_catcher =
        MakeCheck(dialog, page, "GPU Crash Catcher",
                  Place(page, CheckLeft, CrashCatcherTop, CheckWidth, CheckHeight));
}

void BuildGraphics(Dialog& dialog, QWidget* page) {
    const auto add_choice = [&](const Phrase& text, const GraphicsColumn& column, int top) {
        MakeLabel(dialog, page, text, Qt::AlignLeft | Qt::AlignVCenter,
                  Place(page, column.label_left, top, column.label_width, ComboHeight));
        return MakeCombo(page,
                         Place(page, column.combo_left, top, column.combo_width, ComboHeight));
    };
    dialog.preset = add_choice("Preset", LeftColumn, PresetTop);
    for (const Settings::Preset& preset : Settings::Presets) {
        AddText(dialog, dialog.preset, preset.name);
    }
    AddText(dialog, dialog.preset, "Custom");
    for (size_t i = 0; i < GraphicsRows.size(); ++i) {
        const GraphicsRow& row = GraphicsRows[i];
        dialog.graphics[i] = add_choice(row.text, row.column, PassTop + row.row * PassStep);
        for (const std::string_view choice : row.choices) {
            AddText(dialog, dialog.graphics[i], choice);
        }
    }
    MakeNote(dialog, page,
             "Steam Deck also sets Aspect Ratio to 16:10, Render Resolution to 720p (1280 x 800) "
             "and VSync to Off on the Display tab, and Swap Gyro Yaw/Roll and Invert Gyro Yaw on "
             "the Controller tab. Changing a choice makes the preset Custom. With Texture "
             "Streaming below the GPU's memory, textures keep fewer mip levels: first those not "
             "drawn for a while, then the largest.",
             Place(page, LabelLeft, GraphicsNoteTop, ExtrasList.right - LabelLeft, 6 * InfoHeight));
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
            dialog.deadzone_bars[i][j] =
                MakeSlider(dialog, page, slider.text, stick.area.left + GroupInset,
                           stick.area.right - GroupInset, slider.top, DeadzoneLow, slider.high, {});
        }
    }
    MakeGroup(dialog, page, "Gyro Deadzone", GyroDeadzoneGroup);
    dialog.gyro_deadzone = MakeSlider(dialog, page, "", GyroDeadzoneGroup.left + GroupInset,
                                      GyroDeadzoneGroup.right - GroupInset, GyroDeadzoneTop, 0,
                                      MaxGyroDeadzone, QStringLiteral("\u00b0/s"));
    MakeGroup(dialog, page, "Back Paddles", PaddleGroup);
    for (size_t i = 0; i < Paddles.size(); ++i) {
        const Paddle& paddle = Paddles[i];
        MakeLabel(dialog, page, paddle.text, Qt::AlignLeft | Qt::AlignVCenter,
                  Place(page, paddle.left, paddle.top, PaddleLabelWidth, ComboHeight));
        dialog.paddle_lists[i] = MakeCombo(page, Place(page, paddle.left + PaddleLabelWidth,
                                                       paddle.top, PaddleWidth, ComboHeight));
        for (const std::string_view text : PaddleTexts) {
            AddText(dialog, dialog.paddle_lists[i], text);
        }
    }
    QPushButton* const pad_test =
        MakeButton(dialog, page, "Test Controller Input...", PadTestButton);
    dialog.prompts = MakeRow(dialog, page, "Button Prompts", PromptsTop);
    QPushButton* const pad_bindings =
        MakeButton(dialog, page, "Button Bindings...", PadBindingsButton);
    auto* const wheel = new WheelToPage{page};
    for (QWidget* const control :
         page->findChildren<QWidget*>(QString{}, Qt::FindDirectChildrenOnly)) {
        control->installEventFilter(wheel);
    }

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
    // The test starts on the active gamepad.
    QObject::connect(pad_test, &QPushButton::clicked, dialog.window, [&dialog] {
        const int pad = dialog.active_pad->currentIndex();
        const bool listed = pad >= 0 && pad < static_cast<int>(dialog.pads.size());
        TestPad(dialog.window, listed ? dialog.pads[pad].guid : std::string{});
    });
    QObject::connect(pad_bindings, &QPushButton::clicked, dialog.window, [&dialog] {
        const Input::PadBindings::Map buttons = dialog.pad_bindings
                                                    ? *dialog.pad_bindings
                                                    : Input::PadBindings::Read(dialog.input_config);
        if (auto edited = EditPadBindings(dialog.window, buttons, PadNamesLayout(dialog))) {
            dialog.pad_bindings = std::move(edited);
        }
    });
}

void BuildMouse(Dialog& dialog, QWidget* page) {
    const int width = ExtrasList.right - LabelLeft;
    dialog.touch_swipe_box = MakeCheck(dialog, page, "Touchscreen to Touch Pad Swipes",
                                       Place(page, LabelLeft, TouchSwipeTop, width, CheckHeight));
    MakeNote(dialog, page,
             "Turns off mouse camera control. Touches and left-button drags become touch pad "
             "swipes, and the cursor stays free.",
             Place(page, LabelLeft, TouchSwipeNoteTop, width, 2 * InfoHeight));
    dialog.mouse_dpi = MakeSlider(dialog, page, "Mouse DPI", LabelLeft, ExtrasList.right,
                                  MouseDpiTop, MinMouseDpi, MaxMouseDpi, QStringLiteral("%"));
    dialog.mouse_dpi->setPageStep(25);
    for (const Camera& camera : Cameras) {
        MakeGroup(dialog, page, camera.text, camera.area);
    }
    for (size_t i = 0; i < Speeds.size(); ++i) {
        const Speed& speed = Speeds[i];
        const Area& area = Cameras[speed.camera].area;
        dialog.speed_bars[i] =
            MakeSlider(dialog, page, speed.text, area.left + GroupInset, area.right - GroupInset,
                       speed.top, speed.low, speed.high, QStringLiteral("%"));
        dialog.speed_bars[i]->setPageStep(10);
    }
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

void BuildSound(Dialog& dialog, QWidget* page) {
    const int width = ExtrasList.right - ComboLeft;
    dialog.audio_backend = MakeRow(dialog, page, "Audio Backend", AudioBackendTop, nullptr, width);
    dialog.audio_device = MakeRow(dialog, page, "Audio Device", AudioDeviceTop, nullptr, width);
    dialog.pad_speaker_device =
        MakeRow(dialog, page, "DS4 Speaker Device", PadSpeakerDeviceTop, nullptr, width);
    dialog.volume = MakeSlider(dialog, page, "Volume", LabelLeft, ExtrasList.right, VolumeTop, 0,
                               MaxVolume, QStringLiteral("%"));
}

void BuildOnline(Dialog& dialog, QWidget* page) {
    MakeLink(dialog, page,
             Phrase{"Sign up for shadNet: <a href=\"{0}\">{0}</a>",
                    {std::string(GamePatches::ShadNetSignUp)}},
             Place(page, LabelLeft, FullscreenTop, ExtrasList.right - LabelLeft, CheckHeight));
    dialog.online_id =
        MakeField(dialog, page, "Online ID", LabelLeft, OnlineIdTop, &dialog.online_id_label);
    dialog.password =
        MakeField(dialog, page, "Password", LabelLeft, PasswordTop, &dialog.password_label);
    dialog.password->setEchoMode(QLineEdit::Password);

    const int left = ProxyGroup.left + GroupInset;
    MakeGroup(dialog, page, "SOCKS5 Proxy", ProxyGroup);
    dialog.proxy_host = MakeField(dialog, page, "Host", left, ProxyHostTop);
    dialog.proxy_port =
        MakeField(dialog, page, "Port", left, ProxyPortTop, nullptr, ProxyPortWidth);
    dialog.proxy_port->setMaxLength(ProxyPortLongest);
    dialog.proxy_port->setValidator(new QRegularExpressionValidator{
        QRegularExpression{QStringLiteral("[0-9]*")}, dialog.proxy_port});
    dialog.proxy_username = MakeField(dialog, page, "Username", left, ProxyUsernameTop);
    dialog.proxy_password = MakeField(dialog, page, "Password", left, ProxyPasswordTop);
    dialog.proxy_password->setEchoMode(QLineEdit::Password);
    for (QLineEdit* const field :
         {dialog.proxy_host, dialog.proxy_username, dialog.proxy_password}) {
        field->setMaxLength(static_cast<int>(Settings::ProxyTextLongest));
    }
    MakeNote(
        dialog, page,
        "Online play connects through this proxy. Leave Host empty to connect directly.",
        Place(page, left, ProxyNoteTop, ProxyGroup.right - GroupInset - left, ProxyNoteHeight));
}

void BuildTrophies(Dialog& dialog, QWidget* page) {
    const int width = ExtrasList.right - LabelLeft;
    MakeLink(dialog, page,
             Phrase{"Sign in to <a href=\"{0}\">shadNet Trophies</a> to view your trophies.",
                    {std::string(GamePatches::ShadNetTrophies)}},
             Place(page, LabelLeft, FullscreenTop, width, CheckHeight));
    MakeLabel(dialog, page, "Trophy List in Game", Qt::AlignLeft | Qt::AlignTop,
              Place(page, LabelLeft, TrophyListTop, width, CheckHeight));
    MakeLabel(dialog, page, "Controller", Qt::AlignLeft | Qt::AlignVCenter,
              Place(page, LabelLeft, TrophyButtonsTop, LabelWidth, ComboHeight));
    dialog.trophy_inputs =
        MakeLabel(dialog, page, "", Qt::AlignCenter,
                  Place(page, ComboLeft, TrophyButtonsTop, TrophyInputsWidth, ComboHeight));
    dialog.trophy_inputs->setFrameStyle(QFrame::Panel | QFrame::Sunken);
    QPushButton* const change = MakeButton(dialog, page, "Change Button...", TrophyChangeButton);
    QPushButton* const clear = MakeButton(dialog, page, "Clear Button", TrophyClearButton);
    QPushButton* const viewer = MakeButton(dialog, page, "View Trophies...", TrophyViewerButton);
    QObject::connect(change, &QPushButton::clicked, dialog.window,
                     [&dialog] { ChangeTrophyButtons(dialog); });
    QObject::connect(clear, &QPushButton::clicked, dialog.window, [&dialog] {
        dialog.trophy_buttons.clear();
        ShowTrophyButtons(dialog);
    });
    QObject::connect(viewer, &QPushButton::clicked, dialog.window, [&dialog] {
        Trophies::Extract();
        ShowTrophies(dialog.window);
    });
}

void BuildExtras(Dialog& dialog, QWidget* page) {
    dialog.extras_list = new QListWidget{page};
    dialog.extras_list->setGeometry(Place(page, ExtrasList));
    for (const GamePatches::Extra& extra : dialog.extras) {
        auto* const item = new QListWidgetItem{Tr(extra.name), dialog.extras_list};
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(Qt::Unchecked);
        item->setSizeHint({0, ExtraHeight});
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
    ShowPaths(dialog, EmulatorSettings.GetGameDirectory(),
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
    });
    QObject::connect(import_save, &QPushButton::clicked, dialog.window,
                     [&dialog] { ImportSave(dialog); });
}

// Ok saves everything the dialog shows.
void Save(Dialog& dialog) {
    dialog.values = ReadGraphics(dialog);
    dialog.values.display = Read(dialog);
    dialog.values.proxy = ReadProxy(dialog);
    Settings::Set(dialog.values);
    // The game starts in the language the launcher shows; SaveController saves it, the audio
    // backend and devices and the volume.
    EmulatorSettings.SetConsoleLanguage(Language::Current());
    EmulatorSettings.SetVolumeSlider(dialog.volume->value());
    const u32 audio_backend = static_cast<u32>(dialog.audio_backend->currentIndex());
    EmulatorSettings.SetAudioBackend(audio_backend);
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
    for (QSlider* const bar : dialog.speed_bars) {
        bar->setValue(100);
    }
    ShowDeadzones(dialog, DefaultDeadzones());
    ShowPaddles(dialog, {});
    dialog.touch_swipe_box->setChecked(false);
    dialog.key_bindings = DefaultKeyBindings();
    dialog.pad_bindings = Input::PadBindings::Defaults();
    dialog.hotkeys = DefaultHotkeys();
    dialog.trophy_buttons = Compact(Input::TrophyListButtonsDefault);
    ShowTrophyButtons(dialog);
    ShowLanguage(dialog, GeneralSettings{}.console_language.value);
    // Another user folder holds other saves, so its mode is no setting to reset.
    ShowPaths(dialog, {}, dialog.global_folder->isChecked());
}

void Build(Dialog& dialog) {
    QDialog* const window = dialog.window;
    window->setFixedSize(ClientWidth, ClientHeight);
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
    BuildDisplay(dialog, dialog.pages[DisplayPage]);
    BuildGraphics(dialog, dialog.pages[GraphicsPage]);
    QWidget* const controller = dialog.pages[ControllerPage];
    BuildController(dialog, controller);
    auto* const scroll = new QScrollArea{window};
    scroll->setGeometry(controller->geometry());
    scroll->setFrameShape(QFrame::NoFrame);
    // Tab stops at the page's controls only.
    scroll->setFocusPolicy(Qt::NoFocus);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidgetResizable(true);
    scroll->hide();
    controller->setMinimumHeight(ControllerPageBottom - controller->y());
    scroll->setWidget(controller);
    dialog.pages[ControllerPage] = scroll;
    BuildMouse(dialog, dialog.pages[MousePage]);
    BuildSound(dialog, dialog.pages[SoundPage]);
    BuildOnline(dialog, dialog.pages[OnlinePage]);
    BuildTrophies(dialog, dialog.pages[TrophiesPage]);
    BuildExtras(dialog, dialog.pages[ExtrasPage]);
    BuildPaths(dialog, dialog.pages[PathsPage]);

    QPushButton* const defaults = MakeButton(dialog, window, "Set To Default", DefaultsButton);
    QPushButton* const ok = MakeButton(dialog, window, "Ok", OkButton);
    QPushButton* const cancel = MakeButton(dialog, window, "Cancel", CancelButton);

    dialog.monitors = ListMonitors();
    for (const Monitor& monitor : dialog.monitors) {
        AddText(dialog, dialog.monitor, monitor.label);
    }
    for (const std::string_view name : VSyncNames) {
        AddText(dialog, dialog.vsync, name);
    }
    for (const u32 nits : Settings::HdrPeakLevels) {
        AddText(dialog, dialog.hdr_peak, std::to_string(nits) + " nits");
    }
    for (const u32 nits : Settings::HdrPaperWhiteLevels) {
        AddText(dialog, dialog.hdr_white, std::to_string(nits) + " nits");
    }
    for (const GamePatches::FrameRate& rate : GamePatches::FrameRates) {
        AddText(dialog, dialog.frame_rate, std::to_string(rate.fps) + " FPS");
    }
    for (const GamePatches::Aspect& aspect : GamePatches::Aspects) {
        AddText(dialog, dialog.aspect, aspect.name);
    }
    AddText(dialog, dialog.menu_style, "Original");
    AddText(dialog, dialog.menu_style, "Remastered");
    for (const auto& [name, prompts] : PromptChoices) {
        if (prompts != KeyboardPrompts || PromptPacks::IsBuiltIn(prompts)) {
            AddText(dialog, dialog.prompts, name);
        }
    }
    for (const std::string_view name : AudioDevices::Backends) {
        AddText(dialog, dialog.audio_backend, name);
    }
    // Each language is named in itself, whatever the language in use.
    for (const int language : Language::Listed()) {
        AddText(dialog, dialog.language, Phrase{"{0}", {Language::Name(language)}});
    }
    ShowLanguage(dialog, Language::Current());
    Show(dialog, dialog.values.display);
    ShowGame(dialog, dialog.values.game);
    const u32 audio_backend = AudioDevices::Backend();
    ShowAudioBackend(dialog, audio_backend, AudioDevices::Get(audio_backend));
    dialog.volume->setValue(EmulatorSettings.GetVolumeSlider());
    ShowGraphics(dialog, dialog.values);
    ShowController(dialog);
    ShowOnline(dialog);
    ShowProxy(dialog, dialog.values.proxy);

    QObject::connect(dialog.tab, &QTabBar::currentChanged, window, [&dialog](int shown) {
        if (shown == ControllerPage) {
            ShowPads(dialog);
        }
        if (shown == TrophiesPage) {
            ShowTrophyButtons(dialog);
        }
        for (size_t i = 0; i < PageCount; ++i) {
            dialog.pages[i]->setVisible(static_cast<int>(i) == shown);
        }
    });
    for (QCheckBox* const check : {dialog.fullscreen, dialog.exclusive, dialog.hdr}) {
        QObject::connect(check, &QCheckBox::clicked, window, [&dialog] { UpdateEnabled(dialog); });
    }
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
    QObject::connect(dialog.render_size, &QComboBox::activated, window,
                     [&dialog] { ShowPreset(dialog); });
    for (QComboBox* const combo : dialog.graphics) {
        QObject::connect(combo, &QComboBox::activated, window, [&dialog] { ShowPreset(dialog); });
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
        const u32 backend = static_cast<u32>(chosen);
        ShowAudioBackend(dialog, backend, AudioDevices::Get(backend));
    });
    QObject::connect(defaults, &QPushButton::clicked, window, [&dialog] { SetDefaults(dialog); });
    QObject::connect(ok, &QPushButton::clicked, window, [&dialog] {
        Save(dialog);
        dialog.window->accept();
    });
    QObject::connect(cancel, &QPushButton::clicked, window, &QDialog::reject);
    // Cancel, and closing the window, go back to the saved language.
    QObject::connect(window, &QDialog::rejected, window,
                     [] { Language::Use(EmulatorSettings.GetConsoleLanguage()); });
    ok->setDefault(true);
    ok->setFocus();
}

} // namespace

bool ShowSetup(QWidget* owner, const Art& art) {
    // The monitors and their modes come from SDL, as the game's window finds them.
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
