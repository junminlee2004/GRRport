// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <cmath>
#include <set>
#include <tuple>

#include "launcher/qt/displays.h"

namespace GrrPort::Launcher {

namespace {

// A side of a mode in the screen's own pixels: a scaled desktop counts its mode in larger units.
u32 Pixels(const SDL_DisplayMode& mode, int side) {
    return static_cast<u32>(std::lround(static_cast<float>(side) * mode.pixel_density));
}

} // namespace

std::vector<Monitor> ListMonitors() {
    std::vector<Monitor> monitors;
    int count = 0;
    SDL_DisplayID* const ids = SDL_GetDisplays(&count);
    if (ids == nullptr) {
        return monitors;
    }
    const SDL_DisplayID primary = SDL_GetPrimaryDisplay();
    for (int i = 0; i < count; ++i) {
        SDL_Rect area{};
        if (!SDL_GetDisplayBounds(ids[i], &area)) {
            continue;
        }
        const char* const name = SDL_GetDisplayName(ids[i]);
        monitors.push_back({ids[i],
                            std::to_string(i + 1) + " (" + (name != nullptr ? name : "") + ")",
                            area, ids[i] == primary});
    }
    SDL_free(ids);
    return monitors;
}

Modes ListModes(SDL_DisplayID monitor) {
    std::set<std::tuple<u32, u32, u32>> found;
    int count = 0;
    if (SDL_DisplayMode** const listed = SDL_GetFullscreenDisplayModes(monitor, &count)) {
        for (int i = 0; i < count; ++i) {
            const u32 width = Pixels(*listed[i], listed[i]->w);
            const u32 height = Pixels(*listed[i], listed[i]->h);
            const long rate = std::lround(listed[i]->refresh_rate);
            if (width >= 800 && height >= 600 && rate > 1) {
                found.emplace(width, height, static_cast<u32>(rate));
            }
        }
        SDL_free(listed);
    }
    Modes modes;
    if (const SDL_DisplayMode* const current = SDL_GetCurrentDisplayMode(monitor)) {
        modes.current_width = Pixels(*current, current->w);
        modes.current_height = Pixels(*current, current->h);
        modes.current_rate = static_cast<u32>(std::lround(current->refresh_rate));
        found.emplace(modes.current_width, modes.current_height, modes.current_rate);
    }
    for (const auto& [width, height, rate] : found) {
        if (modes.sizes.empty() || modes.sizes.back().width != width ||
            modes.sizes.back().height != height) {
            modes.sizes.push_back({width, height, {}});
        }
        modes.sizes.back().rates.push_back(rate);
    }
    return modes;
}

} // namespace GrrPort::Launcher
