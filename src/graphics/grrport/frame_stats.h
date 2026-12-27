// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

// The frame statistics for the F10 counter: the renderer publishes them twice a second.
namespace GrrPort::FrameStats {

struct Values {
    /// Frames per second the renderer gave the window, the generated ones among them.
    double fps = 0.0;
    /// Game frames per second, as the game's own threads finish them.
    double game_fps = 0.0;
    /// GPU time per drawn frame, render thread work per drawn frame, its wait for a frame slot
    /// and a swapchain image, and the scene's capture on the game's draw thread.
    double gpu_ms = 0.0;
    double render_ms = 0.0;
    double wait_ms = 0.0;
    double capture_ms = 0.0;
};

/// Any thread.
void Publish(const Values& values);

/// In an ImGui window: the counter on one line, white with a black outline.
void Draw();

} // namespace GrrPort::FrameStats
