// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#ifdef _WIN32
#include <windows.h>
#endif

// Where the Windows and the Qt Setup dialog place their controls: pixels at 96 DPI in the dialog's
// client area, as in GR2port's Setup dialog. For the two setup_dialog.cpp files only.
namespace GrrPort::Launcher {

#ifdef _WIN32
using Area = RECT;
#else
// A rectangle by its edges; the right and bottom edges lie outside it.
struct Area {
    int left;
    int top;
    int right;
    int bottom;
};
#endif

constexpr int ClientWidth = 602;
constexpr int BannerHeight = 50;
// The logo with its glow, in the banner.
constexpr int LogoHeight = 50;
constexpr int LogoRight = 4;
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
// The pages' content ends here.
constexpr int ContentRight = 577;
// The buttons below the pages; the Qt dialog's Place drops them by its PageDrop.
constexpr Area DefaultsButton{10, 437, 143, 459};
constexpr Area OkButton{433, 437, 506, 459};
constexpr Area CancelButton{514, 437, 587, 459};

constexpr int GroupInset = 12;
constexpr int InfoHeight = 15;
// A slider's bar below its label, wider than the label and its value by the overhang on each side.
constexpr int SliderTop = 16;
constexpr int SliderHeight = 26;
constexpr int SliderOverhang = 6;
constexpr int SliderValueWidth = 36;
constexpr int NitValueWidth = 110;

// The Display tab's rows and sliders. A wheel notch or a scroll bar arrow scrolls by RowStep, and
// the page scrolls down to DisplayPageBottom.
constexpr int RowStep = 28;
constexpr int MonitorTop = 140;
constexpr int ResolutionTop = 168;
constexpr int RefreshTop = 196;
constexpr int VSyncTop = 224;
constexpr int FrameRateTop = 252;
constexpr int AspectTop = 280;
constexpr int RenderSizeTop = 308;
constexpr int UpscalerTop = 336;
constexpr int UpscaleQualityTop = 364;
constexpr int UpscaleSharpeningTop = 392;
constexpr int FrameGenerationTop = 440;
constexpr int LowLatencyTop = 468;
constexpr int MenuStyleTop = 496;
constexpr int LanguageTop = 524;
constexpr int VolumeTop = 552;
constexpr int AudioBackendTop = 600;
constexpr int HdrTop = 628;
constexpr int HdrPeakTop = 656;
constexpr int HdrWhiteTop = 704;
constexpr int CrashCatcherTop = 752;
constexpr int AudioDeviceTop = 780;
constexpr int PadSpeakerDeviceTop = 808;
constexpr int DisplayPageBottom = 838;

// The Graphics tab: the preset, the lists' rows PassStep apart, the switches right of them with the
// HUD's in a grey box, then the note. The page scrolls down to GraphicsPageBottom. Labels fit their
// longest translation.
constexpr int ChoiceLabelWidth = 170;
constexpr int ChoiceLeft = 194;
constexpr int ChoiceWidth = 150;
constexpr int PresetTop = 88;
constexpr int PassTop = 118;
constexpr int PassStep = 26;
constexpr int SwitchLeft = 372;
constexpr int SwitchWidth = 197;
constexpr int SwitchStep = 20;
constexpr Area HudBox{364, 230, 577, 302};
constexpr int HudInset = 8;
constexpr int GraphicsNoteTop = 440;
constexpr int GraphicsPageBottom = 552;
// The Texture Streaming list is wider than its combo box, to show the GPU's name.
constexpr int TextureStreamingListWidth = 330;

// The Controller tab: two columns of group boxes. The page scrolls down to ControllerPageBottom.
constexpr Area ControllerGroup{18, 88, 290, 284};
constexpr Area ActivePadGroup{300, 88, 577, 154};
constexpr Area DefaultPadGroup{300, 160, 577, 284};
constexpr Area SetDefaultPadButton{312, 220, 565, 243};
constexpr Area RemoveDefaultPadButton{312, 249, 565, 272};
constexpr int ToggleTop = 104;
constexpr int ToggleStep = 19;
constexpr int GyroDeadzoneTop = 240;
constexpr int PadTop = 108;
constexpr int PadIdTop = 134;
constexpr int DefaultPadNameTop = 180;
constexpr int DefaultPadIdTop = 198;
constexpr Area LeftStickGroup{18, 288, 290, 396};
constexpr Area RightStickGroup{300, 288, 577, 396};
constexpr Area LeftTriggerGroup{18, 402, 290, 510};
constexpr Area RightTriggerGroup{300, 402, 577, 510};
constexpr int StickMinTop = 306;
constexpr int StickMaxTop = 348;
constexpr int TriggerMinTop = 420;
constexpr int TriggerMaxTop = 462;
constexpr Area SensitivityGroup{18, 518, 577, 642};
constexpr int AttackCameraTop = 536;
constexpr int SlideCameraTop = 578;
constexpr int SlideMotionTop = 618;
constexpr int PadPromptsTop = 650;
constexpr Area PadBindingsButton{433, 650, 577, 672};
constexpr Area PadTestButton{433, 678, 577, 700};
constexpr int ControllerPageBottom = 708;

// The Mouse & Keyboard tab. The page scrolls down to MousePageBottom.
constexpr Area FootGroup{18, 88, 290, 212};
constexpr Area ShiftGroup{300, 88, 577, 212};
constexpr int HorizontalTop = 106;
constexpr int VerticalTop = 154;
constexpr int MouseDpiTop = 226;
constexpr int PromptsTop = 274;
constexpr int MouseNoteTop = 328;
constexpr int TouchSwipeTop = 384;
constexpr int TouchSwipeNoteTop = 404;
constexpr Area KeyBindingsButton{18, 444, 178, 467};
constexpr int MousePageBottom = 475;

// The Online tab. More Settings opens the proxy's group below it.
constexpr int OnlineIdTop = 121;
constexpr int PasswordTop = 150;
constexpr Area MoreSettingsButton{18, 192, 218, 215};
constexpr Area ProxyGroup{18, 224, 577, 401};
constexpr int ProxyHostTop = 246;
constexpr int ProxyPortTop = 275;
constexpr int ProxyUsernameTop = 304;
constexpr int ProxyPasswordTop = 333;
constexpr int ProxyPortWidth = 70;
constexpr int ProxyNoteTop = 363;
constexpr int ProxyNoteHeight = 32;

// The Trophies tab. The inputs that open the trophy list in the game: a heading, the keys' row,
// the pad buttons' row.
constexpr int TrophyPopupsTop = 118;
constexpr Area TrophyViewerButton{18, 146, 178, 169};
constexpr int TrophyListTop = 192;
constexpr int TrophyKeysTop = 214;
constexpr int TrophyButtonsTop = 244;
constexpr int TrophyInputsWidth = 150;
constexpr int TrophyChangeLeft = 356;
constexpr int TrophyChangeWidth = 110;
constexpr int TrophyClearLeft = 472;
constexpr int TrophyClearWidth = 90;

// The Cheats & Extras tab: the screenshots' section above the list of extras.
constexpr Area ScreenshotGroup{18, 88, 577, 136};
constexpr int ScreenshotPopupTop = 109;
constexpr Area ExtrasList{18, 144, 577, 424};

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
constexpr Area ImportSaveButton{18, 281, 293, 304};
constexpr Area ImportTrophiesButton{302, 281, 577, 304};
// Verify Game Files: its button with a note beside it, then the archives' lines.
constexpr Area VerifyGroup{18, 310, 577, 424};
constexpr Area VerifyButton{30, 329, 210, 352};
constexpr int VerifyNoteLeft = 218;
constexpr int VerifyNoteTop = 327;
constexpr int VerifyRowTop = 356;
constexpr int VerifyRowHeight = 13;
constexpr int VerifyRows = 5;

} // namespace GrrPort::Launcher
