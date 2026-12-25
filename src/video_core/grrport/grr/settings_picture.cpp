// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <atomic>
#include <cstring>
#include <exception>
#include <span>
#include <thread>
#include <vector>

#include "common/logging/log.h"
#include "common/thread.h"
#include "core/prompt_packs/prompt_packs.h"
#include "video_core/grrport/grr/settings_picture.h"
#include "video_core/grrport/grr/textures.h"

namespace GrrPort::Grr::SettingsPicture {

namespace {

// Hekseville's clock tower with Kat before it. It is the same file in every region's copy.
constexpr char Archive[] = "/app0/arc/arc_3_ep_31_31.psarc";
constexpr char Member[] = "bp/gallery/gallery_illustration_001.gnf";

// GNF data: "GNF ", the bytes after the first 8 up to the pixels, then at 0x10 the T#, whose words
// 1 to 3 hold the format, the size, and the channels' order with the tiling, and word 4 the pitch.
constexpr u32 GnfMagic = 0x20464e47;
constexpr u32 SharpWord = 4;
constexpr u32 FormatMask = 0x3ff00000;
constexpr u32 Rgba8Srgb = 0x24a00000;
// One level of a 2D image, blue first, in Thin1DThin tiles of 8 x 8 texels.
constexpr u32 LayoutMask = 0xf1ff0fff;
constexpr u32 BlueFirstTiled = 0x90d00f2e;
constexpr u32 TileTexels = 64;

// What black and white become, and the part of its own colours the picture keeps, of 256.
constexpr std::array<u32, 3> Shade{20, 9, 38};
constexpr std::array<u32, 3> Light{184, 92, 204};
constexpr u32 Kept = 154;

struct Image {
    u32 width = 0;
    u32 height = 0;
    std::vector<u8> texels;
};

// The picture at half its size, tinted, or an empty one.
Image Read(std::span<const u8> gnf) {
    std::array<u32, 9> words;
    if (gnf.size() < sizeof(words)) {
        return {};
    }
    std::memcpy(words.data(), gnf.data(), sizeof(words));
    const u64 data = u64{words[1]} + 8;
    const u32 size = words[SharpWord + 2];
    const u32 tiles_across = (((words[SharpWord + 4] >> 13) & 0x3fff) + 1 + 7) / 8;
    const u32 width = ((size & 0x3fff) + 1) / 2;
    const u32 height = (((size >> 14) & 0x3fff) + 1) / 2;
    const u32 tiles_down = (height + 3) / 4;
    if (words[0] != GnfMagic || (words[SharpWord + 1] & FormatMask) != Rgba8Srgb ||
        (words[SharpWord + 3] & LayoutMask) != BlueFirstTiled || width == 0 || height == 0 ||
        width > tiles_across * 4 ||
        data + u64{tiles_across} * tiles_down * TileTexels * 4 > gnf.size()) {
        return {};
    }
    Image image{width, height, std::vector<u8>(u64{width} * height * 4)};
    for (u32 y = 0; y < height; y++) {
        for (u32 x = 0; x < width; x++) {
            // A tile's texels follow each other in Morton order, so each four make a square.
            const u32 square = (x & 1) | ((y & 1) << 1) | ((x & 2) << 1) | ((y & 2) << 2);
            const u64 tile = u64{y / 4} * tiles_across + x / 4;
            const u8* const from = gnf.data() + data + (tile * TileTexels + square * 4) * 4;
            std::array<u32, 3> colour;
            for (u32 i = 0; i < 3; i++) {
                const u32 c = 2 - i;
                colour[i] = (from[c] + from[c + 4] + from[c + 8] + from[c + 12]) / 4;
            }
            const u32 grey = (77 * colour[0] + 150 * colour[1] + 29 * colour[2]) / 256;
            u8* const to = image.texels.data() + (u64{y} * width + x) * 4;
            for (u32 i = 0; i < 3; i++) {
                const u32 value = (Kept * colour[i] + (256 - Kept) * grey) / 256;
                to[i] = static_cast<u8>((Shade[i] * (255 - value) + Light[i] * value) / 255);
            }
            to[3] = 255;
        }
    }
    return image;
}

// The serial of the picture's texture, set last.
std::atomic<u32> g_serial{0};
float g_aspect = 1.0f;

} // namespace

void Load() {
    std::thread([] {
        Common::SetCurrentThreadName("GRRport:SettingsPicture");
        // An exception that leaves a thread ends the game.
        try {
            const Image image = Read(PromptPacks::ReadGameFile(Archive, Member));
            if (image.texels.empty()) {
                LOG_WARNING(Render_Vulkan, "GRRport: no picture for the settings: {}", Member);
                return;
            }
            g_aspect = static_cast<float>(image.width) / static_cast<float>(image.height);
            g_serial.store(Textures::AddPicture(image.width, image.height, image.texels),
                           std::memory_order_release);
        } catch (const std::exception& e) {
            LOG_WARNING(Render_Vulkan, "GRRport: no picture for the settings: {}", e.what());
        }
    }).detach();
}

Picture Find() {
    const u32 serial = g_serial.load(std::memory_order_acquire);
    if (serial == 0) {
        return {};
    }
    return {Textures::FindPicture(serial), g_aspect};
}

} // namespace GrrPort::Grr::SettingsPicture
