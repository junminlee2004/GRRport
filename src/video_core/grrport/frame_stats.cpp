// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cmath>
#include <mutex>
#include <string>
#include <fmt/format.h>
#include <imgui.h>

#include "video_core/grrport/frame_stats.h"

namespace GrrPort::FrameStats {

namespace {

std::mutex g_mutex;
Values g_values;

// The outline is about a fourteenth of the font's height, at least a pixel.
void OutlinedText(const std::string& text) {
    ImDrawList* const list = ImGui::GetWindowDrawList();
    ImFont* const font = ImGui::GetFont();
    const float size = ImGui::GetFontSize();
    const float width = std::max(1.0f, std::round(size / 14.0f));
    const ImVec2 at = ImGui::GetCursorScreenPos();
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            if (dx != 0 || dy != 0) {
                list->AddText(font, size, ImVec2{at.x + dx * width, at.y + dy * width},
                              IM_COL32(0, 0, 0, 255), text.c_str());
            }
        }
    }
    list->AddText(font, size, at, IM_COL32(255, 255, 255, 255), text.c_str());
    ImGui::Dummy(ImGui::CalcTextSize(text.c_str()));
}

} // namespace

void Publish(const Values& values) {
    std::scoped_lock lock{g_mutex};
    g_values = values;
}

void Draw() {
    Values values;
    {
        std::scoped_lock lock{g_mutex};
        values = g_values;
    }
    std::string line = fmt::format("FPS {:.0f} ({:.1f} ms) | CPU FPS {:.0f}", values.fps,
                                   values.fps > 0.0 ? 1000.0 / values.fps : 0.0, values.game_fps);
    if (values.gpu_ms > 0.0) {
        line += fmt::format(" | GPU FPS {:.0f}", 1000.0 / values.gpu_ms);
    }
    line += fmt::format(" | Render thread {:.2f} ms | Render thread wait {:.2f} ms | Capture "
                        "thread {:.2f} ms",
                        values.render_ms, values.wait_ms, values.capture_ms);
    OutlinedText(line);
}

} // namespace GrrPort::FrameStats
