// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <string>
#include <string_view>

#include "core/game_check/game_patches.h"
#include "graphics/grrport/grr/costumes.h"
#include "graphics/grrport/grr/scripts.h"

namespace GrrPort::Grr::Costumes {

namespace {

// home.lua tells the wardrobe which outfits are unlocked, then opens it.
constexpr std::string_view OpenWardrobe = "UI:initCostumeScene()";

// The switches in the patch file's entries without bytes, in the wardrobe's order after Kat's own
// clothes.
constexpr std::string_view All = "Unlock All Costumes";
constexpr std::array<std::string_view, 4> Outfits{"Unlock School Uniform", "Unlock Maid Outfit",
                                                  "Unlock Catsuit", "Unlock Military Uniform"};

} // namespace

void Install() {
    static std::string open;
    const bool all = GamePatches::IsEnabled(All, "", false);
    for (size_t i = 0; i < Outfits.size(); ++i) {
        if (all || GamePatches::IsEnabled(Outfits[i], "", false)) {
            open += "UI:setCostumeInfo(" + std::to_string(i + 1) + ", true) ";
        }
    }
    if (!open.empty()) {
        open += OpenWardrobe;
        Scripts::Change("/event/home.lua", {{OpenWardrobe, open}});
    }
}

} // namespace GrrPort::Grr::Costumes
