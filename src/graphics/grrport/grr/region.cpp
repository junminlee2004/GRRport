// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <cstring>
#include <string_view>

#include <xbyak/xbyak.h>

#include "common/logging/log.h"
#include "core/libraries/system/systemservice.h"
#include "core/recompiled/recompiled.h"
#include "graphics/grrport/grr/region.h"
#include "graphics/grrport/hooks.h"

namespace GrrPort::Grr::Region {

namespace {

// FUN_0046e740 sets the text language from its code, "JP" or "EN". Its one caller is the command
// line's parser FUN_00401c10, which has just picked the code and the buttons by the region.
constexpr Hooks::Entry SetLanguage{0x46e740, 6, Hooks::FramePrologue};
// FUN_00402ca0 gives the region's title ID to the network library. Between the two only the
// picture laid over a Japanese copy's screenshots depends on the region, and it stays.
constexpr Hooks::Entry SetTitleId{0x402ca0, 6, Hooks::FramePrologue};
constexpr u64 GameRegion = 0x2178c9c;

enum Number : u32 { Japan, America, Europe, Asia, UnitedKingdom, China };
constexpr std::array<const char*, 6> Names{"J", "A", "E", "Asia", "UK", "China"};

struct Text {
    const char* code;
    u32 region;
};

// Each console language's text and a region that has it. The game has no Finnish, Swedish, Danish,
// Norwegian, Turkish or Arabic.
constexpr Text English{"EN", America};
constexpr std::array<Text, 21> Texts{{
    {"JP", Japan},   English,        {"FR", Europe},  {"ES", Europe}, {"DE", Europe},
    {"IT", Europe},  {"NL", Europe}, {"PT", Europe},  {"RU", Europe}, {"KR", Asia},
    {"CT", Asia},    {"CS", China},  English,         English,        English,
    English,         {"PL", Europe}, {"BR", America}, {"GB", Europe}, English,
    {"LA", America},
}};

constexpr bool IsEnglish(std::string_view code) {
    return code == "EN" || code == "GB";
}

// The text for a console language, given the region of the player's copy and the code the game
// picked there. The copy's own region stays when it has the language, in whichever variety.
constexpr Text Choose(int language, Text own) {
    const Text text =
        language >= 0 && language < static_cast<int>(Texts.size()) ? Texts[language] : English;
    const std::string_view code{own.code};
    const bool fallback = IsEnglish(code) || code == "JP" || code == "CS";
    if (!fallback || code == text.code || (IsEnglish(code) && IsEnglish(text.code))) {
        return own;
    }
    return text;
}

static_assert(Choose(0, {"EN", America}).region == Japan);
static_assert(Choose(9, {"GB", Europe}).region == Asia);
static_assert(Choose(10, {"CS", China}).region == Asia);
static_assert(Choose(11, {"EN", Asia}).region == China);
static_assert(Choose(1, {"JP", Japan}).region == America);
static_assert(Choose(21, {"JP", Japan}).region == America);
static_assert(Choose(1, {"GB", UnitedKingdom}).region == UnitedKingdom);
static_assert(Choose(3, {"LA", America}).region == America);
static_assert(Choose(4, {"EN", America}).region == Europe);

using SetLanguageFunction = void PS4_SYSV_ABI (*)(const char* code);

VAddr g_base = 0;
SetLanguageFunction g_set_language = nullptr;
u32 g_region = 0;

void* RegionAddress() {
    return reinterpret_cast<void*>(g_base + GameRegion - Hooks::CodeBase);
}

void PS4_SYSV_ABI OnSetLanguage(const char* code) {
    using namespace Libraries::SystemService;
    int language = 1;
    sceSystemServiceParamGetInt(OrbisSystemServiceParamId::Lang, &language);
    u32 region;
    std::memcpy(&region, RegionAddress(), sizeof(region));
    const Text text = Choose(language, {code, region});
    g_region = text.region;
    LOG_INFO(Loader,
             "GRRport: console language {}, the copy's region {}, played as {} with text {}",
             language, Names[region], Names[text.region], text.code);
    Core::Recompiled::Call(g_set_language, text.code);
}

void PS4_SYSV_ABI OnSetTitleId(u32, const Hooks::Arguments*, u64) {
    std::memcpy(RegionAddress(), &g_region, sizeof(g_region));
}

} // namespace

void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    g_base = module_base;
    const void* original = nullptr;
    if (Hooks::Replace(module_base, SetLanguage, c, capacity,
                       reinterpret_cast<const void*>(&OnSetLanguage),
                       &original) != Hooks::Result::Hooked) {
        LOG_ERROR(Loader, "GRRport: the game's language is not set by the expected code");
        return;
    }
    g_set_language = reinterpret_cast<SetLanguageFunction>(const_cast<void*>(original));
    if (Hooks::ObserveReturn(module_base, SetTitleId, c, capacity, &OnSetTitleId, 0) !=
        Hooks::Result::Hooked) {
        LOG_ERROR(Loader, "GRRport: the game's region is not read by the expected code");
    }
}

} // namespace GrrPort::Grr::Region
