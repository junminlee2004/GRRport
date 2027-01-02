// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include <SDL3/SDL_events.h>

#include "common/logging/log.h"
#include "graphics/grrport/grr/back_prompts.h"
#include "graphics/grrport/grr/comics.h"
#include "graphics/grrport/grr/menu_mouse.h"
#include "graphics/grrport/grr/scripts.h"
#include "graphics/grrport/grr/texts.h"
#include "graphics/grrport/grr/title_comic.h"
#include "graphics/grrport/grr/title_exit.h"

namespace GrrPort::Grr::TitleExit {

namespace {

constexpr const char* TitleName = "title";
constexpr const char* TitleScript = "/menu/title.lua";

// What title.lua gets. ExitGuard stands in front of the script's own steps between the buttons
// and handles those that lead to or from the exit button; buttons go New Game, Continue, Gallery,
// Credits, Exit. MouseStep does with the mouse what the steps and OnForward do with the pad.
constexpr std::string_view PlayIn = R"(ComicDemo:playAnim(gcd.name, gcd.name, "buttonin_free"))";
constexpr std::string_view PlayInExit =
    R"(ComicDemo:playAnim(gcd.name, gcd.name, "buttonin_free") )"
    R"(ComicDemo:playAnim(gcd.name, gcd.name, "buttonin_exit"))";
constexpr std::string_view PlayOut = R"(ComicDemo:playAnim(gcd.name, gcd.name, "buttonout_free"))";
constexpr std::string_view PlayOutExit =
    R"(ComicDemo:playAnim(gcd.name, gcd.name, "buttonout_free") )"
    R"(ComicDemo:playAnim(gcd.name, gcd.name, "buttonout_exit"))";
constexpr std::string_view PlayActiveOut =
    R"(ComicDemo:playAnim(gcd.name, gcd.name, "activebuttonout_free"))";
constexpr std::string_view PlayActiveOutExit =
    R"(ComicDemo:playAnim(gcd.name, gcd.name, "activebuttonout_free") )"
    R"(ComicDemo:playAnim(gcd.name, gcd.name, "buttonout_exit"))";
constexpr std::string_view LastButton = R"(commands = {"disable_action", "enable_action"},)";
constexpr std::string_view LastButtons = R"(commands = {"disable_action", "enable_action"}, }, )"
                                         R"({ state = -1, id = "btn05ex", desc = "Exit", )"
                                         R"(commands = {"disable_exit", "enable_exit"},)";
constexpr std::string_view Up = "OnNavUp = function()";
constexpr std::string_view GuardUp =
    R"(ExitGuard = function(step) )"
    R"(local gm = GameDatabase:get("Menu", "GrandMother") )"
    R"(if gm == "ExitToDesktop" then return true end )"
    R"(if not grrportExitShown() or gcd.execute_action or gm == "Credit" or gm == "Gallery" )"
    R"(or gm == "GalleryNotAvailable" or gm == "GalleryLoad" or gm == "Load" )"
    R"(or gm == "NewGame" then return false end )"
    R"(local to = nil )"
    R"(if step < 0 and gcd.current_button == "btn01sm" then to = "btn05ex" )"
    R"(elseif step < 0 and gcd.current_button == "btn05ex" then to = "btn02cv" )"
    R"(elseif step > 0 and gcd.current_button == "btn02cv" then to = "btn05ex" )"
    R"(elseif step > 0 and gcd.current_button == "btn05ex" then to = "btn01sm" end )"
    R"(if to == nil then return false end )"
    R"(gcd.SetActiveButton(to) Sound:pulse("sys_select") return true end, )"
    R"(MouseStep = function() )"
    R"(local gm = GameDatabase:get("Menu", "GrandMother") )"
    R"(if gm == "Load" or gm == "GalleryLoad" or gm == "Gallery" or gm == "NewGame" )"
    R"(then return end )"
    R"(local pressed, back, moved, wide, new, continue, gallery, credits, exit = )"
    R"(grrportTitleMouse() )"
    R"(gcd.skip = pressed or back )"
    R"(if gcd.touch_name ~= "" or gcd.execute_action or buttons_sliding_in )"
    R"(or gcd.current_button == "" or gcd.bgm_state == 0 then return end )"
    R"(local to = new and "btn01sm" or credits and "btn02cv" )"
    R"(or exit and grrportExitShown() and "btn05ex" )"
    R"(or gcd.has_save_data and (continue and "btn03am" or gallery and "btn04") )"
    R"(if not to or not (moved or pressed) or wide and to ~= gcd.current_button )"
    R"(then return end )"
    R"(if to ~= gcd.current_button then )"
    R"(gcd.SetActiveButton(to) Sound:pulse("sys_select") end )"
    R"(if pressed then gcd.OnForward() end end, )"
    R"(OnNavUp = function())";
constexpr std::string_view Step = "action(cutno)";
constexpr std::string_view StepMouse = "action(cutno) gcd.MouseStep()";
constexpr std::string_view Credits = R"(if not TextViewer:show("staff") then)";
constexpr std::string_view CreditsSkip =
    R"(grrportCreditsBack() if gcd.skip or not TextViewer:show("staff") then)";
constexpr std::string_view Left = "OnNavLeft = function()";
constexpr std::string_view GuardLeft =
    "OnNavLeft = function() if gcd.ExitGuard(-1) then return 0 end";
constexpr std::string_view Right = "OnNavRight = function()";
constexpr std::string_view GuardRight =
    "OnNavRight = function() if gcd.ExitGuard(1) then return 0 end";
constexpr std::string_view Forward = "OnForward = function()";
constexpr std::string_view GuardForward =
    "OnForward = function() if gcd.ExitGuard(0) then return 0 end";
constexpr std::string_view Press = R"(ComicDemo:playAnim(gcd.name, gcd.name, "press_gallery"))";
constexpr std::string_view PressExit = R"(ComicDemo:playAnim(gcd.name, gcd.name, "press_gallery") )"
                                       R"(elseif gcd.current_button == "btn05ex" then )"
                                       R"(ComicDemo:playAnim(gcd.name, gcd.name, "press_exit"))";
constexpr std::string_view Execute = "gcd.touch_name = gcd.current_button";
constexpr std::string_view ExecuteExit =
    R"(gcd.touch_name = gcd.current_button )"
    R"(if gcd.current_button == "btn05ex" then )"
    R"(GameDatabase:set("Menu", "GrandMother", "ExitToDesktop") return 0 end)";
constexpr std::string_view Wait = R"(elseif gm == "SysSave" then)";
constexpr std::string_view WaitExit =
    R"(elseif gm == "ExitToDesktop" then )"
    R"(if not gcd.exiting then )"
    R"(local ans = UI:yesnoView_Sys("grrport_exit_question") )"
    R"(if ans == 2 then gcd.exiting = true grrportExit() )"
    R"(elseif ans == -2 then )"
    R"(ComicDemo:setUserInteract(gcd.name, false, false, false, true) )"
    R"(gcd.touch_name = "" GameDatabase:set("Menu", "GrandMother", "") end end )"
    R"(elseif gm == "SysSave" then)";
constexpr std::string_view Prompt =
    R"(GameDatabase:set("ComicDemo", gcd.name, "button04", btntextid))";
constexpr std::string_view PromptExit =
    R"(GameDatabase:set("ComicDemo", gcd.name, "button04", btntextid) )"
    R"(GameDatabase:set("ComicDemo", gcd.name, "button05", btntextid))";

// The width in Latin letters. East Asian characters, of three bytes, are twice as wide.
u32 Width(std::string_view text) {
    return static_cast<u32>(Texts::Characters(text)) +
           static_cast<u32>(std::ranges::count_if(
               text, [](char c) { return (static_cast<u8>(c) & 0xf0) == 0xe0; }));
}

// A button holds this many letters of the game's size beside its prompt, and the smallest text is
// 0.6 as large.
constexpr float ButtonWidth = 13.0f;
constexpr u32 MaxWidth = 21;

std::string Label(u32 language) {
    std::string text = Texts::Say("Exit to Desktop", language);
    return Width(text) <= MaxWidth ? text : Texts::Say("Quit Game", language);
}

float LabelScale() {
    const u32 width = Width(Label(Texts::Shown()));
    return std::min(1.0f, ButtonWidth / static_cast<float>(std::max(width, 1u)));
}

// The game's Japanese title has its buttons in English, in a font with Latin letters only. The font
// of the menus has all characters.
constexpr u32 Japanese = 0;
constexpr u8 MenuFont = 0;

const u8* FindText(std::string_view key, u32 language) {
    const bool label = key == LabelKey;
    if (!label && key != QuestionKey) {
        return nullptr;
    }
    const u8* const like = Texts::Own("title_credits", language);
    if (like == nullptr) {
        return nullptr;
    }
    const std::string text =
        label ? Label(language) : Texts::Say("Are you sure you want to quit to desktop?", language);
    Texts::Record record = Texts::Plain(text, Texts::Decode(like));
    if (language == Japanese) {
        for (Texts::Run& run : record.runs) {
            run.look[1] = MenuFont;
        }
    }
    return Texts::Keep(record);
}

s32 PS4_SYSV_ABI ExitShown(void* lua) {
    Scripts::Push(lua, Comics::Changed(TitleName));
    return 1;
}

// Whether the mouse was clicked, whether its right button was, whether it moved, whether it is
// where only the active button reaches, and for each button whether the mouse is at its height.
s32 PS4_SYSV_ABI Mouse(void* lua) {
    const std::optional<MenuMouse::State> step = MenuMouse::StepTitle();
    const MenuMouse::State mouse = step.value_or(MenuMouse::State{});
    constexpr float Left = 36.0f;
    constexpr float Right = 212.0f;
    constexpr float ActiveRight = 250.0f;
    constexpr float HalfHeight = 22.0f;
    constexpr float Step = 50.0f;
    // The exit button moves Gallery and Credits up by its place.
    const float gallery = Comics::Changed(TitleName) ? 350.0f : 350.0f + Step;
    const std::array middles{92.0f, 92.0f + Step, gallery, gallery + Step, gallery + 2 * Step};
    const bool across = mouse.x >= Left && mouse.x < ActiveRight;
    Scripts::Push(lua, mouse.pressed);
    Scripts::Push(lua, step && MenuMouse::TakeBack());
    Scripts::Push(lua, mouse.moved);
    Scripts::Push(lua, mouse.x >= Right);
    for (const float middle : middles) {
        Scripts::Push(lua, across && std::abs(mouse.y - middle) < HalfHeight);
    }
    return 4 + static_cast<s32>(middles.size());
}

s32 PS4_SYSV_ABI Exit(void*) {
    LOG_INFO(Loader, "GRRport: the player exits from the title screen");
    SDL_Event event{.type = SDL_EVENT_QUIT};
    SDL_PushEvent(&event);
    return 0;
}

} // namespace

void Install() {
    Comics::Change(TitleName, TitleScript, TitleComic::ExitChunks,
                   [](std::span<const TitleComic::Chunk> table, const TitleComic::ReadFile& read) {
                       return TitleComic::AddExit(table, read, LabelKey, LabelScale());
                   });
    Texts::Add(&FindText);
    Scripts::Change(TitleScript,
                    {
                        {PlayIn, PlayInExit, 3},
                        {PlayOut, PlayOutExit},
                        {PlayActiveOut, PlayActiveOutExit},
                        {LastButton, LastButtons},
                        {Up, GuardUp},
                        {Left, GuardLeft},
                        {Right, GuardRight},
                        {Forward, GuardForward},
                        {Press, PressExit},
                        {Execute, ExecuteExit},
                        {Wait, WaitExit},
                        {Step, StepMouse},
                        {Credits, CreditsSkip},
                        {Prompt, PromptExit},
                    },
                    {
                        {"grrportExitShown", &ExitShown},
                        {"grrportExit", &Exit},
                        {"grrportTitleMouse", &Mouse},
                        {"grrportCreditsBack", &BackPrompts::DrawInCredits},
                    });
}

} // namespace GrrPort::Grr::TitleExit
