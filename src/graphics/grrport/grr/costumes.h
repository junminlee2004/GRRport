// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

// The extras that unlock the outfits in the wardrobe at Kat's home before the story or the side
// missions do. Nothing about them is saved but the outfit she wears.
namespace GrrPort::Grr::Costumes {

/// When the executable loads, before Scripts::Install.
void Install();

} // namespace GrrPort::Grr::Costumes
