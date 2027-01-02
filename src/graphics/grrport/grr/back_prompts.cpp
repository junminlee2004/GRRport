// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <span>
#include <string>
#include <string_view>

#include "graphics/grrport/grr/back_prompts.h"
#include "graphics/grrport/grr/pause_menu.h"
#include "graphics/grrport/grr/texts.h"

namespace GrrPort::Grr::BackPrompts {

namespace {

// "<Circle> Back". The Italian text for those who confirm with Circle has the wrong button, so only
// this one is read.
constexpr const char* GameBack = "tutorial_screen_controls_back_cross";
// "Use <stick> to highlight and <button> to select clothes".
constexpr std::string_view WardrobeCross = "house_dress_help_cross";
constexpr std::string_view WardrobeCircle = "house_dress_help_circle";
constexpr std::string_view CreditsBack = "grrport_credits_back";

const u8* FindText(std::string_view key, u32 language) {
    const bool credits = key == CreditsBack;
    if (!credits && key != WardrobeCross && key != WardrobeCircle) {
        return nullptr;
    }
    const u8* const game_back = Texts::Own(GameBack, language);
    if (game_back == nullptr) {
        return nullptr;
    }
    Texts::Record like = Texts::Decode(game_back);
    // A look's first byte is its colour, 0 for the one it is drawn in.
    for (Texts::Run& run : like.runs) {
        run.look[0] = 0;
    }
    const Texts::Prompt back{PauseMenu::CrossConfirms() ? "e" : "h",
                             Texts::LabelOf(GameBack, "e", language)};
    Texts::Record record = Texts::Caption(std::span{&back, 1}, like);
    if (credits) {
        // Up to the right end.
        record.layout[0] = 2;
        return Texts::Keep(record);
    }
    const u8* const own = Texts::Own(std::string(key).c_str(), language);
    if (own == nullptr) {
        return nullptr;
    }
    const Texts::Record caption = Texts::Decode(own);
    constexpr std::string_view Gap = "  ";
    record.text += Gap;
    record.runs.back().last += Gap.size();
    const size_t shift = Texts::Characters(record.text);
    for (const Texts::Run& run : caption.runs) {
        record.runs.push_back(
            {static_cast<u16>(run.first + shift), static_cast<u16>(run.last + shift), run.look});
    }
    record.text += caption.text;
    record.layout = caption.layout;
    return Texts::Keep(record);
}

} // namespace

s32 PS4_SYSV_ABI DrawInCredits(void*) {
    Texts::Draw(920.0f, 505.0f, 0.9f, {1.0f, 1.0f, 1.0f, 1.0f}, std::string(CreditsBack), true,
                true);
    return 0;
}

void Install() {
    Texts::Add(&FindText);
}

} // namespace GrrPort::Grr::BackPrompts
