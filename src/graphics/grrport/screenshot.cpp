// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <atomic>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <utility>
#include <fmt/chrono.h>
#include <stb_image_write.h>

#include "common/elf_info.h"
#include "common/io_file.h"
#include "common/logging/log.h"
#include "common/path_util.h"
#include "core/game_check/game_patches.h"
#include "graphics/grrport/screenshot.h"
#include "imgui/notifications_layer.h"

namespace GrrPort::Screenshot {

namespace {

std::atomic<bool> g_asked{false};

std::filesystem::path NewPath() {
    using namespace std::chrono;
    const auto dir = Common::FS::GetUserPath(Common::FS::PathType::UserDir) / "screenshots";
    std::filesystem::create_directories(dir);
    const auto now = system_clock::now();
    const std::time_t time = system_clock::to_time_t(now);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &time);
#else
    localtime_r(&time, &local);
#endif
    const auto ms = duration_cast<milliseconds>(now.time_since_epoch()).count() % 1000;
    return dir / fmt::format("{}_{:%Y%m%d_%H%M%S}_{:03}.png",
                             Common::ElfInfo::Instance().GameSerial(), local, ms);
}

} // namespace

void Request() {
    g_asked = true;
}

bool Wanted() {
    return g_asked;
}

bool Take() {
    return g_asked.exchange(false);
}

void Save(std::vector<u8> rgba, u32 width, u32 height) {
    for (size_t alpha = 3; alpha < rgba.size(); alpha += 4) {
        rgba[alpha] = 0xff;
    }
    std::vector<u8> png;
    const auto append = [](void* context, void* data, int size) {
        const auto* bytes = static_cast<const u8*>(data);
        static_cast<std::vector<u8>*>(context)->insert(
            static_cast<std::vector<u8>*>(context)->end(), bytes, bytes + size);
    };
    const auto path = NewPath();
    const std::string name = Common::FS::PathToUTF8String(path);
    if (stbi_write_png_to_func(append, &png, static_cast<int>(width), static_cast<int>(height), 4,
                               rgba.data(), 0) == 0 ||
        Common::FS::IOFile::WriteBytes(path, png) != png.size()) {
        LOG_ERROR(Render_Vulkan, "Failed saving screenshot to {}", name);
        return;
    }
    LOG_INFO(Render_Vulkan, "Saved screenshot: {}", name);
    if (GamePatches::IsEnabled("Disable F12 Screenshot Popup", "", false)) {
        return;
    }
    shadNotifications::QueueNotification("Saved screenshot:\n" + name, 3.0f,
                                         shadNotifications::position::BottomRight, std::move(png));
}

} // namespace GrrPort::Screenshot
