// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "common/logging/log.h"
#include "common/singleton.h"
#include "core/prompt_packs/prompt_packs.h"
#include "core/recompiled/recompiled.h"
#include "graphics/grrport/grr/clock.h"
#include "graphics/grrport/grr/comics.h"
#include "graphics/grrport/grr/menu_mouse.h"
#include "graphics/grrport/grr/pause_menu.h"
#include "graphics/grrport/grr/screen.h"
#include "graphics/grrport/grr/scripts.h"
#include "graphics/grrport/grr/settings_page.h"
#include "graphics/grrport/grr/texts.h"
#include "graphics/grrport/grr/vita_menus.h"
#include "graphics/grrport/hooks.h"
#include "input/controller.h"

namespace GrrPort::Grr::VitaMenus {

namespace {

// void FUN_0059ea70(): each frame, after the touches are read, gives the open comics the pad.
constexpr Hooks::Entry UpdateComics{0x59ea70, 6, Hooks::FramePrologue};
// When each open comic last took a direction. For a third of a second after it, in the game's time,
// it takes nothing but the buttons that confirm and go back.
constexpr u64 ComicMoved = 0x22d9d58;
constexpr u64 ComicBytes = 0xa0;
constexpr u32 ComicCount = 6;
// void FUN_005c4340(page): a frame of the page of options that the pause menu opens. Its bubbles
// Back and Reset have set their bits once they are touched, while no other one is chosen.
constexpr Hooks::Entry UpdateOptions{0x5c4340, 6, Hooks::FramePrologue};
constexpr u64 OptionsShow = 0x5b;
constexpr u64 OptionsChosen = 0xf8;
constexpr u64 OptionsTouched = 0x128;
constexpr u64 OptionsState = 0x1a8;
constexpr s32 OptionsLoaded = 2;
constexpr u32 TouchedBack = 1;
constexpr u32 TouchedReset = 2;
// The page's sliders, a switch being one of two steps. A slider's comic has its name at +0x20, a
// string that holds short ones itself.
constexpr u64 OptionsSliders = 0x140;
constexpr u32 SliderCount = 6;
constexpr u64 SliderComic = 0x10;
constexpr u64 SliderLeft = 0x2c;
constexpr u64 SliderRight = 0x30;
constexpr u64 SliderValue = 0x34;
constexpr u64 SliderSteps = 0x38;
constexpr u64 SliderStep = 0x3c;
constexpr u64 SliderMeasured = 0x48;
constexpr u64 ComicName = 0x20;
constexpr u64 ComicNameRoom = 0x38;
// void FUN_012bd720(slider): finds its ends. void FUN_012bd610(float x, slider): what a finger at x
// does to it.
constexpr u64 MeasureSlider = 0x12bd720;
constexpr u64 SetSlider = 0x12bd610;
// bool FUN_005b39a0(const float box[6], const float matrix[16], touch, node): whether the finger is
// on a part of a comic. It asks for each part that takes touch, with or without a finger. The box
// is x, x, y, y, z, z.
constexpr Hooks::Entry TestTouch{0x5b39a0, 6, Hooks::FramePrologue};
// More than this for a comic that takes none now.
constexpr u64 TouchHit = 0x20;
constexpr u32 TouchAsked = 0xffff0000;
constexpr u64 TouchNames = 0x30;
constexpr u64 TouchComic = 0x38;
constexpr u64 NodeName = 0x8;
constexpr u32 NoName = 0xffffffff;
// bool FUN_005d0a70(): whether the help is over the menu.
constexpr u64 HelpShows = 0x5d0a70;
// bool (): whether the select menu waits for a pin to be chosen the first time, for the tab of the
// powers or for the help's. Nothing else in it works until then, nor does its way out.
constexpr u64 WaitsForPin = 0x5df140;
constexpr u64 WaitsForPowers = 0x5df1e0;
constexpr u64 WaitsForHelp = 0x5df2c0;
// void FUN_005dfbd0(map, bool hides): a frame of the map, for which it adds the speed to the zoom.
constexpr Hooks::Entry UpdateMap{0x5dfbd0, 6, Hooks::FramePrologue};
constexpr u64 MapState = 0x144;
constexpr s32 MapReady = 1;
// Where pins are close together a touch spreads them in a ring: 0 or 3 without one.
constexpr u64 MapRing = 0x148;
constexpr u64 MapAsks = 0x150;
constexpr u64 MapZoomSpeed = 0x178;
constexpr u64 MapZoom = 0x17c;
// 0 for the city, 1 for a part of it, more on the way between them.
constexpr u64 MapLevel = 0x1c8;
// The city takes no pins, but for the map that is there to go to a place.
constexpr u64 MapTravels = 0x151;
constexpr u64 MapCentre = 0x170;
// The pins, and those in the ring: lists that end at their heads.
constexpr u64 MapPins = 0x2a8;
constexpr u64 MapRingPins = 0x2b0;
constexpr u64 PinNext = 0x10;
constexpr u64 PinType = 0x64;
constexpr u64 PinPlace = 0x78;
// The function of a pin that says whether it shows.
constexpr u64 PinShows = 0x48;
// Floats: what the map shows at zoom 1 from its middle to its edges, its middle, and the city.
constexpr u64 MapHalf = 0x22dc4b8;
constexpr u64 MapMiddle = 0x22dc4b0;
constexpr u64 CityFrom = 0x22dc150;
constexpr u64 CityTo = 0x22dc158;
// void FUN_005d2880(missions, bool hides): a frame of the missions, three columns of cards. A
// column's scroll counts cards.
constexpr Hooks::Entry UpdateMissions{0x5d2880, 6, Hooks::FramePrologue};
constexpr u64 MissionsState = 0x54;
constexpr s32 MissionsReady = 1;
// A column's cards, a vector each.
constexpr u64 MissionsCards = 0x148;
constexpr u64 MissionsCardsBytes = 0x20;
constexpr u64 CardNumber = 0x58;
// Where a column has the card before the scroll's, that card, and the one after it.
constexpr u64 MissionsPlaces = 0xc0;
constexpr u64 MissionsScrolls = 0x1a0;
constexpr u64 MissionsPlaceBytes = 0x30;
constexpr u64 MissionsSpeeds = 0x1ac;
// The column a finger drags, or 3. The game leaves it unset until the first touch, and writes to a
// speed by it before that.
constexpr u64 MissionsDragged = 0x3b8;
constexpr u64 MissionsOpened = 0x400;
constexpr u32 MissionsColumns = 3;
// void FUN_005cb0c0(customize): a frame of the list of powers. Its scroll counts half screens.
constexpr Hooks::Entry UpdateCustomize{0x5cb0c0, 6, Hooks::FramePrologue};
// 2 while the window that asks whether to buy a power waits for an answer.
constexpr u64 CustomizeStep = 0x58;
constexpr s32 CustomizeWaits = 2;
constexpr u64 CustomizeShows = 0x60;
constexpr u64 CustomizeAsks = 0x78;
constexpr u64 CustomizeRowHeight = 0x1e8;
constexpr u64 CustomizeScroll = 0x4a0;
constexpr u64 CustomizeSpeed = 0x4b4;
constexpr u64 CustomizeState = 0x4d8;
constexpr s32 CustomizeReady = 2;
// What was chosen in that window, 3 to leave, and not 0 while it buys.
constexpr u64 UpgradeChosen = 0x22d6edc;
constexpr u64 UpgradeBuys = 0x22d6f40;
constexpr s32 UpgradeLeaves = 3;
// Half of the menus' units across the screen, as wide as 960.
constexpr float HalfWidth = 4.8f;
constexpr float HalfHeight = 2.72f;
// bool FUN_005a0d00(name): whether the comic of that name is open.
constexpr u64 IsOpen = 0x5a0d00;
// 0 for the PS Vita's menus.
constexpr u64 MenuStyle = 0x19e82c8;
// void (mission, bool travels): opens the window of a pin or a card. Its bubbles have no buttons,
// and so no prompts, where those of the window that starts a challenge have both.
constexpr Hooks::Entry OpenBox{0x589ad0, 6, Hooks::FramePrologue};
constexpr u64 BoxOpen = 0x22d71c0;
constexpr u64 BubbleBack = 0x1ad4e50;
// Warp Here, Quit Mission, Set Navi, Remove Navi, and Set Navi again for some places. A window has
// one of them at most.
constexpr std::array<u64, 5> BubblesRight{0x1ad51a0, 0x1ad51d8, 0x1ad5210, 0x1ad5248, 0x1ad5280};
// A challenge's rankings, by the button that opens them from its result.
constexpr u64 BubbleRankings = 0x1ad52b8;
constexpr u32 SquareButton = 15;
constexpr u64 BubbleButton = 0x28;
// void (float x, float y, listener, u8 finger): a finger goes down on that window, and up. The game
// left both empty; the other pages pass it on to the touch that they keep.
constexpr Hooks::Entry PressBox{0x5898e0, 6, {0xc3, 0x66, 0x66, 0x66, 0x66, 0x66}};
constexpr Hooks::Entry ReleaseBox{0x5898f0, 6, {0xc3, 0x66, 0x66, 0x66, 0x66, 0x66}};
constexpr u64 FingerDown = 0x5833b0;
constexpr u64 FingerUp = 0x583410;
constexpr u64 BoxTouch = 0xd0;
// The window's text, or 0: whether it takes a finger, its height, its speed, and the height of the
// part of it that shows.
constexpr u64 BoxText = 0x22d7370;
constexpr u64 BoxTextState = 0x8;
constexpr u64 BoxTextHeight = 0x40;
constexpr u64 BoxTextSpeed = 0x4c;
constexpr u64 BoxTextShows = 0x54;
// void FUN_005b7fe0(model): a frame of a comic's model. It poses the parts that its channels move,
// each by its speed or, once after the game set its time, at that time.
constexpr Hooks::Entry UpdateModel{0x5b7fe0, 6, Hooks::FramePrologue};
constexpr u64 ModelData = 0x80;
constexpr u64 ModelParts = 0x88;
constexpr u64 ModelChannels = 0xb0;
constexpr u64 DataChannelCount = 0x28;
constexpr u64 ChannelBytes = 0x50;
constexpr u64 ChannelData = 0x8;
constexpr u64 ChannelPosed = 0x18;
constexpr u64 ChannelTime = 0x40;
constexpr u64 ChannelPart = 0x10;
constexpr u64 ChannelFrames = 0x2c;
constexpr double ChannelRate = 30.0;
constexpr u64 PartBytes = 0xe0;
constexpr u64 PartHeight = 0x64;
constexpr u64 PartData = 0xd8;
constexpr u64 PartParent = 0x10;
constexpr u64 PartName = 0x14;
// The scrollbar's channels for the lengths of its bar and its base, the parts that they scale
// (loc_bar_scale, loc_base_scale), and the parts with the meshes.
struct ScrollbarLength {
    u32 channel;
    u32 name;
    u32 mesh;
    u32 mesh_name;
};
constexpr u32 ScrollbarChannels = 4;
constexpr std::array<ScrollbarLength, 2> ScrollbarLengths{
    {{0, 0xcab9a6a2, 7, 0x6fe240f2}, {2, 0x30128eb6, 8, 0x77ed8d7c}}};
// How many questions wait for an answer.
constexpr u64 Questions = 0x2308f50;

// The remastered select menu, which the game makes for its own style alone. A challenge's result
// and Kat's home call it unasked all the same, and crashed with the PS Vita's menus.
constexpr u64 NewMenu = 0x22da858;
// void (menu, mission): opens it at the rankings of a challenge. From then on the window of a
// challenge runs the menu, until it is closed.
constexpr Hooks::Entry OpenRankings{0x605d20, 5, {0x55, 0x48, 0x89, 0xe5, 0x53}};
constexpr u64 RankingsShow = 0x22d7540;
// The functions of the menu that run and draw a frame, and the latter's part of a page.
constexpr u64 MenuUpdate = 0x88;
constexpr u64 MenuDraw = 0xb0;
// The PS Vita's page of rankings. The game still makes it with the select menu, but nothing gives
// it a challenge and starts it.
constexpr u64 RankingsPage = 0x22da850;
constexpr u64 PageExists = 0x60;
constexpr u64 PageLoad = 0x48;
constexpr u64 PagePlay = 0x90;
constexpr u64 PagePlane = 0x38;
constexpr u64 PageState = 0x40;
constexpr s32 PageRuns = 3;
constexpr s32 PageCloses = 4;
// 1 while no part of it moves, less than 5 while it takes input, 3 with a list, whether it covers
// the screen, and not 0 until it is all freed.
constexpr u64 RankingsPhase = 0x60;
constexpr u64 RankingsStep = 0x5c;
constexpr s32 RankingsListed = 3;
constexpr s32 RankingsLeaves = 5;
constexpr u64 RankingsCover = 0x65;
constexpr u64 RankingsKept = 0x66;
// The list: how far it is between two rows, its speed, a row's height, and the finger on it.
constexpr u64 RankingsScroll = 0x140;
constexpr u64 RankingsFinger = 0x144;
constexpr u64 RankingsSpeed = 0x14c;
constexpr u64 RankingsRow = 0x394;
// Whether one of its five buttons was touched, and which.
constexpr u64 RankingsTouched = 0x150;
constexpr u64 RankingsButton = 0x15c;
constexpr s32 RankingsBack = 4;
constexpr std::string_view RankingsButtons = "RankButton";
// What it shows: the challenge's name, 1 where the least time wins and 0 where the most points do,
// the server's board, the game's way to the server, and the player's best, -1 without one.
constexpr u64 RankingsName = 0x22dbd80;
constexpr u64 RankingsKind = 0x22dbd88;
constexpr u64 RankingsBoard = 0x22dbd8c;
constexpr u64 RankingsClient = 0x22dbd90;
constexpr u64 RankingsBest = 0x19e8424;
constexpr s32 BoardCount = 32;
// const char* (mission, key, other): a text of a mission. bool (kind): whether it is a time.
// int (mission): its number.
constexpr u64 MissionText = 0x5996c0;
constexpr u64 IsTime = 0x59a050;
constexpr u64 MissionNumber = 0x59a910;
// float (float other, mission, key, flags, bool keeps): a flag that the mission names, out of those
// that () returns.
constexpr u64 MissionFlag = 0x59a240;
constexpr u64 MissionFlags = 0x599a00;
// A best that stands for none.
constexpr s32 NoBest = 60000;
// The way to the server, which () returns, does one thing after another: whether it is ready, and
// bool (client): whether it is busy.
constexpr u64 ScoreClient = 0x41d670;
constexpr u64 ScoreReady = 0x8;
constexpr u64 ScoreBusy = 0x41d8b0;
// void (menu): opens it at the map to travel by from Kat's home.
constexpr Hooks::Entry OpenTravel{0x605c80, 5, {0x55, 0x48, 0x89, 0xe5, 0x53}};
// bool FUN_005a0ab0(name): whether a comic can open, and void FUN_005a13d0(name, 0), which opens
// it.
constexpr u64 IsReady = 0x5a0ab0;
constexpr u64 OpenComic = 0x5a13d0;
// void (view): a frame of Kat's home.
constexpr Hooks::Entry UpdateHome{0x1298350, 6, Hooks::FramePrologue};
// Not 0 once a place to travel to is chosen. The view then waits for the menu to close.
constexpr u64 HomeLeaves = 0x164;

// Not 0 while the game does not let the touch pad open the select menu.
constexpr u64 NoSelect = 0x22d6615;

// The pad the menus read: the buttons held, and those pressed since the last frame.
constexpr u64 ActivePlayer = 0x22a34e4;
constexpr u64 PlayerUsers = 0x22ef900;
constexpr u64 PlayerBytes = 0x260;
constexpr u64 PadState = 0x40f490;
constexpr u64 PadPressed = 0x4;
constexpr u64 PadStick = 0x6c;
constexpr u32 ButtonUp = 0x10;
constexpr u32 ButtonRight = 0x20;
constexpr u32 ButtonDown = 0x40;
constexpr u32 ButtonLeft = 0x80;
constexpr u32 Directions = ButtonUp | ButtonRight | ButtonDown | ButtonLeft;
constexpr u32 ButtonTriangle = 0x1000;
constexpr u32 ButtonL2 = 0x100;
constexpr u32 ButtonR2 = 0x200;
constexpr u32 ButtonR1 = 0x800;
constexpr u32 ButtonTouchPad = 0x100000;
// The numbers of the bits of the button that confirms and of the one that goes back.
constexpr u64 ConfirmButton = 0x19e83b8;
constexpr u64 CancelButton = 0x19e83bc;

// The bubbles of pause.lua take the pad's buttons alone. A touch does what their button does.
constexpr const char* PauseScript = "/menu/pause.lua";
constexpr std::string_view NoTouch = "if use_no_touch_implementation == 1 then";
constexpr std::string_view Touch =
    "if use_no_touch_implementation == 1 then "
    "ComicDemo:setUserInteract(gcd.name, false, false, false, false) "
    "if gcd.touch_name == \"\" then "
    "if owner == \"pause2map\" then grrportOpenMap() owner = \"pause2game\" end "
    "gcd.touch_name = owner end";
// One more bubble leaves the menu as the one back to the game does, and then the select menu opens.
// The button font's characters.
constexpr char SquareIcon = 'g';
constexpr char R1Icon = 'j';
constexpr char MapKeyIcon = 'M';
constexpr const char* PauseComic = "pause";
constexpr const char* MapBubble = "pause2map";
constexpr std::string_view MapLabel = "grrport_map_menu";
constexpr std::string_view MapPrompt = "grrport_map_prompt";
// A key that starts so is a row of prompts, each a letter of what follows.
constexpr std::string_view PromptRow = "grrport_row_";
constexpr char PromptSelect = 's';
constexpr char PromptConfirm = 'o';
constexpr char PromptDrag = 'd';
constexpr char PromptZoom = 'z';
constexpr char PromptScroll = 'w';
constexpr char PromptList = 'l';
constexpr char PromptTabs = 't';
constexpr char PromptButtons = 'r';
constexpr char PromptClose = 'c';
constexpr char WheelIcon = 'O';
constexpr char DragIcon = 'P';
constexpr std::string_view SetOption = R"(ComicDemo:playAnim(gcd.name, "pause2option", setting))";
constexpr std::string_view SetMap = R"(ComicDemo:playAnim(gcd.name, "pause2option", setting) )"
                                    R"(ComicDemo:playAnim(gcd.name, "pause2map", setting))";
constexpr std::string_view Square2Option = "OnButtonSquare = function()";
constexpr std::string_view R1ToMap =
    R"(OnButtonR1 = function() if gcd.touch_name == "" then grrportOpenMap() end )"
    R"(return gcd.OnBackward() end, OnButtonSquare = function())";
// The comic looks its buttons' prompts up once, as it loads.
constexpr std::string_view Circle = R"("Button", "prompt_circle")";
constexpr std::string_view MenuCircle = R"("Button", "menu_prompt_circle")";
constexpr std::string_view Triangle = R"("Button", "prompt_triangle")";
constexpr std::string_view MenuTriangle = R"("Button", "menu_prompt_triangle")";
constexpr std::string_view Cross = R"("Button", "prompt_cross")";
constexpr std::string_view MenuCross = R"("Button", "menu_prompt_cross")";
constexpr std::string_view Square = R"("Button", "prompt_square")";
constexpr std::string_view MenuSquare = R"("Button", "menu_prompt_square")";
// The bubbles of the options page want a button's prompt as those of pause.lua have, and show the
// name of its place without one. The page makes them anew each time it opens, and the prompts are
// gone after it closed.
constexpr std::string_view RunOptions = R"(ComicDemo:playAnim(gcd.name, "option", "option_run"))";
constexpr std::string_view PromptsRunOptions =
    R"(GameDatabase:set("ComicDemo", "cancel", "Button", "menu_prompt_circle") )"
    R"(GameDatabase:set("ComicDemo", "reset", "Button", "menu_prompt_triangle") )"
    R"(ComicDemo:playAnim(gcd.name, "option", "option_run"))";
constexpr std::string_view OpenPause = "ComicDemo:open(gcd.name)";
constexpr std::string_view PromptsOpenPause =
    R"(GameDatabase:set("ComicDemo", "pause2map", "Label", "grrport_map_menu") )"
    R"(GameDatabase:set("ComicDemo", "pause2map", "face", "btn02.gxt") )"
    R"(GameDatabase:set("ComicDemo", "pause2map", "startanim", "btn02") )"
    R"(GameDatabase:set("ComicDemo", "pause2map", "Button", "grrport_map_prompt") )"
    R"(GameDatabase:set("ComicDemo", gcd.name, "c02", "pause2map", "in") )"
    R"(GameDatabase:set("ComicDemo", gcd.name, "c03", "pause2map", "out") )"
    R"(ComicDemo:open(gcd.name))";

// select.lua has no buttons for its tabs. L1 goes down them and on to the help as a touch on each
// does, or to the one a tutorial wants. The help closes over the map on its own button.
constexpr const char* SelectScript = "/menu/select.lua";
constexpr std::string_view Forward = "OnForward = function()";
constexpr std::string_view TabsForward =
    R"(OnButtonL1 = function() )"
    R"(local get = function(key) return GameDatabase:get("Menu", "SelectMenu", key) end )"
    R"(if gcd.touch_name ~= "" or not get("Transition") or get("TutorialMap") then return 0 end )"
    R"(local after = {map = "log", log = get("DisableCustom") and "help" or "custom", )"
    R"(custom = "help"} )"
    R"(local to = after[gcd.current_submenu] )"
    R"(if not to then return 0 end )"
    R"(if gcd.info_view then to = gcd.current_submenu == "map" and "help" or "map" )"
    R"(elseif get("TutorialHelp") then to = "help" )"
    R"(elseif get("TutorialCustom") then to = "custom" end )"
    R"(ComicDemo:setUserInteract(gcd.name, false, false, false, false) )"
    R"(gcd.touch_name = "btn"..to return 0 end, )"
    R"(OnForward = function())";

// Its page to buy a power names no button for the bubble that goes back.
constexpr std::string_view PromptsOpenSelect =
    R"(GameDatabase:set("ComicDemo", "CustomWinback", "Button", )"
    R"(GameDatabase:get("CrossButtonIsEnter") and "menu_prompt_circle" or "menu_prompt_cross") )"
    R"(ComicDemo:open(gcd.name))";

VAddr g_base = 0;

using Clock = std::chrono::steady_clock;
// The last frame with one of the menus. Without one for so long it is gone.
constexpr std::chrono::seconds Gone{1};
std::atomic<Clock::rep> g_last_frame{0};
// The game's thread: until when the touch pad is pressed to open the select menu. The first frame
// after the pause menu is gone does it, unless something else is in its way.
constexpr std::chrono::seconds OpenTime{2};
Clock::time_point g_open_until{};
// Whether the menus take input, and no question over them.
bool g_free = false;

// Something a touch works on. What it belongs to and what it is of that tell it from the others.
// Its area is on a screen of 960 x 540, and may be off it.
struct Target {
    u64 owner;
    u64 part;
    float left;
    float top;
    float right;
    float bottom;
    // One of the options page's sliders.
    std::optional<u32> slider = std::nullopt;
    float value = 0.0f;

    float X() const {
        return (left + right) / 2;
    }
    float Y() const {
        return (top + bottom) / 2;
    }
    bool Is(const Target& other) const {
        return owner == other.owner && part == other.part;
    }
    bool Holds(float x, float y) const {
        return x >= left && x <= right && y >= top && y <= bottom;
    }
};

// What the pad and the keys are on. The left stick and the D-pad move it from target to target.
struct Lock {
    bool on = false;
    Target target{};
    // 60 Hz ticks without the target, and the frames the finger still stays on it.
    float missing = 0.0f;
    u32 taps = 0;
};

struct Slider {
    u64 comic = 0;
    float value = 0.0f;
    s32 steps = 0;
};

// The game's thread: what the comics, and what the map and the missions have shown since the last
// frame, and the options page's sliders while it takes input.
std::vector<Target> g_parts;
std::vector<Target> g_places;
std::optional<std::array<Slider, SliderCount>> g_sliders;
Lock g_lock;
// The bubbles of the pause menu's first page, or the one tab to choose the first time. The game
// asks for them only while a finger is down, which then touches a corner without any for this many
// frames more.
std::vector<Target> g_bubbles;
u32 g_probes = 0;
// Whether the Customize page asks to buy a power, for which the finger must stay on the bubble.
bool g_upgrades = false;
// The slider to move, and by how many steps.
std::optional<std::pair<u32, s32>> g_slide;

template <typename T>
T Read(u64 at) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(at), sizeof(value));
    return value;
}

template <typename T>
T Load(u64 address) {
    return Read<T>(g_base + address - Hooks::CodeBase);
}

template <typename T>
void Write(u64 at, T value) {
    std::memcpy(reinterpret_cast<void*>(at), &value, sizeof(value));
}

void Set(u64 at, u32 bits) {
    Write(at, Read<u32>(at) | bits);
}

u64 Pad() {
    using Function = u64 PS4_SYSV_ABI (*)(u32);
    const u32 user = Load<u32>(PlayerUsers + Load<u32>(ActivePlayer) * PlayerBytes);
    return Core::Recompiled::Call(reinterpret_cast<Function>(g_base + PadState - Hooks::CodeBase),
                                  user);
}

// Where the buttons are that were pressed since the last frame.
u64 Pressed() {
    return Pad() + PadPressed;
}

template <typename Result, typename... Arguments>
Result Call(u64 function, Arguments... arguments) {
    using Function = Result PS4_SYSV_ABI (*)(Arguments...);
    return Core::Recompiled::Call(reinterpret_cast<Function>(g_base + function - Hooks::CodeBase),
                                  arguments...);
}

u32 ConfirmBit() {
    return 1u << (Load<u32>(ConfirmButton) & 31);
}

u32 CancelBit() {
    return 1u << (Load<u32>(CancelButton) & 31);
}

bool ComicOpen(const char* name) {
    using Function = u8 PS4_SYSV_ABI (*)(const char*);
    return Core::Recompiled::Call(reinterpret_cast<Function>(g_base + IsOpen - Hooks::CodeBase),
                                  name) != 0;
}

bool Ask(u64 function) {
    using Function = u8 PS4_SYSV_ABI (*)();
    return Core::Recompiled::Call(
               reinterpret_cast<Function>(g_base + function - Hooks::CodeBase)) != 0;
}

bool HelpOpen() {
    return Ask(HelpShows);
}

bool WaitsForTab() {
    return Ask(WaitsForPowers) || Ask(WaitsForHelp);
}

// The frame's time in 60 Hz ticks. The frame rate patch makes the menus' speeds fall by it.
float FrameTicks() {
    const float ticks = Load<float>(Grr::Clock::FrameTicks);
    return ticks > 0.0f ? ticks : 1.0f;
}

// Whether the PS Vita's page of rankings is over everything else.
bool ShowsRankings() {
    return Load<u8>(MenuStyle) == 0 && Load<u8>(RankingsShow) != 0;
}

// The direction to go in this frame, at once and then again and again while it is held.
u32 Direction() {
    constexpr float Tilted = 0.5f;
    constexpr std::chrono::milliseconds First{400};
    constexpr std::chrono::milliseconds Next{130};
    static u32 last = 0;
    static Clock::time_point repeats;
    const u64 pad = Pad();
    const auto [x, y] = Read<std::array<float, 2>>(pad + PadStick);
    u32 held = Read<u32>(pad) & Directions;
    if (std::max(std::abs(x), std::abs(y)) > Tilted) {
        held = std::abs(x) > std::abs(y) ? (x > 0.0f ? ButtonRight : ButtonLeft)
                                         : (y > 0.0f ? ButtonUp : ButtonDown);
    }
    const u32 direction = held & (~held + 1);
    const Clock::time_point now = Clock::now();
    if (direction == 0 || (direction == last && now < repeats)) {
        last = direction;
        return 0;
    }
    repeats = now + (direction == last ? Next : First);
    last = direction;
    return direction;
}

// The targets of the last frame. Of two areas in each other the inner one counts: the outer one is
// what the inner one lies on.
std::vector<Target> TakeTargets() {
    std::vector<Target> parts;
    for (Target& part : g_parts) {
        for (u32 i = 0; g_sliders && i < SliderCount; ++i) {
            if ((*g_sliders)[i].comic == part.owner) {
                part.part = 0;
                part.slider = i;
                // The cursor rests on a switch's chosen half.
                const Slider& slider = (*g_sliders)[i];
                part.value = slider.steps == 2 ? 0.25f + 0.5f * slider.value : slider.value;
            }
        }
        const auto same = std::ranges::find_if(parts, [&](const Target& t) { return t.Is(part); });
        if (same == parts.end()) {
            parts.push_back(part);
            continue;
        }
        same->left = std::min(same->left, part.left);
        same->top = std::min(same->top, part.top);
        same->right = std::max(same->right, part.right);
        same->bottom = std::max(same->bottom, part.bottom);
    }
    std::vector<Target> targets;
    for (const Target& part : parts) {
        if (std::ranges::none_of(parts, [&](const Target& other) {
                const bool holds =
                    part.Holds(other.left, other.top) && part.Holds(other.right, other.bottom);
                const bool held =
                    other.Holds(part.left, part.top) && other.Holds(part.right, part.bottom);
                return holds && (!held || &other < &part);
            })) {
            targets.push_back(part);
        }
    }
    const size_t count = targets.size();
    for (const Target& place : g_places) {
        if (std::none_of(targets.begin(), targets.begin() + count, [&](const Target& target) {
                return target.Holds(place.X(), place.Y());
            })) {
            targets.push_back(place);
        }
    }
    g_parts.clear();
    g_places.clear();
    return targets;
}

const Target* Nearest(const std::vector<Target>& targets, const Target& from) {
    const auto away = [&](const Target& to) {
        return std::hypot(to.X() - from.X(), to.Y() - from.Y());
    };
    const auto nearest = std::ranges::min_element(targets, {}, away);
    return nearest == targets.end() ? nullptr : &*nearest;
}

// The nearest target in a direction, where one off to the side counts as further away.
// The few bubbles of the pause menu may be far off to it.
const Target* Toward(const std::vector<Target>& targets, const Target& from, u32 direction) {
    constexpr float Least = 8.0f;
    const bool vertical = (direction & (ButtonUp | ButtonDown)) != 0;
    const float sign = (direction & (ButtonRight | ButtonDown)) != 0 ? 1.0f : -1.0f;
    const Target* best = nullptr;
    float best_away = 0.0f;
    for (const Target& to : targets) {
        const float x = to.X() - from.X();
        const float y = to.Y() - from.Y();
        const float along = sign * (vertical ? y : x);
        const float aside = std::abs(vertical ? x : y);
        const float away = along + 2.0f * aside;
        if (!to.Is(from) && along >= Least && (aside <= 3.0f * along || !g_bubbles.empty()) &&
            (best == nullptr || away < best_away)) {
            best = &to;
            best_away = away;
        }
    }
    return best;
}

// The next of the map's buttons down its right edge, and around. Its pins have no part.
const Target* NextAtRight(const std::vector<Target>& targets, const Target& from) {
    const auto there = [](const Target& target) { return target.part != 0 && target.X() > 870.0f; };
    const Target* first = nullptr;
    const Target* next = nullptr;
    for (const Target& to : targets) {
        if (!there(to)) {
            continue;
        }
        if (first == nullptr || to.Y() < first->Y()) {
            first = &to;
        }
        if (there(from) && !to.Is(from) && to.Y() > from.Y() &&
            (next == nullptr || to.Y() < next->Y())) {
            next = &to;
        }
    }
    return next != nullptr ? next : first;
}

// The options page's controls are one list from top to bottom, the left column and then the right
// one. The one above or below, or nullptr past either end.
const Target* InList(const std::vector<Target>& targets, const Target& from, bool down) {
    const auto place = [](const Target& target) {
        return std::pair{target.X() >= 480.0f, target.Y()};
    };
    const Target* best = nullptr;
    for (const Target& to : targets) {
        if (to.Is(from) || (place(to) > place(from)) != down) {
            continue;
        }
        if (best == nullptr || (place(to) < place(*best)) == down) {
            best = &to;
        }
    }
    return best;
}

// Where the finger touches a target, and the cursor rests on it.
std::array<float, 2> Middle(const Target& target) {
    const float x = target.slider ? std::lerp(target.left, target.right, target.value) : target.X();
    return {std::clamp(x, 4.0f, 955.0f), std::clamp(target.Y(), 4.0f, 535.0f)};
}

constexpr Target HelpBubble{
    .owner = 0, .part = 0, .left = 0.0f, .top = 80.0f, .right = 80.0f, .bottom = 110.0f};

void MoveLock(bool allowed, bool pause) {
    // The way to the port's settings waits for the release: they would go on with the direction.
    static bool leaves = false;
    // A menu that changes has no targets for a while. A button of the rankings comes back once the
    // server has answered.
    const bool rankings = ShowsRankings();
    const float patience = rankings ? 90.0f : 15.0f;
    // Enough for the game to see the finger down, held and lifted.
    constexpr u32 TapFrames = 4;
    constexpr u32 ProbeFrames = 4;
    // The direction that waits for the bubbles.
    static u32 waits = 0;
    std::vector<Target> targets = TakeTargets();
    u32 direction = Direction();
    const u64 pad = Pad();
    const auto [x, y] = Read<std::array<float, 2>>(pad + PadStick);
    const bool confirms = (Read<u32>(pad + PadPressed) & ConfirmBit()) != 0;
    g_slide.reset();
    if (!allowed || !(pause || WaitsForTab()) || g_sliders) {
        g_bubbles.clear();
        g_probes = waits = 0;
    } else if (!targets.empty()) {
        g_bubbles = targets;
        g_probes = 0;
        direction = direction != 0 ? direction : waits;
        waits = 0;
    } else if (!g_bubbles.empty()) {
        targets = g_bubbles;
    } else if (direction != 0 || (confirms && !pause)) {
        // Without a target to go from each direction leads to the nearest.
        waits = direction != 0 ? direction : ButtonDown;
        g_probes = ProbeFrames;
    }
    if (!allowed) {
        leaves = false;
        g_lock.taps = 0;
        MenuMouse::Point(std::nullopt);
        return;
    }
    if (std::exchange(g_upgrades, false) && g_lock.taps != 0 &&
        (Read<u32>(pad) & ConfirmBit()) != 0) {
        g_lock.taps = std::max(g_lock.taps, 2u);
    }
    const MenuMouse::State& mouse = MenuMouse::Now();
    if (mouse.moved || mouse.pressed || mouse.held || mouse.wheel != 0.0f) {
        // The pad goes on from where the mouse is.
        g_lock = {.target = {.left = mouse.x, .top = mouse.y, .right = mouse.x, .bottom = mouse.y}};
        SettingsPage::Hold(false);
        leaves = false;
    }
    if (direction != 0 && direction != ButtonDown) {
        leaves = false;
    }
    if (leaves && direction == 0 && (Read<u32>(pad) & Directions) == 0 &&
        std::max(std::abs(x), std::abs(y)) <= 0.5f) {
        leaves = false;
        SettingsPage::EnterOwnRows();
        MenuMouse::Point(std::nullopt);
        return;
    }
    // The pad starts at the top left of the options, and in the middle of the select menu.
    if (!g_lock.on && !pause && g_lock.target.X() == 0.0f) {
        g_lock.target = {.left = 480.0f, .top = 270.0f, .right = 480.0f, .bottom = 270.0f};
    }
    const Target* at = nullptr;
    if (g_lock.on && g_lock.taps == 0) {
        const auto same =
            std::ranges::find_if(targets, [](const Target& t) { return t.Is(g_lock.target); });
        at = same != targets.end() ? &*same : nullptr;
        g_lock.missing = at != nullptr ? 0.0f : g_lock.missing + FrameTicks();
        if (g_lock.missing > patience) {
            at = Nearest(targets, g_lock.target);
        }
    }
    if (direction != 0 && g_lock.taps == 0) {
        if (!g_lock.on) {
            at = Nearest(targets, g_lock.target);
        } else if (at != nullptr && at->slider && SettingsPage::Holds() &&
                   (direction & (ButtonLeft | ButtonRight)) != 0) {
            g_slide = {*at->slider, direction == ButtonRight ? 1 : -1};
        } else if (at != nullptr && g_sliders && (direction & (ButtonUp | ButtonDown)) != 0) {
            const bool down = direction == ButtonDown;
            const Target* const next = InList(targets, *at, down);
            // The port's settings come after the last one.
            leaves = next == nullptr && down;
            at = next != nullptr ? next : at;
        } else if (at != nullptr) {
            const Target* const next = Toward(targets, *at, direction);
            at = next != nullptr ? next : at;
        }
    }
    const u64 pressed = pad + PadPressed;
    if (!pause && g_lock.taps == 0 && (Read<u32>(pressed) & ButtonR1) != 0 && !HelpOpen()) {
        const Target* const next = NextAtRight(targets, g_lock.target);
        at = next != nullptr ? next : at;
    }
    if (confirms && !pause && HelpOpen()) {
        // It closes the help, as its bubble says, wherever the pad is. A touch on the bubble does
        // that, which is no target while it shows.
        Write(pressed, Read<u32>(pressed) & ~ConfirmBit());
        g_lock = {.on = true, .target = HelpBubble, .taps = TapFrames};
        return;
    }
    // Where the pad is on nothing yet the button that confirms chooses the nearest target. The
    // pause menu's own bubble takes it there.
    if (!g_lock.on && !pause && confirms) {
        Write(pressed, Read<u32>(pressed) & ~ConfirmBit());
        at = at != nullptr ? at : Nearest(targets, g_lock.target);
    }
    if (at != nullptr) {
        SettingsPage::Hold(SettingsPage::Holds() && at->Is(g_lock.target));
        g_lock.on = true;
        g_lock.target = *at;
        g_lock.missing = 0.0f;
    }
    if (!g_lock.on || g_lock.missing > patience) {
        MenuMouse::Point(std::nullopt);
        return;
    }
    // The button is the lock's alone, also while the lock waits for its target.
    const bool taps = (Read<u32>(pressed) & ConfirmBit()) != 0;
    Write(pressed, Read<u32>(pressed) & ~ConfirmBit());
    if (taps && at != nullptr) {
        if (!at->slider) {
            g_lock.taps =
                at->Holds(std::clamp(at->X(), 0.0f, 960.0f), std::clamp(at->Y(), 0.0f, 540.0f))
                    ? TapFrames
                    : 0;
        } else if ((*g_sliders)[*at->slider].steps == 2) {
            g_slide = {*at->slider, at->value < 0.5f ? 1 : -1};
        } else {
            SettingsPage::Hold(!SettingsPage::Holds());
        }
    }
    MenuMouse::Point(at != nullptr || g_lock.taps != 0 || rankings
                         ? std::optional{Middle(g_lock.target)}
                         : std::nullopt);
}

// Puts the finger where the mouse's button holds it, for a frame at least after each click, or
// where the lock taps, and beside it the second one on a touch screen: the map zooms by both.
void PlaceFinger(bool allowed) {
    static std::array<float, 2> last;
    static bool down = false;
    const MenuMouse::State& mouse = MenuMouse::Now();
    const bool taps = g_lock.taps != 0;
    g_lock.taps -= taps ? 1 : 0;
    const bool clicks = mouse.pressed || mouse.held;
    const bool probes = g_probes != 0;
    g_probes -= probes ? 1 : 0;
    const bool was_down = std::exchange(down, allowed && (taps || clicks || probes));
    if (down) {
        last = taps     ? Middle(g_lock.target)
               : clicks ? std::array{mouse.x, mouse.y}
                        : std::array{1.0f, 1.0f};
    }
    // It is lifted where it was.
    const auto place = [](int finger, bool touches, const std::array<float, 2>& at) {
        (*Common::Singleton<Input::GameControllers>::Instance())[0]->SetTouchpadState(
            finger, touches, std::clamp(at[0] / 960.0f, 0.0f, 1.0f),
            std::clamp(at[1] / 540.0f, 0.0f, 1.0f));
    };
    if (down || was_down) {
        place(0, down, last);
    }
    static std::array<float, 2> second;
    static bool pinches = false;
    const bool pinched = std::exchange(pinches, down && !taps && clicks && mouse.pinch.second);
    if (pinches) {
        second = *mouse.pinch.second;
    }
    if (pinches || pinched) {
        place(1, pinches, second);
    }
}

// The pause menu's bubble leads to the select menu the way the touch pad does from the game.
void FollowMap(bool select, bool pause) {
    const bool asked = PauseMenu::Take(PauseMenu::Request::Map);
    if (select || pause) {
        const u64 pressed = Pressed();
        if (asked) {
            Set(pressed, ButtonTouchPad);
        }
        if (select) {
            g_open_until = {};
        } else if ((Read<u32>(pressed) & ButtonTouchPad) != 0) {
            Set(pressed, ButtonR1);
        }
    } else if (Clock::now() < g_open_until) {
        if (Load<u8>(NoSelect) != 0) {
            g_open_until = {};
        }
        Set(Pressed(), ButtonTouchPad);
    }
}

// Delete asks whether to leave for the desktop in place of the question of the bubble that returns
// to the title, unless that does not open.
void FollowDesktop(bool allowed) {
    static std::optional<Clock::time_point> until;
    const Clock::time_point now = Clock::now();
    if (PauseMenu::Take(PauseMenu::Request::Desktop) && allowed) {
        SettingsPage::AskForDesktop(true);
        Set(Pressed(), ButtonTriangle);
        until = now + std::chrono::seconds{1};
    } else if (until && Load<s32>(Questions) > 0) {
        until.reset();
    } else if (until && now > *until) {
        until.reset();
        SettingsPage::AskForDesktop(false);
    }
}

s32 PS4_SYSV_ABI OpenMap(void*) {
    g_open_until = Clock::now() + OpenTime;
    return 0;
}

// The words are the game's own where one of its captions has them.
Texts::Prompt PromptOf(char what, u32 language) {
    constexpr const char* MapCaption = "map_screen_controls_cross";
    const bool cross = PauseMenu::CrossConfirms();
    const auto icon = [](char button) { return std::string(1, PauseMenu::KeyOf(button)); };
    switch (what) {
    case PromptSelect:
        return {icon('k'), Texts::LabelOf(MapCaption, "k", language)};
    case PromptConfirm:
        return {icon(cross ? 'h' : 'e'), Texts::Say("OK", language)};
    case PromptDrag:
        return {std::string(1, DragIcon),
                Texts::LabelOf("gallery_screen_details_controls_cross", "k", language)};
    case PromptZoom:
        return {(PromptPacks::HasMenuKeys() ? std::string(1, WheelIcon) : "") + icon('A') +
                    icon('B'),
                Texts::LabelOf(MapCaption, "f", language)};
    case PromptScroll:
        return {std::string(1, WheelIcon),
                Texts::LabelOf("map_screen_log_nonavi_scroll_controls_cross", "B", language)};
    case PromptList:
        return {(PromptPacks::HasMenuKeys() ? std::string(1, WheelIcon) : "") + icon('A') +
                    icon('B'),
                Texts::LabelOf("map_screen_log_nonavi_scroll_controls_cross", "B", language)};
    case PromptTabs:
        return {icon('i'), Texts::Say("Switch Tab", language)};
    case PromptButtons:
        return {icon('j'), Texts::Say("Map Buttons", language)};
    default:
        return {icon(cross ? 'e' : 'h'), Texts::LabelOf(MapCaption, "e", language)};
    }
}

const u8* FindText(std::string_view key, u32 language) {
    if (key.starts_with(PromptRow)) {
        const u8* const caption = Texts::Own("map_screen_controls_cross", language);
        const u8* const middle = Texts::Own("conf_title", language);
        if (caption == nullptr || middle == nullptr) {
            return nullptr;
        }
        std::vector<Texts::Prompt> prompts;
        for (const char what : key.substr(PromptRow.size())) {
            prompts.push_back(PromptOf(what, language));
        }
        Texts::Record like = Texts::Decode(caption);
        like.layout = Texts::Decode(middle).layout;
        // A look's first byte is its colour, 0 for the one it is drawn in.
        for (Texts::Run& run : like.runs) {
            run.look[0] = 0;
        }
        return Texts::Keep(Texts::Caption(prompts, like));
    }
    // The American texts have some titles black and centred, on black and with no room for it. The
    // British ones are white and start at their place, as the title of the last list does.
    const bool list = key.starts_with("mission_list_title_type_");
    if ((list || key.starts_with("dialog_title_type_")) && Load<u8>(MenuStyle) == 0) {
        const u8* const own = Texts::Own(std::string{key}.c_str(), language);
        if (own == nullptr) {
            return nullptr;
        }
        Texts::Record record = Texts::Decode(own);
        if (const u8* const last = Texts::Own("mission_list_title_type_02", language);
            list && last != nullptr) {
            record.layout = Texts::Decode(last).layout;
        }
        record.layout[0] = 0;
        for (Texts::Run& run : record.runs) {
            run.look[0] = 0;
        }
        return Texts::Keep(record);
    }
    if (key != MapLabel && key != MapPrompt) {
        return nullptr;
    }
    const u8* const like = Texts::Own(key == MapLabel ? "pause2option" : "prompt_square", language);
    if (like == nullptr) {
        return nullptr;
    }
    Texts::Record record = Texts::Decode(like);
    if (key == MapLabel) {
        return Texts::Keep(Texts::Plain(Texts::Say("Map & Menu", language), record));
    }
    std::ranges::replace(record.text, SquareIcon, PromptPacks::HasMenuKeys() ? MapKeyIcon : R1Icon);
    return Texts::Keep(record);
}

// Shows what the keys or the pad's buttons do on a page of the select menu, in the empty bar above
// it, or in what the title of the rankings leaves of theirs. The mouse has no prompts where the
// pad's show.
void DrawPrompts(std::string row) {
    if (HelpOpen()) {
        return;
    }
    if (!PromptPacks::HasMenuKeys()) {
        std::erase_if(row, [](char what) { return what == PromptDrag || what == PromptScroll; });
    }
    if (const bool pin = Ask(WaitsForPin); pin || WaitsForTab()) {
        std::erase_if(row, [&](char what) {
            return (what == PromptTabs && pin) || what == PromptButtons || what == PromptClose;
        });
    }
    // The game draws the bar after its texts. The page's own texts come last, and it takes them
    // while it is scrolled, here by nothing that shows.
    Screen::ShowBoxes(0.001f, {}, Screen::Menu::VitaOptions);
    const std::string key = std::string(PromptRow) + row;
    const u8* const record = FindText(key, Texts::Shown());
    if (record == nullptr) {
        return;
    }
    // About how wide it is at size 1. Languages with longer words get a smaller row.
    float width = 0.0f;
    for (const char c : Texts::Decode(record).text) {
        const u8 lead = static_cast<u8>(c);
        width += (lead & 0xc0) == 0x80 ? 0.0f : lead < 0xe0 ? 12.7f : 24.0f;
    }
    const bool title = ShowsRankings();
    const float size = title ? std::min(0.8f, 380.0f / width) : std::min(0.9f, 900.0f / width);
    Texts::Draw((title ? 945.0f - width * size / 2 : 480.0f) - Screen::OwnTextShift,
                title ? 25.0f : 36.0f, size, {1.0f, 1.0f, 1.0f, 1.0f}, key);
}

template <u64 Function>
void PS4_SYSV_ABI TouchBox(float x, float y, u64 listener, u8 finger) {
    // The window that starts a challenge is the same with the remastered menus.
    if (Load<u8>(MenuStyle) != 0) {
        return;
    }
    if (ShowsRankings()) {
        if (Function != FingerUp) {
            return;
        }
        // The window under the page counts its fingers. It learns of the lift, off its bubbles.
        x = y = -1000.0f;
    }
    using Touch = void PS4_SYSV_ABI (*)(float, float, u64, u8);
    Core::Recompiled::Call(reinterpret_cast<Touch>(g_base + Function - Hooks::CodeBase), x, y,
                           listener + BoxTouch, finger);
}

void PS4_SYSV_ABI BeforeBox(u32, const Hooks::Registers*, u64) {
    const auto set = [](u64 bubble, u32 bit) {
        Write(g_base + bubble + BubbleButton - Hooks::CodeBase, bit);
    };
    set(BubbleBack, Load<u32>(CancelButton));
    for (const u64 bubble : BubblesRight) {
        set(bubble, Load<u32>(ConfirmButton));
    }
    set(BubbleRankings, SquareButton);
}

// Stands in for the remastered select menu, whose size it has: its functions do nothing but run the
// PS Vita's rankings. The game asks at 0x50 whether it is open.
struct NoMenu {
    const std::array<u64(PS4_SYSV_ABI*)(u64, u64, u64), 32>* functions;
    std::array<u64, 9> unused;
    s32 open;
    std::array<u32, 39> rest;
};
static_assert(offsetof(NoMenu, open) == 0x50 && sizeof(NoMenu) == 0xf0);
extern NoMenu g_no_menu;

// The challenge whose rankings show, whether their page has started, whether the menu was open
// before, and what is left to do of a frame of them, for which Kat's home also asks.
struct Rankings {
    u64 mission = 0;
    bool runs = false;
    s32 was_open = 0;
    bool updates = false;
    bool draws = false;
};
Rankings g_rankings;

u64 CallPage(u64 page, u64 function, u64 first = 0, u64 second = 0) {
    using Function = u64 PS4_SYSV_ABI (*)(u64, u64, u64);
    return Core::Recompiled::Call(reinterpret_cast<Function>(Read<u64>(Read<u64>(page) + function)),
                                  page, first, second);
}

template <typename T>
void Store(u64 address, T value) {
    Write(g_base + address - Hooks::CodeBase, value);
}

const char* TextOf(u64 mission, const char* key) {
    return Call<const char*>(MissionText, mission, key, "");
}

// The page forgets where the scores come from when it closes.
void StartRankings(u64 page, u64 client) {
    const u64 mission = g_rankings.mission;
    const float best =
        Call<float>(MissionFlag, -1.0f, mission, "hi_score_flag", Call<u64>(MissionFlags), u8{1});
    const s32 score = static_cast<s32>(best);
    Store(RankingsName, TextOf(mission, "missionnametext_id_2"));
    Store<s32>(RankingsKind, Call<u8>(IsTime, TextOf(mission, "score_type")));
    Store<s32>(RankingsBoard, Call<s32>(MissionNumber, mission) - 1);
    Store<s32>(RankingsBest, score > 0 && score != NoBest ? score : -1);
    Store(RankingsClient, client);
    CallPage(page, PageLoad);
    CallPage(page, PagePlay, reinterpret_cast<u64>("ranking_run"));
    g_rankings.runs = true;
}

void EndRankings() {
    Store<u8>(RankingsShow, 0);
    g_no_menu.open = g_rankings.was_open;
}

// Leaves as a touch on its button does.
void LeaveRankings() {
    if (!g_rankings.runs) {
        EndRankings();
        return;
    }
    const u64 page = Load<u64>(RankingsPage);
    if (Read<s32>(page + RankingsPhase) == 1 && Read<s32>(page + RankingsStep) < RankingsLeaves) {
        Write(page + RankingsFinger, TouchAsked);
        Write(page + RankingsButton, RankingsBack);
        Write<u8>(page + RankingsTouched, 1);
    }
}

// R2 and L2 move the list by 15 rows a second, the wheel by three a notch.
void ScrollRankings(u64 page) {
    if (!g_free || Read<s32>(page + RankingsPhase) != 1 ||
        Read<s32>(page + RankingsStep) != RankingsListed) {
        return;
    }
    const float ticks = FrameTicks();
    const float row = Read<float>(page + RankingsRow);
    const u32 held = Read<u32>(Pad()) & (ButtonL2 | ButtonR2);
    if (held == ButtonL2 || held == ButtonR2) {
        const float way = (held == ButtonR2 ? 0.25f : -0.25f) * ticks * row;
        Write(page + RankingsScroll, Read<float>(page + RankingsScroll) + way);
        Write(page + RankingsSpeed, 0.0f);
    } else {
        // The page adds the speed once a frame, and keeps 0.9 of it for each tick before that.
        const float keeps = std::pow(0.9f, ticks);
        const float way = -3.0f * MenuMouse::Now().wheel * row;
        Write(page + RankingsSpeed,
              Read<float>(page + RankingsSpeed) + way * (1.0f - keeps) / keeps);
    }
}

u64 PS4_SYSV_ABI UpdateRankings(u64, u64, u64) {
    if (!ShowsRankings() || !std::exchange(g_rankings.updates, false)) {
        return 0;
    }
    const u64 page = Load<u64>(RankingsPage);
    if (!g_rankings.runs) {
        // The score just made goes to the server first.
        const u64 client = Call<u64>(ScoreClient);
        if (Call<u8>(ScoreBusy, client) != 0) {
            return 0;
        }
        StartRankings(page, client);
    }
    ScrollRankings(page);
    CallPage(page, MenuUpdate);
    const s32 state = Read<s32>(page + PageState);
    if (state != PageRuns && (state != PageCloses || Read<u8>(page + RankingsKept) == 0)) {
        EndRankings();
        return 0;
    }
    if (g_free && Read<u8>(page + RankingsCover) != 0) {
        DrawPrompts("solc");
    }
    return 0;
}

// The page also finds out what is touched as it draws.
u64 PS4_SYSV_ABI DrawRankings(u64, u64, u64 frame) {
    if (ShowsRankings() && g_rankings.runs && std::exchange(g_rankings.draws, false)) {
        const u64 page = Load<u64>(RankingsPage);
        CallPage(page, MenuDraw, Read<u64>(page + PagePlane), frame);
    }
    return 0;
}

constexpr auto NoFunctions = [] {
    std::array<u64(PS4_SYSV_ABI*)(u64, u64, u64), 32> functions;
    functions.fill([](u64, u64, u64) PS4_SYSV_ABI -> u64 { return 0; });
    functions[MenuUpdate / sizeof(u64)] = &UpdateRankings;
    functions[MenuDraw / sizeof(u64)] = &DrawRankings;
    return functions;
}();
NoMenu g_no_menu{.functions = &NoFunctions};
// Until when the select menu may take to open from Kat's home.
Clock::time_point g_travel_until{};
bool g_leaves_home = false;

using MenuFunction = void PS4_SYSV_ABI (*)(NoMenu*, u64);
MenuFunction g_open_rankings = nullptr;
MenuFunction g_open_travel = nullptr;

void PS4_SYSV_ABI OnOpenRankings(NoMenu* menu, u64 mission) {
    if (menu != &g_no_menu) {
        Core::Recompiled::Call(g_open_rankings, menu, mission);
        return;
    }
    const u64 page = Load<u64>(RankingsPage);
    const s32 board = Call<s32>(MissionNumber, mission) - 1;
    g_rankings = {.mission = mission, .was_open = menu->open};
    if (page == 0 || static_cast<u8>(CallPage(page, PageExists)) == 0 || board < 0 ||
        board >= BoardCount || Read<u8>(Call<u64>(ScoreClient) + ScoreReady) == 0) {
        LOG_ERROR(Input, "GRRport: no page or board for the rankings of challenge {}", board + 1);
        EndRankings();
        return;
    }
    menu->open = 1;
}

// The PS Vita's map still travels where it opens from there.
void PS4_SYSV_ABI OnOpenTravel(NoMenu* menu, u64 id) {
    if (menu != &g_no_menu) {
        Core::Recompiled::Call(g_open_travel, menu, id);
        return;
    }
    using Ready = u8 PS4_SYSV_ABI (*)(const char*);
    using Open = void PS4_SYSV_ABI (*)(const char*, u32);
    if (Core::Recompiled::Call(reinterpret_cast<Ready>(g_base + IsReady - Hooks::CodeBase),
                               "select") != 0) {
        Core::Recompiled::Call(reinterpret_cast<Open>(g_base + OpenComic - Hooks::CodeBase),
                               "select", 0);
        g_travel_until = Clock::now() + std::chrono::seconds{1};
        menu->open = 1;
    }
}

void PS4_SYSV_ABI BeforeHome(u32, const Hooks::Registers* registers, u64) {
    if (g_no_menu.open != 0 && !ShowsRankings()) {
        g_no_menu.open = ComicOpen("select") || Clock::now() < g_travel_until ? 1 : 0;
        g_leaves_home = g_no_menu.open != 0 && Read<u8>(registers->rdi + HomeLeaves) != 0;
    }
}

// Scrolls the text of a pin's window by the wheel, or by up and down, which its bubbles in their
// one row do not take.
void ScrollBox() {
    const u64 text = Load<u64>(BoxText);
    if (text == 0 || Read<u32>(text + BoxTextState) >= 2 ||
        Read<float>(text + BoxTextHeight) <= Read<float>(text + BoxTextShows)) {
        return;
    }
    // The game adds the speed to the scroll once a frame, and keeps 0.85 of it for each tick.
    const float ticks = FrameTicks();
    const float push = 40.0f * (1.0f - std::pow(0.85f, ticks)) * MenuMouse::Now().wheel;
    const u32 held = Read<u32>(Pad()) & (ButtonUp | ButtonDown);
    const float stick = Read<std::array<float, 2>>(Pad() + PadStick)[1];
    const bool up = held == ButtonUp || stick > 0.5f;
    const bool down = held == ButtonDown || stick < -0.5f;
    Write(text + BoxTextSpeed, up     ? 4.0f * ticks
                               : down ? -4.0f * ticks
                                      : Read<float>(text + BoxTextSpeed) + push);
}

// The PS4's scrollbar always had its whole length and stood still: its meshes are beside the parts
// that move, not on them, and the curves of both lengths are flat. The game sets their times, with
// the whole length at the end.
void PS4_SYSV_ABI BeforeModel(u32, const Hooks::Registers* registers, u64) {
    const u64 model = registers->rdi;
    if (Read<u32>(Read<u64>(model + ModelData) + DataChannelCount) != ScrollbarChannels) {
        return;
    }
    const u64 parts = Read<u64>(model + ModelParts);
    for (const ScrollbarLength& length : ScrollbarLengths) {
        const u64 channel = Read<u64>(model + ModelChannels) + length.channel * ChannelBytes;
        const u64 data = Read<u64>(channel + ChannelData);
        const u32 index = Read<u32>(data + ChannelPart);
        const u64 part = parts + index * PartBytes;
        if (Read<u32>(Read<u64>(part + PartData) + PartName) != length.name) {
            return;
        }
        const u64 mesh = Read<u64>(parts + length.mesh * PartBytes + PartData);
        if (Read<u32>(mesh + PartName) != length.mesh_name) {
            return;
        }
        Write(mesh + PartParent, index);
        const double frame = Read<double>(channel + ChannelTime) * ChannelRate;
        Write(part + PartHeight, static_cast<float>(frame / Read<u32>(data + ChannelFrames)));
        Write<u32>(channel + ChannelPosed, 1);
    }
}

void PS4_SYSV_ABI BeforeComics(u32, const Hooks::Registers*, u64) {
    g_free = false;
    if (Load<u8>(MenuStyle) != 0) {
        return;
    }
    const bool select = ComicOpen("select");
    const bool pause = ComicOpen(PauseComic);
    const bool rankings = ShowsRankings();
    g_rankings.updates = g_rankings.draws = rankings;
    const bool open = select || pause || rankings;
    g_last_frame.store(open ? Clock::now().time_since_epoch().count() : 0,
                       std::memory_order_relaxed);
    const bool free = g_free = open && Load<s32>(Questions) <= 0;
    // The options page may show the port's rows, which take the mouse themselves.
    MenuMouse::Look(free);
    // The rankings start without a target. After them the lock is back where it was.
    static std::optional<Lock> before_rankings;
    if (rankings && !before_rankings) {
        before_rankings = std::exchange(g_lock, {});
    } else if (!rankings && before_rankings) {
        g_lock = *std::exchange(before_rankings, std::nullopt);
    }
    if (!open) {
        g_lock = {};
    }
    // The bubbles of a pin's window have buttons of their own.
    const bool box = Load<u8>(BoxOpen) != 0 && !rankings;
    MoveLock(free && !box && !SettingsPage::ShowsOwnRows(), pause && !select);
    // The options page takes the same button for its reset.
    FollowDesktop(free && pause && !select && !g_sliders);
    g_sliders.reset();
    PlaceFinger(free && !SettingsPage::ShowsOwnRows());
    FollowMap(select, pause);
    if (!free) {
        return;
    }
    if (box) {
        ScrollBox();
    }
    // The game's time stands still in the pause menu.
    if ((Read<u32>(Pad()) & Directions) == 0) {
        for (u32 i = 0; i < ComicCount; ++i) {
            Write<u64>(g_base + ComicMoved - Hooks::CodeBase + i * ComicBytes, 0);
        }
    }
    const u64 pressed = Pressed();
    if (MenuMouse::TakeBack()) {
        Set(pressed, CancelBit());
    }
    if (rankings) {
        if ((Read<u32>(pressed) & CancelBit()) != 0) {
            Write(pressed, Read<u32>(pressed) & ~CancelBit());
            LeaveRankings();
        }
        return;
    }
    // The select menu closes on the touch pad alone.
    if (select && !box && (g_leaves_home || (Read<u32>(pressed) & CancelBit()) != 0)) {
        Set(pressed, ButtonTouchPad);
    }
}

// Keeps what the lock wants to know of the sliders, and does with them what it asked for.
void FollowSliders(u64 page) {
    std::array<Slider, SliderCount>& sliders = g_sliders.emplace();
    for (u32 i = 0; i < SliderCount; ++i) {
        const u64 slider = Read<u64>(page + OptionsSliders + i * sizeof(u64));
        const s32 steps = Read<s32>(slider + SliderSteps);
        if (g_slide && g_slide->first == i && steps > 1) {
            if (Read<u8>(slider + SliderMeasured) == 0) {
                using Measure = void PS4_SYSV_ABI (*)(u64);
                Core::Recompiled::Call(
                    reinterpret_cast<Measure>(g_base + MeasureSlider - Hooks::CodeBase), slider);
            }
            const s32 step =
                std::clamp(Read<s32>(slider + SliderStep) + g_slide->second, 0, steps - 1);
            const float value = static_cast<float>(step) / static_cast<float>(steps - 1);
            using Move = void PS4_SYSV_ABI (*)(float, u64);
            Core::Recompiled::Call(reinterpret_cast<Move>(g_base + SetSlider - Hooks::CodeBase),
                                   std::lerp(Read<float>(slider + SliderLeft),
                                             Read<float>(slider + SliderRight), value),
                                   slider);
        }
        const u64 comic = Read<u64>(slider + SliderComic);
        const u64 name = comic + ComicName;
        sliders[i] = {
            .comic = Read<u64>(comic + ComicNameRoom) > 15 ? Read<u64>(name) : name,
            .value = Read<float>(slider + SliderValue),
            .steps = steps,
        };
    }
    g_slide.reset();
}

// Adds a part of a comic that takes touch now.
void PS4_SYSV_ABI OnTouchTest(u32, const Hooks::Registers* registers, u64) {
    const u64 touch = registers->rdx;
    const u32 name = Read<u32>(registers->rcx + NodeName);
    if (!g_free || Read<u32>(touch + TouchHit) > TouchAsked || name == NoName) {
        return;
    }
    // What is under the rankings still asks.
    if (ShowsRankings() &&
        !std::string_view{Read<const char*>(touch + TouchComic)}.starts_with(RankingsButtons)) {
        return;
    }
    const auto box = Read<std::array<float, 6>>(registers->rdi);
    const auto matrix = Read<std::array<float, 16>>(registers->rsi);
    Target target{Read<u64>(touch + TouchComic),        Read<u64>(touch + TouchNames) + name,
                  std::numeric_limits<float>::max(),    std::numeric_limits<float>::max(),
                  std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest()};
    for (u32 corner = 0; corner < 8; ++corner) {
        const auto at = [&](u32 column) {
            return box[corner & 1] * matrix[column] +
                   box[2 + (corner >> 1 & 1)] * matrix[4 + column] +
                   box[4 + (corner >> 2)] * matrix[8 + column] + matrix[12 + column];
        };
        const float w = at(3);
        if (!(w > 0.0f)) {
            return;
        }
        const float x = 480.0f + 480.0f * at(0) / w;
        const float y = 270.0f - 270.0f * at(1) / w;
        target.left = std::min(target.left, x);
        target.right = std::max(target.right, x);
        target.top = std::min(target.top, y);
        target.bottom = std::max(target.bottom, y);
    }
    // A list goes on for a row above and below the screen.
    constexpr float Beyond = 200.0f;
    if (target.right > 0.0f && target.left < 960.0f && target.bottom > -Beyond &&
        target.top < 540.0f + Beyond) {
        g_parts.push_back(target);
    }
}

// A target around a place in the menus' measure: -1 to 1 across the screen, and up it.
Target Around(u64 owner, float x, float y, float width, float height) {
    const float middle = 480.0f + 480.0f * x;
    const float level = 270.0f - 270.0f * y;
    return {
        owner, 0, middle - width / 2, level - height / 2, middle + width / 2, level + height / 2};
}

bool Locked(u64 owner) {
    return g_lock.on && g_lock.taps == 0 && g_lock.target.owner == owner;
}

// Adds the pins that take touch now, and moves the map until the one the lock is on is in view.
void AddPins(u64 map, bool ring) {
    if (!ring && Read<u8>(map + MapTravels) == 0 && Read<u32>(map + MapLevel) == 0) {
        return;
    }
    using Floats = std::array<float, 2>;
    const Floats half = Load<Floats>(MapHalf);
    const Floats middle = Load<Floats>(MapMiddle);
    const Floats from = Load<Floats>(CityFrom);
    const Floats to = Load<Floats>(CityTo);
    const float zoom = Read<float>(map + MapZoom);
    const auto add = [&](u64 pin) {
        using Shows = u8 PS4_SYSV_ABI (*)(u64);
        if ((Read<u32>(pin + PinType) & ~1u) == 8 ||
            Core::Recompiled::Call(reinterpret_cast<Shows>(Read<u64>(Read<u64>(pin) + PinShows)),
                                   pin) == 0) {
            return;
        }
        const Floats place = Read<Floats>(pin + PinPlace);
        Floats centre = Read<Floats>(map + MapCentre);
        Floats at;
        for (u32 i = 0; i < 2; ++i) {
            at[i] = (place[i] - (middle[i] + centre[i] - (from[i] + to[i]) / 2)) * zoom / half[i];
        }
        // It is touched above its tip.
        at[1] += 16.0f / 272.0f;
        g_places.push_back(Around(pin, at[0], at[1], 40.0f, 40.0f));
        if (!ring && Locked(pin)) {
            constexpr float Edge = 0.7f;
            constexpr float Ease = 0.2f;
            for (u32 i = 0; i < 2; ++i) {
                centre[i] += Ease * (at[i] - std::clamp(at[i], -Edge, Edge)) * half[i] / zoom;
            }
            Write(map + MapCentre, centre);
        }
    };
    if (ring) {
        const u64 end = map + MapRingPins;
        for (u64 entry = Read<u64>(end + 8); entry != end; entry = Read<u64>(entry + 8)) {
            add(Read<u64>(entry + 0x10));
        }
    } else {
        const u64 end = Read<u64>(map + MapPins);
        for (u64 pin = Read<u64>(end + PinNext); pin != end; pin = Read<u64>(pin + PinNext)) {
            add(pin);
        }
    }
}

// Adds the cards, and scrolls until the one the lock is on is one of the three in the middle.
void AddCards(u64 page) {
    using Floats = std::array<float, 2>;
    for (u32 column = 0; column < MissionsColumns; ++column) {
        const u64 places = page + MissionsPlaces + column * MissionsPlaceBytes;
        const std::array<Floats, 3> at{Read<Floats>(places - 0x10), Read<Floats>(places),
                                       Read<Floats>(places + 0x10)};
        const u64 scroll_at = page + MissionsScrolls + column * sizeof(float);
        const float scroll = Read<float>(scroll_at);
        const auto cards =
            Read<std::array<u64, 2>>(page + MissionsCards + column * MissionsCardsBytes);
        for (u64 entry = cards[0]; entry != cards[1]; entry += sizeof(u64)) {
            const u64 card = Read<u64>(entry);
            const float number = static_cast<float>(Read<s32>(card + CardNumber));
            const float below = number - scroll;
            const Floats& from = below >= 0.0f ? at[1] : at[0];
            const Floats& to = below >= 0.0f ? at[2] : at[1];
            const float part = below >= 0.0f ? below : below + 1.0f;
            g_places.push_back(Around(card, std::lerp(from[0], to[0], part) / HalfWidth,
                                      std::lerp(from[1], to[1], part) / HalfHeight, 287.0f,
                                      134.0f));
            if (std::abs(below) > 1.0f && Locked(card) && Read<s32>(page + MissionsDragged) == 3) {
                const float wanted = std::clamp(scroll, number - 1.0f, number + 1.0f);
                const float left = wanted - scroll;
                Write(scroll_at, std::abs(left) < 0.01f ? wanted : scroll + 0.25f * left);
                Write(page + MissionsSpeeds + column * sizeof(float), 0.0f);
            }
        }
    }
}

void PS4_SYSV_ABI BeforeOptions(u32, const Hooks::Registers* registers, u64) {
    const u64 page = registers->rdi;
    if (Read<u8>(page + OptionsShow) == 0 || Read<s32>(page + OptionsState) != OptionsLoaded ||
        Read<s32>(page + OptionsChosen) != -1 || Load<s32>(Questions) > 0) {
        return;
    }
    FollowSliders(page);
    const u32 pressed = Read<u32>(Pressed());
    if ((pressed & CancelBit()) != 0) {
        // It lets go of a slider first.
        if (SettingsPage::Holds()) {
            SettingsPage::Hold(false);
        } else {
            Set(page + OptionsTouched, TouchedBack);
        }
    } else if ((pressed & ButtonTriangle) != 0 && !SettingsPage::ShowsOwnRows()) {
        Set(page + OptionsTouched, TouchedReset);
    }
}

// The wheel makes the map larger or smaller by some 14% a notch, R2 and L2 fourfold in a second.
void PS4_SYSV_ABI BeforeMap(u32, const Hooks::Registers* registers, u64) {
    static Clock::time_point last;
    const Clock::time_point now = Clock::now();
    const float seconds = std::min(std::chrono::duration<float>(now - last).count(), 0.05f);
    last = now;
    const u64 map = registers->rdi;
    if (!g_free || static_cast<u8>(registers->rsi) != 0 || Read<s32>(map + MapState) != MapReady ||
        Read<u8>(map + MapAsks) != 0) {
        return;
    }
    const s32 ring = Read<s32>(map + MapRing);
    const bool plain = Read<u32>(map + MapLevel) <= 1;
    const bool zooms = plain && (ring == 0 || ring == 3);
    DrawPrompts(zooms ? "sodztrc" : "sotrc");
    if (!plain) {
        return;
    }
    if (ring != 1 && !HelpOpen() && !WaitsForTab()) {
        AddPins(map, ring == 2);
    }
    if (zooms) {
        const u32 held = Read<u32>(Pad());
        const float push = 0.05f * MenuMouse::Now().wheel +
                           0.5f * seconds * ((held & ButtonR2) != 0 ? 1.0f : 0.0f) -
                           0.5f * seconds * ((held & ButtonL2) != 0 ? 1.0f : 0.0f);
        // The frame rate patch scales the way of a speed as for a pinch, which sets it anew in each
        // frame: a single push would go further in shorter frames.
        const float ticks = FrameTicks();
        const float even = 0.5f * ticks / (1.0f - std::pow(0.5f, ticks));
        Write(map + MapZoomSpeed,
              Read<float>(map + MapZoomSpeed) + even * push * Read<float>(map + MapZoom));
    }
}

// The speed of a list that goes on by so far: it falls by a tenth a frame, and the list stands once
// it is below the least one.
float ListSpeed(float speed, float distance, float least) {
    if (distance == 0.0f) {
        return speed;
    }
    return speed + distance / 9.0f +
           (speed * distance <= 0.0f ? std::copysign(least, distance) : 0.0f);
}

// The wheel moves the column under the mouse by a card a notch.
void PS4_SYSV_ABI BeforeMissions(u32, const Hooks::Registers* registers, u64) {
    const u64 page = registers->rdi;
    Write(page + MissionsDragged, std::min(Read<u32>(page + MissionsDragged), MissionsColumns));
    if (!g_free || static_cast<u8>(registers->rsi) != 0 ||
        Read<s32>(page + MissionsState) != MissionsReady) {
        return;
    }
    if (Read<u64>(page + MissionsOpened) != 0) {
        return;
    }
    DrawPrompts("sowtc");
    if (!HelpOpen()) {
        AddCards(page);
    }
    const MenuMouse::State& mouse = MenuMouse::Now();
    const auto away = [&](u32 column) {
        const float x = Read<float>(page + MissionsPlaces + column * MissionsPlaceBytes);
        return std::abs(x / HalfWidth - (mouse.x / 480.0f - 1.0f));
    };
    u32 nearest = 0;
    for (u32 column = 1; column < MissionsColumns; ++column) {
        nearest = away(column) < away(nearest) ? column : nearest;
    }
    // The frame rate patch divides the way of a speed by a frame's ticks where there are more than
    // one. A bit short of the least speed the game goes on to the next whole card by itself.
    const u64 speed = page + MissionsSpeeds + nearest * sizeof(float);
    Write(speed,
          ListSpeed(Read<float>(speed), -mouse.wheel * std::max(FrameTicks(), 1.0f), 0.015f));
}

void PS4_SYSV_ABI BeforeCustomize(u32, const Hooks::Registers* registers, u64) {
    const u64 page = registers->rdi;
    if (!g_free || Read<s32>(page + CustomizeState) != CustomizeReady ||
        Read<s32>(page + CustomizeShows) != 1) {
        return;
    }
    if (Read<u8>(page + CustomizeAsks) != 0) {
        g_upgrades = true;
        if ((Read<u32>(Pressed()) & CancelBit()) != 0 &&
            Read<s32>(page + CustomizeStep) == CustomizeWaits && Load<s32>(UpgradeChosen) == 0 &&
            Load<s32>(UpgradeBuys) == 0) {
            Write(g_base + UpgradeChosen - Hooks::CodeBase, UpgradeLeaves);
        }
        return;
    }
    DrawPrompts("sowtc");
    const float distance = -MenuMouse::Now().wheel * Read<float>(page + CustomizeRowHeight);
    Write(page + CustomizeSpeed, ListSpeed(Read<float>(page + CustomizeSpeed), distance, 0.01f));
    // The row the lock is on comes whole into view. The tabs are left of the rows.
    const Target& row = g_lock.target;
    const float over = std::max(row.bottom - 540.0f, 0.0f) + std::min(row.top, 0.0f);
    if (g_lock.on && g_lock.taps == 0 && row.X() > 120.0f && std::abs(over) > 8.0f) {
        Write(page + CustomizeSpeed, 0.0f);
        Write(page + CustomizeScroll, Read<float>(page + CustomizeScroll) + 0.2f * over / 270.0f);
    }
}

} // namespace

bool Open() {
    const Clock::rep last = g_last_frame.load(std::memory_order_relaxed);
    return last != 0 && Clock::now() - Clock::time_point{Clock::duration{last}} < Gone;
}

void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    g_base = module_base;
    const auto ok = [](Hooks::Result result) {
        return result == Hooks::Result::Hooked || result == Hooks::Result::Chained;
    };
    Write(module_base + NewMenu - Hooks::CodeBase, &g_no_menu);
    const auto replace = [&](const Hooks::Entry& entry, MenuFunction target, MenuFunction& kept) {
        const void* original = nullptr;
        const bool replaced = ok(Hooks::Replace(module_base, entry, c, capacity,
                                                reinterpret_cast<const void*>(target), &original));
        kept = reinterpret_cast<MenuFunction>(const_cast<void*>(original));
        return replaced;
    };
    if (!ok(Hooks::ObserveEntry(module_base, UpdateHome, c, capacity, &BeforeHome, 0)) ||
        !replace(OpenRankings, &OnOpenRankings, g_open_rankings) ||
        !replace(OpenTravel, &OnOpenTravel, g_open_travel)) {
        LOG_ERROR(Input, "GRRport: the select menu's calls are not the expected code");
    }
    if (!ok(Hooks::ObserveEntry(module_base, UpdateComics, c, capacity, &BeforeComics, 0)) ||
        !ok(Hooks::ObserveEntry(module_base, UpdateOptions, c, capacity, &BeforeOptions, 0)) ||
        !ok(Hooks::ObserveEntry(module_base, TestTouch, c, capacity, &OnTouchTest, 0)) ||
        !ok(Hooks::ObserveEntry(module_base, UpdateModel, c, capacity, &BeforeModel, 0)) ||
        !ok(Hooks::ObserveEntry(module_base, UpdateMap, c, capacity, &BeforeMap, 0)) ||
        !ok(Hooks::ObserveEntry(module_base, UpdateMissions, c, capacity, &BeforeMissions, 0)) ||
        !ok(Hooks::ObserveEntry(module_base, UpdateCustomize, c, capacity, &BeforeCustomize, 0)) ||
        !ok(Hooks::ObserveEntry(module_base, OpenBox, c, capacity, &BeforeBox, 0)) ||
        !ok(Hooks::Replace(module_base, PressBox, c, capacity,
                           reinterpret_cast<const void*>(&TouchBox<FingerDown>))) ||
        !ok(Hooks::Replace(module_base, ReleaseBox, c, capacity,
                           reinterpret_cast<const void*>(&TouchBox<FingerUp>)))) {
        LOG_ERROR(Input, "GRRport: the PS Vita menus are not the expected code");
        return;
    }
    Texts::Add(&FindText);
    Comics::Change(PauseComic, PauseScript, TitleComic::MapChunks,
                   [](std::span<const TitleComic::Chunk> table, const TitleComic::ReadFile& read) {
                       return TitleComic::AddMap(table, read, MapBubble);
                   });
    Scripts::Change(PauseScript,
                    {{NoTouch, Touch},
                     {Circle, MenuCircle},
                     {Triangle, MenuTriangle},
                     {Cross, MenuCross},
                     {Square, MenuSquare},
                     {SetOption, SetMap},
                     {Square2Option, R1ToMap},
                     {RunOptions, PromptsRunOptions},
                     {OpenPause, PromptsOpenPause}},
                    {{"grrportOpenMap", &OpenMap}});
    Scripts::Change(SelectScript, {{Forward, TabsForward}, {OpenPause, PromptsOpenSelect}});
}

} // namespace GrrPort::Grr::VitaMenus
