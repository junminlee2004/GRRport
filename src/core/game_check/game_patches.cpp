// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <charconv>
#include <cmath>
#include <string>
#include <pugixml.hpp>

#include "core/emulator_settings.h"
#include "core/game_check/game_check.h"
#include "core/game_check/game_patches.h"
#include "graphics/grrport/settings.h"
#include "graphics/grrport/window.h"

namespace GrrPort::GamePatches {

namespace {

// The frame rate patch, which the frame rate setting alone turns on.
bool IsFrameRatePatch(std::string_view name) {
    return name == HighFrameRatePatch;
}

bool IsResolutionPatch(std::string_view category) {
    return category.starts_with("Resolution/");
}

std::string_view FrameRatePatch(u32 fps) {
    const auto rate = std::ranges::find(FrameRates, fps, &FrameRate::fps);
    return rate != FrameRates.end() ? rate->patch : std::string_view{};
}

const Aspect& ChosenAspect(std::string_view name) {
    const auto aspect = std::ranges::find(Aspects, name, &Aspect::name);
    return aspect != Aspects.end() ? *aspect : Aspects.front();
}

// The picture's height at a render size, whose 16:9 width the narrower aspects keep.
u32 HeightOf(const Aspect& aspect, u32 lines) {
    return aspect.ratio < 16.0f / 9.0f
               ? static_cast<u32>(std::lround(lines * (16.0f / 9.0f) / aspect.ratio))
               : lines;
}

// The chosen render size's lines: of the monitor's nearest size on Automatic, else of the size's
// name, and the game's own 1080 for a name the list does not hold.
u32 ChosenLines(const Aspect& aspect, std::string_view size) {
    if (size == AutomaticSize) {
        // The first call is the emulator's start on the main thread, before the window opens.
        static const Window::Size monitor = Window::DesktopSize(Settings::Get().display);
        return monitor.width != 0 ? NearestSize(aspect.name, monitor.width, monitor.height).lines
                                  : 1080;
    }
    const auto chosen = std::ranges::find(RenderSizes, size, &RenderSize::name);
    return chosen != RenderSizes.end() ? chosen->lines : 1080;
}

// Whether a resolution patch's name holds the chosen size: "<width>x" for the aspects narrower
// than 16:9, which keep the 16:9 width, else "x<height>".
bool IsChosenSize(std::string_view name, const Aspect& aspect, const std::string& size) {
    const u32 lines = ChosenLines(aspect, size);
    const bool narrow = aspect.ratio < 16.0f / 9.0f;
    const std::string tag =
        narrow
            ? std::to_string(std::ranges::find(RenderSizes, lines, &RenderSize::lines)->columns) +
                  "x"
            : "x" + std::to_string(lines);
    for (size_t at = name.find(tag); at != std::string_view::npos; at = name.find(tag, at + 1)) {
        const size_t next = narrow ? at - 1 : at + tag.size();
        if ((narrow ? at == 0 : next == name.size()) || name[next] < '0' || name[next] > '9') {
            return true;
        }
    }
    return false;
}

// The extra direct memory, in MB, that the chosen resolution patch's note asks for.
int ResolutionDmem() {
    constexpr std::string_view Needs = "Additional DMem Allocation ";
    pugi::xml_document doc;
    const std::string_view xml = GameCheck::PatchXml();
    if (!doc.load_buffer(xml.data(), xml.size())) {
        return 0;
    }
    for (const pugi::xml_node patch : doc.child("Patch").children("Metadata")) {
        const std::string_view category = patch.attribute("Category").value();
        if (!IsResolutionPatch(category) ||
            !IsEnabled(patch.attribute("Name").value(), category, false)) {
            continue;
        }
        const std::string_view note = patch.attribute("Note").value();
        const size_t at = note.find(Needs);
        int dmem = 0;
        if (at != std::string_view::npos) {
            const std::string_view digits = note.substr(at + Needs.size());
            std::from_chars(digits.data(), digits.data() + digits.size(), dmem);
        }
        return dmem;
    }
    return 0;
}

// Whether the built-in patch file holds a patch of this name.
bool HasPatch(std::string_view name) {
    pugi::xml_document doc;
    const std::string_view xml = GameCheck::PatchXml();
    if (name.empty() || !doc.load_buffer(xml.data(), xml.size())) {
        return false;
    }
    for (const pugi::xml_node patch : doc.child("Patch").children("Metadata")) {
        if (name == patch.attribute("Name").value()) {
            return true;
        }
    }
    return false;
}

} // namespace

const RenderSize& NearestSize(std::string_view aspect, u32 width, u32 height) {
    const Aspect& shape = ChosenAspect(aspect);
    const float filling =
        std::min(static_cast<float>(height), static_cast<float>(width) / shape.ratio);
    return *std::ranges::min_element(RenderSizes, {}, [&](const RenderSize& size) {
        return std::abs(static_cast<float>(HeightOf(shape, size.lines)) - filling);
    });
}

Picture PictureOf(std::string_view aspect, const std::string& size) {
    const Aspect& shape = ChosenAspect(aspect);
    pugi::xml_document doc;
    const std::string_view xml = GameCheck::PatchXml();
    if (doc.load_buffer(xml.data(), xml.size())) {
        for (const pugi::xml_node patch : doc.child("Patch").children("Metadata")) {
            const std::string_view name = patch.attribute("Name").value();
            if (shape.category != patch.attribute("Category").value() ||
                !IsChosenSize(name, shape, size)) {
                continue;
            }
            // The name's one x stands between the sizes, as in "Ultrawide 21:9 (7:3) 1680x720".
            const size_t x = name.find('x');
            const size_t first = name.rfind(' ', x) + 1;
            Picture picture{};
            std::from_chars(name.data() + first, name.data() + x, picture.width);
            std::from_chars(name.data() + x + 1, name.data() + name.size(), picture.height);
            return picture;
        }
    }
    // The game's own size, which has no patch.
    return {1920, 1080};
}

std::vector<Extra> Extras() {
    std::vector<Extra> extras;
    pugi::xml_document doc;
    const std::string_view xml = GameCheck::PatchXml();
    if (!doc.load_buffer(xml.data(), xml.size())) {
        return extras;
    }
    for (const pugi::xml_node patch : doc.child("Patch").children("Metadata")) {
        const std::string_view name = patch.attribute("Name").value();
        if (IsFrameRatePatch(name) || IsResolutionPatch(patch.attribute("Category").value())) {
            continue;
        }
        extras.push_back({std::string(name), patch.attribute("isEnabled").as_bool()});
    }
    return extras;
}

bool IsEnabled(std::string_view name, std::string_view category, bool listed_on) {
    const Settings::Game game = Settings::Get().game;
    if (IsFrameRatePatch(name)) {
        return name == FrameRatePatch(game.frame_rate);
    }
    if (IsResolutionPatch(category)) {
        const Aspect& aspect = ChosenAspect(game.aspect);
        return category == aspect.category && IsChosenSize(name, aspect, game.render_size);
    }
    const auto extra = game.extras.find(std::string(name));
    return extra != game.extras.end() ? extra->second : listed_on;
}

void ApplySettings() {
    const u32 fps = Settings::Get().game.frame_rate;
    // A rate the patch file has no patch for runs at the game's own, with the PS4's 60 Hz vblank.
    EmulatorSettings.SetVblankFrequency(HasPatch(FrameRatePatch(fps)) ? fps : OwnFrameRate, true);
    const int dmem = ResolutionDmem();
    if (dmem > EmulatorSettings.GetExtraDmemInMBytes()) {
        EmulatorSettings.SetExtraDmemInMBytes(dmem, true);
    }
    EmulatorSettings.SetConnectedToNetwork(true, true);
    EmulatorSettings.SetShadNetEnabled(true, true);
    EmulatorSettings.SetShadNetServer(std::string(ShadNetServer), true);
    EmulatorSettings.SetShadNetWebApiServer(std::string(ShadNetWebApiServer), true);
    EmulatorSettings.SetP2PPort(P2pPort, true);
}

} // namespace GrrPort::GamePatches
