// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cstring>
#include <functional>
#include <string>
#include <utility>
#include <fmt/format.h>

#include "common/logging/log.h"
#include "video_core/grrport/grr/frame_capture.h"
#include "video_core/grrport/grr/renderer.h"
#include "video_core/grrport/hooks.h"

namespace GrrPort::Grr::FrameCapture {

namespace {

// FUN_00428de0(result, renderer, frame packet) draws the 3D frame from the packet.
constexpr Hooks::Entry DrawFrame{0x428de0, 6, Hooks::FramePrologue};

// The frame packet as FUN_0066cfc0 leaves it before the frame: the count of the render queue's
// keys, and each category's count of keys.
constexpr u64 QueueCount = 0x2c0c;
constexpr u64 CategoryCounts = 0x4b58;
constexpr size_t Categories = 0x46;
// The eye position of the camera block the frame draws with.
constexpr u64 CameraPosition = 0x1c0;

// 3D frames between two reports, 10 s at the game's 60 frames per second.
constexpr u32 ReportPeriod = 600;

// Draw thread only.
u32 g_frames = 0;
// The renderer runs and takes one signal per 3D frame.
bool g_render = false;

template <typename T>
T Read(u64 address) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(T));
    return value;
}

// Logs the render queue's size per category and the camera of one frame.
void Report(u64 packet) {
    std::array<std::pair<u32, u32>, Categories> counts{};
    u32 used = 0;
    for (u32 i = 0; i < Categories; i++) {
        counts[i] = {Read<u32>(packet + CategoryCounts + i * 4), i};
        used += counts[i].first != 0 ? 1 : 0;
    }
    std::ranges::sort(counts, std::greater{});
    std::string largest;
    for (size_t i = 0; i < 5 && counts[i].first != 0; i++) {
        largest += fmt::format(" {:#04x}:{}", counts[i].second, counts[i].first);
    }
    const auto eye = Read<std::array<float, 3>>(packet + CameraPosition);
    LOG_INFO(Render_Vulkan,
             "GRRport: 3D frame: {} queue keys in {} categories, the largest{}; camera at "
             "({:.1f}, {:.1f}, {:.1f})",
             Read<u32>(packet + QueueCount), used, largest, eye[0], eye[1], eye[2]);
}

void PS4_SYSV_ABI OnDrawFrame(u32, const Hooks::Registers* registers, u64) {
    const u64 packet = registers->rdx;
    if (g_render) {
        Renderer::OnGameFrame();
    }
    if (packet != 0 && ++g_frames == ReportPeriod) {
        g_frames = 0;
        Report(packet);
    }
}

} // namespace

bool Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    const Hooks::Result result =
        Hooks::ObserveEntry(module_base, DrawFrame, c, capacity, &OnDrawFrame, 0);
    if (result != Hooks::Result::Hooked && result != Hooks::Result::Chained) {
        LOG_ERROR(Render_Vulkan, "GRRport: the 3D frame's entry is not the expected code");
        return false;
    }
    LOG_INFO(Render_Vulkan, "GRRport: observing Gravity Rush Remastered's 3D frames");
    if (Renderer::Wanted()) {
        g_render = true;
        Renderer::Start();
    }
    return true;
}

} // namespace GrrPort::Grr::FrameCapture
