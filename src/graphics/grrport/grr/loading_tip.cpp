// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <cstring>
#include <string>
#include <string_view>

#include "common/logging/log.h"
#include "core/recompiled/recompiled.h"
#include "graphics/grrport/grr/loading_tip.h"
#include "graphics/grrport/grr/screen.h"
#include "graphics/grrport/grr/texts.h"
#include "graphics/grrport/hooks.h"

namespace GrrPort::Grr::LoadingTip {

namespace {

// void FUN_00581760(): each frame, opens the pause menu and the map on the pad's buttons.
constexpr Hooks::Entry OpenMenus{0x581760, 6, Hooks::FramePrologue};

// The six slots of the open comics, which the menus are too: a comic, and the hash of its name.
constexpr u64 Slots = 0x22d9d18;
constexpr u64 SlotCount = 6;
constexpr u64 SlotSize = 0xa0;
constexpr u64 SlotName = 0x18;
constexpr u64 SlotState = 0x34;
// A comic that has ended, and then one that stays until its script closes it: the title's script
// does that when the game it started is loaded.
constexpr s32 StateEnded = 1;
constexpr s32 StateHeld = 4;
// What a slot without a comic points at, or null.
constexpr u64 NoComic = 0x22da2f4;

// void FUN_0046b7f0(float x, float y, style, key): draws a text on a screen of 960 x 544, about x
// or from it as the text's record says. The style's size and its colour and opacity after it.
constexpr u64 DrawText = 0x46b7f0;
constexpr u64 DefaultStyle = 0x22d3d30;
constexpr size_t StyleBytes = 0x58;
constexpr size_t StyleSize = 0x28;
constexpr std::array<float, 5> TipStyle{0.7f, 1.0f, 1.0f, 1.0f, 1.0f};
constexpr float TipX = 480.0f;
constexpr float TipY = 500.0f;
constexpr char TipKey[] = "grrport_tip";

using OpenMenusFunction = void PS4_SYSV_ABI (*)();
using DrawTextFunction = void PS4_SYSV_ABI (*)(float x, float y, const void* style,
                                               const char* key);

VAddr g_base = 0;
OpenMenusFunction g_open_menus = nullptr;

template <typename T>
T Load(u64 address) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
    return value;
}

// FUN_005eb730(name), the game's hash of a name.
constexpr u32 Hash(std::string_view name) {
    u32 hash = 0x811c9dc5;
    for (const char character : name) {
        hash = (hash ^ static_cast<u8>(character)) * 0x1000193;
    }
    return hash;
}

bool LoadsFromTitle() {
    const VAddr data = g_base - Hooks::CodeBase;
    for (u64 i = 0; i < SlotCount; i++) {
        const u64 slot = data + Slots + i * SlotSize;
        const u64 comic = Load<u64>(slot);
        const s32 state = Load<s32>(slot + SlotState);
        if (Load<u32>(slot + SlotName) == Hash("title") && comic != 0 && comic != data + NoComic &&
            (state == StateEnded || state == StateHeld)) {
            return true;
        }
    }
    return false;
}

const u8* FindText(std::string_view key, u32 language) {
    if (key != TipKey) {
        return nullptr;
    }
    std::string tip = Texts::Say("TIP: if the display looks blurry, set {0} on the launcher's {1} "
                                 "tab to match your monitor",
                                 language);
    const auto fill = [&](std::string_view place, std::string_view english) {
        if (const size_t at = tip.find(place); at != std::string::npos) {
            tip.replace(at, place.size(), Texts::Say(english, language));
        }
    };
    fill("{0}", "Render Resolution");
    fill("{1}", "Display");
    // A question's text is centred.
    const u8* const like = Texts::Own("conf_title", language);
    return like != nullptr ? Texts::Keep(Texts::Plain(tip, Texts::Decode(like))) : nullptr;
}

void PS4_SYSV_ABI OnOpenMenus() {
    Core::Recompiled::Call(g_open_menus);
    if (!LoadsFromTitle()) {
        return;
    }
    std::array<u8, StyleBytes> style;
    std::memcpy(style.data(),
                reinterpret_cast<const void*>(g_base + DefaultStyle - Hooks::CodeBase),
                style.size());
    std::memcpy(style.data() + StyleSize, TipStyle.data(), sizeof(TipStyle));
    // Over the title's black page, which the game draws after its texts: the page's own texts come
    // last, and it takes them while it is scrolled, here by nothing that shows.
    constexpr float Unmoved = 0.001f;
    Screen::ShowBoxes(Unmoved, {});
    Core::Recompiled::Call(reinterpret_cast<DrawTextFunction>(g_base + DrawText - Hooks::CodeBase),
                           TipX - Screen::OwnTextShift, TipY, style.data(), TipKey);
}

} // namespace

void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    g_base = module_base;
    const void* original = nullptr;
    if (Hooks::Replace(module_base, OpenMenus, c, capacity,
                       reinterpret_cast<const void*>(&OnOpenMenus),
                       &original) != Hooks::Result::Hooked) {
        LOG_ERROR(Render_Vulkan, "GRRport: the menus' opening is not the expected code");
        return;
    }
    g_open_menus = reinterpret_cast<OpenMenusFunction>(const_cast<void*>(original));
    Texts::Add(&FindText);
}

} // namespace GrrPort::Grr::LoadingTip
