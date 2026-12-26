// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

// The farthest depth in square tiles of the scene's: levels of them one after another, row by row,
// each level's tiles twice as wide as the one's before. Their count is a multiple of the last
// level's, so that every level halves it. A stage that may only read them says so.

#ifndef FARTHEST_BINDING
#define FARTHEST_BINDING 1
#define FARTHEST_ACCESS
#endif

const int TileSize = 8;
const int Levels = 4;

layout(std430, set = 0, binding = FARTHEST_BINDING) FARTHEST_ACCESS buffer Farthest {
    float tiles_farthest[];
};

ivec2 Tiles(ivec2 extent) {
    const int last = TileSize << (Levels - 1);
    return ((extent + last - 1) / last) << (Levels - 1);
}

int TileAt(ivec2 tiles, int level, ivec2 tile) {
    int first = 0;
    for (int l = 0; l < level; l++) {
        first += (tiles.x >> l) * (tiles.y >> l);
    }
    return first + tile.y * (tiles.x >> level) + tile.x;
}
