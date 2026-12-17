// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

// The Lua half of the high frame rate fixes. The eboot embeds /Common/Layout.lua,
// /Common/Math.lua and /Sandbox/Init.lua as text; each is rewritten in place from the player's own
// copy: the game's code without its comments, then GRRport's pacing code, padded to the same
// length. The comic demo's gcd.Step still runs every frame, since the title stays black when it
// skips frames; Math.lua's code paces the comics' counts of time instead: the first cut's wait and
// ComicDemo:getStableFrame.
namespace GrrPort::FrameRateLua {

/// After the patch file's lines: rewrites the three files when the frame rate fixes apply. A file
/// that is not version 01.00's, or a result that differs from the tested one, leaves all three.
void Apply();

} // namespace GrrPort::FrameRateLua
