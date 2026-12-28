// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>
#include <unordered_map>

#include "graphics/grrport/grr/buttons.h"
#include "graphics/grrport/grr/menu_mouse.h"
#include "graphics/grrport/grr/texts.h"
#include "graphics/grrport/grr/textures.h"

namespace GrrPort::Grr::Buttons {

namespace {

// The picture of a text: its letters, a record each in the text's order, and
// their count, and its size.
constexpr u64 PictureLetters = 0x18;
constexpr u64 PictureLetterCount = 0x20;
constexpr u64 PictureSize = 0x64;
constexpr u64 LetterBytes = 0x24;
constexpr u64 LetterCharacter = 0x4;
constexpr u64 LetterPlace = 0xc;
constexpr u64 LetterSize = 0x10;

// The pictures with buttons painted in, by the game's file and the texture's place in it, the hash
// of their pixels there, their size, and a button's middle and width in pixels. Left out are those
// a finger reaches in another way: the tabs of the menu and the mark on a boss.
struct Picture {
    std::string_view path;
    u32 offset;
    u64 hash;
    std::array<float, 2> size;
    u32 buttons;
    std::array<float, 2> middle;
    float width;
};
constexpr u32 Cross = 0x4000;
constexpr u32 Circle = 0x2000;
constexpr u32 Triangle = 0x1000;
constexpr u32 Up = 0x10;
constexpr u32 Down = 0x40;
constexpr u32 Left = 0x80;
constexpr u32 L2 = 0x100;
constexpr u32 R2 = 0x200;
constexpr std::string_view Frick = "gcd/ctrl/frick.gcd";
constexpr std::string_view Grab = "gcd/ctrl/screengrabscene.gcd";
constexpr std::string_view Fatal = "gcd/ep08a_tutorial_fatal_img1.gnf";
constexpr std::string_view Slider = "gcd/slider_tutrial.gnf";
constexpr u64 GrabHash = 0x1694884079ff0122;
constexpr u64 SliderHash = 0x719e19c9a0330604;
constexpr std::array<Picture, 8> Pictures{{
    {Frick, 2256, 0xaaab493dcded7fe4, {144, 144}, Cross, {73.7f, 73.8f}, 66},
    {Frick, 85456, 0x681e66b409ae87dc, {144, 144}, Circle, {73.5f, 73.8f}, 66},
    {Grab, 17168, GrabHash, {166, 160}, Up, {140, 45}, 23},
    {Grab, 17168, GrabHash, {166, 160}, Left, {111.5f, 77}, 23},
    {Grab, 17168, GrabHash, {166, 160}, Down, {140, 109}, 23},
    {Fatal, 0, 0x65cb4eb59c523947, {725, 408}, Triangle, {347.4f, 230.2f}, 18},
    {Slider, 0, SliderHash, {725, 408}, L2 | R2, {233, 152}, 84},
    {Slider, 0, SliderHash, {725, 408}, R2, {489, 155}, 84},
}};

std::mutex g_mutex;
// The hashes of the replaced files' pictures, and which one in Pictures each is.
std::unordered_map<u64, size_t> g_learned;
// The texture object of each picture, that of the first of its rows, 0 while it is not loaded.
std::array<std::atomic<u64>, Pictures.size()> g_textures{};

using Clock = std::chrono::steady_clock;

// A button on the screen: whether it is painted, its middle and half its size, the panel or text
// that it is on, and when it was drawn.
struct Place {
    u32 buttons;
    bool painted;
    std::array<float, 2> middle;
    std::array<float, 2> half;
    std::array<float, 4> panel{};
    Clock::time_point drawn{};
};
// Draw thread: those of the layer being drawn, and its draws.
std::vector<Place> g_drawing;
std::vector<std::array<float, 4>> g_panels;
// Those of the last layer, and when it ended.
std::vector<Place> g_shown;
Clock::time_point g_shown_at;
bool g_wants_panels = false;
std::atomic<bool> g_wanted{false};
std::atomic<bool> g_in_comic{false};

template <typename T>
T Load(u64 address) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
    return value;
}

// The buttons among the letters of a text's picture.
void FindLetters(u64 picture, std::span<const Texts::Run> runs, std::vector<Mark>& marks) {
    for (const Texts::Run& run : runs) {
        const u64 letters = Load<u64>(picture + PictureLetters);
        const auto size = Load<std::array<u32, 2>>(picture + PictureSize);
        const u32 last = std::min<u32>(run.last, Load<u32>(picture + PictureLetterCount));
        for (u32 at = run.first; at != 0 && at <= last; at++) {
            const u64 letter = letters + (at - 1) * LetterBytes;
            const u32 buttons =
                MenuMouse::ButtonOf(static_cast<char>(Load<u16>(letter + LetterCharacter)));
            if (buttons == 0) {
                continue;
            }
            const auto place = Load<std::array<u16, 2>>(letter + LetterPlace);
            const auto extent = Load<std::array<float, 2>>(letter + LetterSize);
            const float width = static_cast<float>(size[0]);
            const float height = static_cast<float>(size[1]);
            marks.push_back({buttons,
                             {place[0] / width, place[1] / height, (place[0] + extent[0]) / width,
                              (place[1] + extent[1]) / height}});
        }
    }
}

} // namespace

void Learn(std::string_view path, std::span<const u8> file) {
    for (size_t i = 0; i < Pictures.size(); i++) {
        if (Pictures[i].path == path) {
            const u64 hash = Textures::HashPixels(file, Pictures[i].offset);
            std::scoped_lock lock{g_mutex};
            g_learned.try_emplace(hash, i);
        }
    }
}

void Built(u64 texture, u64 hash) {
    std::scoped_lock lock{g_mutex};
    const auto learned = g_learned.find(hash);
    const size_t row = learned != g_learned.end()
                           ? learned->second
                           : static_cast<size_t>(std::ranges::find(Pictures, hash, &Picture::hash) -
                                                 Pictures.begin());
    if (row < Pictures.size()) {
        g_textures[row] = texture;
    }
}

void Freed(u64 texture) {
    for (std::atomic<u64>& known : g_textures) {
        u64 expected = texture;
        known.compare_exchange_strong(expected, 0);
    }
}

void Find(u64 texture, std::vector<Mark>& marks) {
    marks.clear();
    if (const auto runs = Texts::ButtonsOf(texture); !runs.empty()) {
        FindLetters(texture - Texts::PictureTexture, runs, marks);
        return;
    }
    for (size_t row = 0; row < Pictures.size(); row++) {
        if (g_textures[row].load(std::memory_order_relaxed) != texture) {
            continue;
        }
        for (size_t i = row; i < Pictures.size() && Pictures[i].hash == Pictures[row].hash; i++) {
            const auto& [path, offset, hash, size, buttons, middle, width] = Pictures[i];
            marks.push_back({buttons,
                             {(middle[0] - width / 2) / size[0], (middle[1] - width / 2) / size[1],
                              (middle[0] + width / 2) / size[0], (middle[1] + width / 2) / size[1]},
                             true});
        }
        return;
    }
}

void Show(std::span<const Mark> marks, std::span<const Corner> corners) {
    for (const auto& [buttons, area, painted] : marks) {
        const std::array middle{(area[0] + area[2]) / 2, (area[1] + area[3]) / 2};
        for (size_t i = 0; i + 2 < corners.size(); i += 3) {
            const Corner& a = corners[i];
            // The triangle's sides from its first corner, in the texture and on the screen.
            const auto side = [&](const Corner& to) {
                return std::array{to.texture[0] - a.texture[0], to.texture[1] - a.texture[1],
                                  to.screen[0] - a.screen[0], to.screen[1] - a.screen[1]};
            };
            const auto b = side(corners[i + 1]);
            const auto c = side(corners[i + 2]);
            const float turn = b[0] * c[1] - b[1] * c[0];
            if (turn == 0.0f) {
                continue;
            }
            // How far along both sides a point of the texture is.
            const auto along = [&](float u, float v) {
                const float x = u - a.texture[0];
                const float y = v - a.texture[1];
                return std::array{(x * c[1] - y * c[0]) / turn, (y * b[0] - x * b[1]) / turn};
            };
            const auto [p, q] = along(middle[0], middle[1]);
            // The middle of a letter lies on the line between its two triangles.
            constexpr float Edge = -1e-3f;
            if (p < Edge || q < Edge || p + q > 1.0f - Edge) {
                continue;
            }
            const auto on_screen = [&](const std::array<float, 2>& at) {
                return std::array{a.screen[0] + at[0] * b[2] + at[1] * c[2],
                                  a.screen[1] + at[0] * b[3] + at[1] * c[3]};
            };
            const auto from = on_screen(along(area[0], area[1]));
            const auto to = on_screen(along(area[2], area[3]));
            g_drawing.push_back({buttons,
                                 painted,
                                 on_screen({p, q}),
                                 {std::abs(to[0] - from[0]) / 2, std::abs(to[1] - from[1]) / 2}});
            break;
        }
    }
}

void Want() {
    g_wanted = true;
}

bool Wanted() {
    return g_wanted.load(std::memory_order_relaxed);
}

void InComic(bool open) {
    g_in_comic = open;
}

bool WantsPanels() {
    return g_wants_panels;
}

void ShowPanel(const std::array<float, 4>& area) {
    g_panels.push_back(area);
}

void EndLayer() {
    // On the game's screen: the most a panel measures, which the scene's own pictures exceed, and
    // how much wider than its button it is, which the button's own ground is not.
    constexpr std::array Most{860.0f, 220.0f};
    constexpr float Wider = 2.5f;
    const auto now = Clock::now();
    for (Place& place : g_drawing) {
        place.drawn = now;
        float least = std::numeric_limits<float>::max();
        for (const auto& [left, top, right, bottom] : g_panels) {
            const float width = right - left;
            const float height = bottom - top;
            if (place.middle[0] >= left && place.middle[0] <= right && place.middle[1] >= top &&
                place.middle[1] <= bottom && width <= Most[0] && height <= Most[1] &&
                width >= Wider * 2 * place.half[0] && width * height < least) {
                least = width * height;
                place.panel = {left, top, right, bottom};
            }
        }
    }
    g_wants_panels = !g_drawing.empty();
    g_panels.clear();
    {
        // The one of a comic fades out and in again and comes late to a new panel, which takes the
        // button before: while the comic is open it stays where it was for that long.
        constexpr std::chrono::seconds Fades{3};
        std::scoped_lock lock{g_mutex};
        for (const Place& place : g_shown) {
            if (g_in_comic && place.painted && now - place.drawn < Fades &&
                !std::ranges::contains(g_drawing, place.buttons, &Place::buttons)) {
                g_drawing.push_back(place);
            }
        }
        std::swap(g_shown, g_drawing);
        g_shown_at = now;
    }
    g_drawing.clear();
}

Touched At(std::array<float, 2> point) {
    // On the game's screen: a finger's room to miss a button, of about 6 mm on a screen of 7
    // inches, and a panel, as a line of text is thin; and how long the buttons of the last layer
    // count.
    constexpr float Room = 36.0f;
    constexpr float PanelRoom = 12.0f;
    constexpr std::chrono::milliseconds Fresh{250};
    std::scoped_lock lock{g_mutex};
    const auto now = Clock::now();
    if (now - g_shown_at > Fresh) {
        return {};
    }
    Touched touched;
    float nearest = std::numeric_limits<float>::max();
    Place* touched_place = nullptr;
    const Place* in_panel = nullptr;
    float line = 0.0f;
    float best = 0.0f;
    for (Place& place : g_shown) {
        const float x = point[0] - place.middle[0];
        const float y = std::abs(point[1] - place.middle[1]);
        const float away = std::hypot(x, y);
        if (std::abs(x) <= std::max(place.half[0], Room) && y <= std::max(place.half[1], Room) &&
            away < nearest) {
            nearest = away;
            touched_place = &place;
        }
        const auto& [left, top, right, bottom] = place.panel;
        if (left >= right || point[0] < left - PanelRoom || point[0] > right + PanelRoom ||
            point[1] < top - PanelRoom || point[1] > bottom + PanelRoom) {
            continue;
        }
        // Of several in one text the one in the nearest line, and there the one whose words follow
        // it to the finger.
        constexpr float SameLine = 6.0f;
        constexpr float Before = 1000.0f;
        const float along = away + (x < 0.0f ? Before : 0.0f);
        const bool same_line =
            in_panel != nullptr && std::abs(place.middle[1] - in_panel->middle[1]) < SameLine;
        if (in_panel == nullptr || (same_line ? along < best : y < line)) {
            in_panel = &place;
            line = y;
            best = along;
            touched.panel = place.buttons;
        }
    }
    if (touched_place != nullptr) {
        // Who taps faster than a comic shows its button goes on where it was.
        touched_place->drawn = now;
        touched.button = touched_place->buttons;
    }
    return touched;
}

} // namespace GrrPort::Grr::Buttons
