// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

// How far from the light the frame looks its shadow maps up: each cell of a cascade's layer holds
// the farthest such depth in it, as its bits, whose order is the depths' own from 0 on, and 0
// where nothing looks. A caster behind that depth in every cell it covers shades nothing that
// shows. Levels of cells one after another, each level's twice as wide as the one's before; the
// frame's cells lie beside the last frame's, which a kept cascade was drawn by.

// Casters::FirstCascade.
const uint FirstCascade = 1;
const int Cells = 64;
const int CellLevels = 4;
const uint CascadeCells = 64 * 64 + 32 * 32 + 16 * 16 + 8 * 8;

// What rounding may move a depth by here and in the programs that draw and look up.
const float DepthSlack = 1.0 / 4096.0;

layout(std430, set = 0, binding = 2) buffer Reach {
    uint cells_farthest[];
};

// Where the cells of a level start.
uint CellsOf(uint turn, uint cascade, int level) {
    const uint firsts[CellLevels] = uint[](0, 4096, 5120, 5376);
    return (turn * 4 + cascade) * CascadeCells + firsts[level];
}

// The cells from low to high, in cells of the first level, at the level where they are no more
// than most a side. False when they all lie outside.
bool CellsWithin(vec2 low, vec2 high, int most, out ivec2 from, out ivec2 to, out int level) {
    const vec2 bound = vec2(Cells);
    from = ivec2(clamp(floor(low), vec2(-1.0), bound));
    to = ivec2(clamp(floor(high), vec2(-1.0), bound));
    if (any(lessThan(to, ivec2(0))) || any(greaterThanEqual(from, ivec2(Cells)))) {
        return false;
    }
    from = max(from, ivec2(0));
    to = min(to, ivec2(Cells - 1));
    level = 0;
    while (level < CellLevels - 1 && any(greaterThanEqual((to >> level) - (from >> level),
                                                          ivec2(most)))) {
        level++;
    }
    from >>= level;
    to >>= level;
    return true;
}
