// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <string_view>
#include <utility>
#include <SDL3/SDL_clipboard.h>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_init.h>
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
std::atomic<bool> g_copy{false};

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

void Append(void* bytes, void* data, int size) {
    const auto* from = static_cast<const u8*>(data);
    auto& to = *static_cast<std::vector<u8>*>(bytes);
    to.insert(to.end(), from, from + size);
}

// A picture for the clipboard. Windows takes the first of the types, which every program reads.
struct Copied {
    std::vector<u8> bmp;
    std::vector<u8> png;
};
constexpr const char* Bmp = "image/bmp";
constexpr const char* Png = "image/png";

void SDLCALL CopyOnMainThread(void* copied) {
    std::array types{Bmp, Png};
    if (!SDL_SetClipboardData(
            [](void* data, const char* type, size_t* size) -> const void* {
                const auto& picture = *static_cast<const Copied*>(data);
                const std::vector<u8>& bytes =
                    std::string_view{type} == Png ? picture.png : picture.bmp;
                *size = bytes.size();
                return bytes.data();
            },
            [](void* data) { delete static_cast<Copied*>(data); }, copied, types.data(),
            types.size())) {
        LOG_ERROR(Render_Vulkan, "GRRport: no copy of the screenshot: {}", SDL_GetError());
    }
}

void Copy(const std::vector<u8>& rgba, u32 width, u32 height, const std::vector<u8>& png) {
    std::vector<u8> rgb;
    rgb.reserve(rgba.size() / 4 * 3);
    for (size_t pixel = 0; pixel < rgba.size(); pixel += 4) {
        rgb.insert(rgb.end(), &rgba[pixel], &rgba[pixel] + 3);
    }
    auto* const copied = new Copied{.png = png};
    stbi_write_bmp_to_func(&Append, &copied->bmp, static_cast<int>(width), static_cast<int>(height),
                           3, rgb.data());
    // The pixels' size in the header, which stb leaves 0 and SDL needs.
    constexpr size_t SizeImage = 34;
    const u32 pixels = static_cast<u32>(copied->bmp.size() - 54);
    std::memcpy(&copied->bmp[SizeImage], &pixels, sizeof(pixels));
    SDL_RunOnMainThread(&CopyOnMainThread, copied, false);
}

} // namespace

void Request(bool copy) {
    if (copy) {
        g_copy = true;
    }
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
    const int made = stbi_write_png_to_func(&Append, &png, static_cast<int>(width),
                                            static_cast<int>(height), 4, rgba.data(), 0);
    if (g_copy.exchange(false)) {
        Copy(rgba, width, height, png);
    }
    const auto path = NewPath();
    const std::string name = Common::FS::PathToUTF8String(path);
    if (made == 0 || Common::FS::IOFile::WriteBytes(path, png) != png.size()) {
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
