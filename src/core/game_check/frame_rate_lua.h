// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

// The Lua half of the high frame rate fixes. The eboot embeds /Common/Layout.lua and
// /Sandbox/Init.lua as text; each is rewritten in place from the player's own copy: the game's
// code without its comments, then GRRport's pacing code, padded to the same length. The comic
// demo's gcd.Step runs every frame: the title stays black when it skips frames.
namespace GrrPort::FrameRateLua {

/// After the patch file's lines: rewrites both files when the frame rate fixes apply. A file that
/// is not version 01.00's, or a result that differs from the tested one, leaves both.
void Apply();

} // namespace GrrPort::FrameRateLua
