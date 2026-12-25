// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

// The trophy list in the game: the progress and the trophies of the trophy files in the user
// folder, over the game. While it is open the game reads a neutral pad.
namespace GrrPort::TrophyList {

/// Opens the trophy list, or closes it when it is open.
void Toggle();

} // namespace GrrPort::TrophyList
