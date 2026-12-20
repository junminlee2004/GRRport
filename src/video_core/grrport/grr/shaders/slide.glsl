// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

// A shadow lookup point slid from p along toward to the first face it reaches of the box at corner,
// so what p belongs to does not shadow itself. An axis toward does not move along has no face.
vec3 Slide(vec3 p, vec3 toward, vec3 corner) {
    float t = 3.0e38;
    for (int i = 0; i < 3; i++) {
        if (toward[i] != 0.0) {
            t = min(t, (corner[i] - p[i]) / toward[i]);
        }
    }
    return any(notEqual(toward, vec3(0.0))) ? p + toward * t : p;
}
