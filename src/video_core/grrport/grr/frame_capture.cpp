// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <functional>
#include <string>
#include <utility>
#include <fmt/format.h>

#include "common/logging/log.h"
#include "video_core/grrport/grr/frame_capture.h"
#include "video_core/grrport/grr/renderer.h"
#include "video_core/grrport/grr/scene.h"
#include "video_core/grrport/grr/scene_ring.h"
#include "video_core/grrport/hooks.h"

namespace GrrPort::Grr::FrameCapture {

namespace {

// FUN_00428de0(result, renderer, frame packet) draws the 3D frame from the packet.
constexpr Hooks::Entry DrawFrame{0x428de0, 6, Hooks::FramePrologue};

// The frame packet as FUN_0066cfc0 leaves it before the frame. The camera block's view-projection
// and eye; the render queue: its 8-byte keys {category << 24 | order, item offset / 16}, their
// count, the item memory and each category's count of keys; the two blocks of the frame's
// constant memory (FUN_0066c450).
constexpr u64 ViewProj = 0x140;
constexpr u64 CameraPosition = 0x1c0;
constexpr u64 QueueCount = 0x2c0c;
constexpr u64 Items = 0x2c20;
constexpr u64 Keys = 0x2c28;
constexpr u64 ConstantBlock = 0x2c48;
constexpr u64 OverflowBlock = 0x2c60;
constexpr u64 CategoryCounts = 0x4b58;
constexpr size_t Categories = 0x46;

// An item's vertex constants: {constant block, offset in it, size}, bound to slot 1 by the
// category draws (FUN_00654780).
constexpr u64 ItemConstants = 0x48;

// 3D frames between two reports, 10 s at the game's 60 frames per second.
constexpr u32 ReportPeriod = 600;

using Matrix = std::array<float, 16>;

// Draw thread only.
u32 g_frames = 0;
u64 g_frame = 0;
// The renderer runs and takes one scene per 3D frame.
bool g_render = false;
std::chrono::nanoseconds g_capture{};
Scene::Header g_last{};

template <typename T>
T Read(u64 address) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(T));
    return value;
}

bool Near(float a, float b) {
    return std::abs(a - b) <= 1e-3f * std::max(1.0f, std::abs(b));
}

// Whether product = a * b, with element (r, c) at r * 4 + c.
bool IsProduct(const Matrix& a, const Matrix& b, const Matrix& product) {
    for (u32 r = 0; r < 4; r++) {
        for (u32 c = 0; c < 4; c++) {
            float sum = 0.0f;
            for (u32 k = 0; k < 4; k++) {
                sum += a[r * 4 + k] * b[k * 4 + c];
            }
            if (!Near(sum, product[r * 4 + c])) {
                return false;
            }
        }
    }
    return true;
}

// Writes the camera and one marker per item whose constants begin with World and
// World * ViewProj into a ring slot.
void Capture(u64 packet) {
    const auto start = std::chrono::steady_clock::now();
    u8* const slot = SceneRing::Begin();
    if (slot == nullptr) {
        return;
    }
    Scene::Header header{};
    header.view_proj = Read<Matrix>(packet + ViewProj);
    const auto eye = Read<std::array<float, 3>>(packet + CameraPosition);
    header.eye = {eye[0], eye[1], eye[2], 1.0f};
    const u64 keys = Read<u64>(packet + Keys);
    const u64 items = Read<u64>(packet + Items);
    const u64 block = Read<u64>(packet + ConstantBlock);
    const u64 overflow = Read<u64>(packet + OverflowBlock);
    header.keys = std::min(Read<u32>(packet + QueueCount), Scene::MaxMarkers);
    auto* const markers = reinterpret_cast<Scene::Marker*>(slot);
    for (u32 i = 0; i < header.keys; i++) {
        const u64 key = Read<u64>(keys + i * 8ull);
        const u64 item = items + ((key >> 32) << 4);
        const u64 constants = Read<u64>(item + ItemConstants);
        if (constants == 0 || (constants != block && constants != overflow)) {
            header.no_constants++;
            continue;
        }
        const u64 address = Read<u64>(constants) + Read<s32>(item + ItemConstants + 8);
        if (Read<u32>(item + ItemConstants + 12) < 2 * sizeof(Matrix)) {
            header.other_layout++;
            continue;
        }
        const Matrix world = Read<Matrix>(address);
        const Matrix world_view_proj = Read<Matrix>(address + sizeof(Matrix));
        std::array<float, 3> position;
        if (IsProduct(world, header.view_proj, world_view_proj)) {
            header.row_major++;
            position = {world[12], world[13], world[14]};
        } else if (IsProduct(header.view_proj, world, world_view_proj)) {
            header.column_major++;
            position = {world[3], world[7], world[11]};
        } else {
            header.other_layout++;
            continue;
        }
        markers[header.markers++] = {position[0], position[1], position[2],
                                     static_cast<u32>(key >> 24) & 0xff};
    }
    SceneRing::Publish(++g_frame, header);
    g_last = header;
    g_capture += std::chrono::steady_clock::now() - start;
}

// Logs the render queue's size per category and the camera of one frame, and what the captures
// since the last report found.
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
    if (g_render) {
        LOG_INFO(Render_Vulkan,
                 "GRRport: capture {:.3f} ms; last frame {} markers of {} keys: World and "
                 "World * ViewProj {} row-major, {} column-major, {} other constants, {} without "
                 "constants; {} frames skipped for want of a slot",
                 std::chrono::duration<double, std::milli>(g_capture).count() / ReportPeriod,
                 g_last.markers, g_last.keys, g_last.row_major, g_last.column_major,
                 g_last.other_layout, g_last.no_constants, SceneRing::Skipped());
    }
    g_capture = {};
}

void PS4_SYSV_ABI OnDrawFrame(u32, const Hooks::Registers* registers, u64) {
    const u64 packet = registers->rdx;
    if (packet == 0) {
        return;
    }
    if (g_render) {
        Capture(packet);
    }
    if (++g_frames == ReportPeriod) {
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
