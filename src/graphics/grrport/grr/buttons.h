// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <span>
#include <string_view>
#include <vector>

#include "common/types.h"

// The buttons of the pad that the game's 2D layer shows, for the fingers on a touch screen: the
// letters of its button font in any text, and those painted in a few pictures. They lie wherever
// the game draws them, in its comics, its tutorials and over the world.
namespace GrrPort::Grr::Buttons {

/// A button in a texture: the pad's bits, where it is there: left, top, right, bottom, and whether
/// it is painted, not a letter.
struct Mark {
    u32 buttons;
    std::array<float, 4> area;
    bool painted = false;
};

/// A corner of a drawn triangle, in the texture and on the game's screen of 960 x 540.
struct Corner {
    std::array<float, 2> texture;
    std::array<float, 2> screen;
};

/// Any thread: a file of the game that a button prompt pack replaced, whose pictures may be among
/// those with buttons.
void Learn(std::string_view path, std::span<const u8> file);

/// Any thread: the game has built a texture whose pixels have that hash (Textures::HashPixels), or
/// frees it.
void Built(u64 texture, u64 hash);
void Freed(u64 texture);

/// Draw thread: the buttons in the texture object at texture, which the draw to come shows.
void Find(u64 texture, std::vector<Mark>& marks);

/// Main thread: there is a touch screen. Without one nothing here is looked for.
void Want();
bool Wanted();

/// Game's thread, each frame: whether a comic is open, whose button fades and comes back.
void InComic(bool open);

/// Draw thread: that draw's triangles. The screen has its buttons once the 2D layer ends.
void Show(std::span<const Mark> marks, std::span<const Corner> corners);
void EndLayer();

/// Draw thread: whether the last layer had buttons, and then the left, top, right and bottom of
/// each draw of this one: a button may stand on a panel or in a text.
bool WantsPanels();
void ShowPanel(const std::array<float, 4>& area);

/// Any thread: the pad's bits of the button a finger is on, or just beside, and of the one whose
/// panel or text it is on, 0 without.
struct Touched {
    u32 button = 0;
    u32 panel = 0;
};
Touched At(std::array<float, 2> point);

} // namespace GrrPort::Grr::Buttons
