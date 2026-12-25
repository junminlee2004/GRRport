// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include <SDL3/SDL_events.h>

#include "common/logging/log.h"
#include "video_core/grrport/grr/scripts.h"
#include "video_core/grrport/grr/texts.h"
#include "video_core/grrport/grr/title_comic.h"
#include "video_core/grrport/grr/title_exit.h"
#include "video_core/grrport/hooks.h"

namespace GrrPort::Grr::TitleExit {

namespace {

// void FUN_012b7330(comic, job): loads "gcd/<name>.gcd" of a comic with a name, in a job of its
// own that waits for each read.
constexpr Hooks::Entry LoadComic{0x12b7330, 6, Hooks::FramePrologue};
// void FUN_005fcfc0(job, file, to, size, 0, offset or -1 for the next bytes, -1, 1).
constexpr Hooks::Entry ReadFile{0x5fcfc0, 6, Hooks::FramePrologue};

// A comic's name, a std::string of the game's library, and its file.
constexpr u64 ComicName = 0x10;
constexpr u64 ComicNameCapacity = 0x28;
constexpr u64 InlineCapacity = 15;
constexpr u64 ComicFile = 0x34;

constexpr const char* TitleScript = "/menu/title.lua";
constexpr u32 NextBytes = 0xffffffff;
constexpr u32 HeaderSize = 16;
// {"gcdL", 0, ?, chunks}.
constexpr u32 ComicMagic = 0x4c646367;
constexpr u32 MaxChunks = 4096;

using LoadComicFunction = void PS4_SYSV_ABI (*)(u64 comic, u64 job);
using ReadFileFunction = void PS4_SYSV_ABI (*)(u64 job, u32 file, u8* to, u32 size, u32 flag,
                                               u32 offset, u32 priority, u32 wait);

// What title.lua gets. ExitGuard stands in front of the script's own steps between the buttons
// and handles those that lead to or from the exit button; buttons go New Game, Continue, Gallery,
// Credits, Exit.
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
    R"(OnNavUp = function())";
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

VAddr g_base = 0;
LoadComicFunction g_load_comic = nullptr;
ReadFileFunction g_read_file = nullptr;

// The title's comic while its job loads it, or 0. Only that job uses the others.
std::atomic<u64> g_loading{0};
std::atomic<u64> g_loading_job{0};
std::atomic<bool> g_shown{false};
u32 g_file_chunks = 0;
TitleComic::Comic g_comic;

template <typename T>
T Load(u64 address) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
    return value;
}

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

const u8* FindText(std::string_view key, u32 language) {
    const bool label = key == LabelKey;
    if (!label && key != QuestionKey) {
        return nullptr;
    }
    const u8* const like = Texts::Own("title_credits", language);
    return like != nullptr
               ? Texts::Keep(Texts::Plain(
                     label ? Label(language)
                           : Texts::Say("Are you sure you want to quit to desktop?", language),
                     Texts::Decode(like)))
               : nullptr;
}

bool IsTitle(u64 comic) {
    const char* const name = Load<u64>(comic + ComicNameCapacity) > InlineCapacity
                                 ? Load<const char*>(comic + ComicName)
                                 : reinterpret_cast<const char*>(comic + ComicName);
    return std::string_view{name} == "title";
}

void PS4_SYSV_ABI OnLoadComic(u64 comic, u64 job) {
    u64 none = 0;
    // A button without the script's part would do nothing.
    if (!IsTitle(comic) || !Scripts::Changed(TitleScript) ||
        !g_loading.compare_exchange_strong(none, comic)) {
        g_load_comic(comic, job);
        return;
    }
    g_shown = false;
    g_file_chunks = 0;
    g_loading_job = job;
    g_load_comic(comic, job);
    g_comic = {};
    g_loading = 0;
    if (!g_shown) {
        LOG_WARNING(Loader, "GRRport: the title screen is not the expected one and stays as it is");
    }
}

void PS4_SYSV_ABI OnReadFile(u64 job, u32 file, u8* to, u32 size, u32 flag, u32 offset,
                             u32 priority, u32 wait) {
    const u64 comic = g_loading;
    if (comic == 0 || job != g_loading_job || file != Load<u32>(comic + ComicFile)) {
        g_read_file(job, file, to, size, flag, offset, priority, wait);
        return;
    }
    if (offset != NextBytes) {
        if (g_shown && offset >= TitleComic::DataOffset) {
            std::memcpy(to, g_comic.data.data() + (offset - TitleComic::DataOffset), size);
            return;
        }
        g_read_file(job, file, to, size, flag, offset, priority, wait);
        return;
    }
    // The header, then the table, for which the game makes room by the header's count.
    if (g_file_chunks == 0) {
        g_read_file(job, file, to, size, flag, offset, priority, wait);
        std::array<u32, 4> header{};
        if (size == HeaderSize) {
            std::memcpy(header.data(), to, sizeof(header));
        }
        if (header[0] == ComicMagic && header[3] != 0 && header[3] <= MaxChunks) {
            g_file_chunks = header[3];
            header[3] += TitleComic::AddedChunks;
            std::memcpy(to, header.data(), sizeof(header));
        }
        return;
    }
    std::vector<TitleComic::Chunk> table(g_file_chunks);
    const u32 table_size = static_cast<u32>(table.size() * sizeof(TitleComic::Chunk));
    g_read_file(job, file, to, table_size, flag, offset, priority, wait);
    std::memcpy(table.data(), to, table_size);
    std::optional<TitleComic::Comic> added = TitleComic::AddExit(
        table,
        [&](u8* chunk, u32 chunk_offset, u32 chunk_size) {
            g_read_file(job, file, chunk, chunk_size, flag, chunk_offset, priority, wait);
        },
        LabelKey, LabelScale());
    if (added) {
        g_comic = std::move(*added);
        table = g_comic.table;
        g_shown = true;
    } else {
        table.resize(table.size() + TitleComic::AddedChunks, {.type = TitleComic::UnusedType});
    }
    std::memcpy(to, table.data(), table.size() * sizeof(TitleComic::Chunk));
}

s32 PS4_SYSV_ABI ExitShown(void* lua) {
    Scripts::Push(lua, g_shown);
    return 1;
}

s32 PS4_SYSV_ABI Exit(void*) {
    LOG_INFO(Loader, "GRRport: the player exits from the title screen");
    SDL_Event event{.type = SDL_EVENT_QUIT};
    SDL_PushEvent(&event);
    return 0;
}

} // namespace

void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    g_base = module_base;
    const auto replace = [&](const Hooks::Entry& entry, auto target, auto& original) {
        const void* address = nullptr;
        if (Hooks::Replace(module_base, entry, c, capacity, reinterpret_cast<const void*>(target),
                           &address) != Hooks::Result::Hooked) {
            return false;
        }
        original = reinterpret_cast<std::remove_reference_t<decltype(original)>>(
            const_cast<void*>(address));
        return true;
    };
    if (!replace(ReadFile, &OnReadFile, g_read_file) ||
        !replace(LoadComic, &OnLoadComic, g_load_comic)) {
        LOG_ERROR(Loader, "GRRport: the title screen is not loaded by the expected code");
        return;
    }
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
                        {Prompt, PromptExit},
                    },
                    {{"grrportExitShown", &ExitShown}, {"grrportExit", &Exit}});
}

} // namespace GrrPort::Grr::TitleExit
