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
#include "graphics/grrport/grr/settings_picture.h"
#include "graphics/grrport/grr/textures.h"

namespace GrrPort::Grr::SettingsPicture {

namespace {

// Hekseville's clock tower with Kat before it. It is the same file in every region's copy.
constexpr char Archive[] = "/app0/arc/arc_3_ep_31_31.psarc";
constexpr char Member[] = "bp/gallery/gallery_illustration_001.gnf";
// The parts of the options page's sliders and switches.
constexpr char PlateArchive[] = "/app0/arc/arc_2_ep_12_30.psarc";
constexpr char RaisedMember[] = "gcd/opt_btn.gnf";
constexpr char SunkenMember[] = "gcd/opt_frame.gnf";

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

// How bright the picture is behind the rows' white texts, of 256.
constexpr u32 Brightness = 112;

struct Image {
    u32 width = 0;
    u32 height = 0;
    std::vector<u8> texels;
};

// A file's texels, in tiles, or none if it is not of the expected kind.
struct Tiles {
    u32 width = 0;
    u32 height = 0;
    u32 across = 0;
    const u8* texels = nullptr;

    const u8* At(u32 x, u32 y) const {
        // A tile's texels follow each other in Morton order.
        u32 inside = 0;
        for (u32 bit = 0; bit < 3; bit++) {
            inside |= (x >> bit & 1) << (2 * bit) | (y >> bit & 1) << (2 * bit + 1);
        }
        return texels + ((u64{y / 8} * across + x / 8) * TileTexels + inside) * 4;
    }
};

Tiles Open(std::span<const u8> gnf) {
    std::array<u32, 9> words;
    if (gnf.size() < sizeof(words)) {
        return {};
    }
    std::memcpy(words.data(), gnf.data(), sizeof(words));
    const u64 data = u64{words[1]} + 8;
    const u32 size = words[SharpWord + 2];
    const Tiles tiles{.width = (size & 0x3fff) + 1,
                      .height = ((size >> 14) & 0x3fff) + 1,
                      .across = (((words[SharpWord + 4] >> 13) & 0x3fff) + 1 + 7) / 8,
                      .texels = gnf.data() + data};
    if (words[0] != GnfMagic || (words[SharpWord + 1] & FormatMask) != Rgba8Srgb ||
        (words[SharpWord + 3] & LayoutMask) != BlueFirstTiled || tiles.width > tiles.across * 8 ||
        data + u64{tiles.across} * ((tiles.height + 7) / 8) * TileTexels * 4 > gnf.size()) {
        return {};
    }
    return tiles;
}

// A small picture as it is, or an empty one.
Image ReadWhole(std::span<const u8> gnf) {
    const Tiles tiles = Open(gnf);
    Image image{tiles.width, tiles.height, std::vector<u8>(u64{tiles.width} * tiles.height * 4)};
    for (u32 y = 0; y < tiles.height; y++) {
        for (u32 x = 0; x < tiles.width; x++) {
            const u8* const from = tiles.At(x, y);
            const std::array<u8, 4> texel{from[2], from[1], from[0], from[3]};
            std::memcpy(image.texels.data() + (u64{y} * tiles.width + x) * 4, texel.data(), 4);
        }
    }
    return image;
}

// The picture at half its size, darkened, or an empty one.
Image Read(std::span<const u8> gnf) {
    const Tiles tiles = Open(gnf);
    const u32 width = tiles.width / 2;
    const u32 height = tiles.height / 2;
    Image image{width, height, std::vector<u8>(u64{width} * height * 4)};
    for (u32 y = 0; y < height; y++) {
        for (u32 x = 0; x < width; x++) {
            // Each four that follow each other make a square.
            const u8* const from = tiles.At(x * 2, y * 2);
            u8* const to = image.texels.data() + (u64{y} * width + x) * 4;
            for (u32 i = 0; i < 3; i++) {
                const u32 c = 2 - i;
                const u32 sum = from[c] + from[c + 4] + from[c + 8] + from[c + 12];
                to[i] = static_cast<u8>(sum * Brightness / (4 * 256));
            }
            to[3] = 255;
        }
    }
    return image;
}

// The serial of the picture's texture, set last.
std::atomic<u32> g_serial{0};
std::atomic<u32> g_raised{0};
std::atomic<u32> g_sunken{0};
float g_aspect = 1.0f;

void LoadPlate(const char* member, std::atomic<u32>& serial) {
    const Image image = ReadWhole(PromptPacks::ReadGameFile(PlateArchive, member));
    if (image.texels.empty()) {
        LOG_WARNING(Render_Vulkan, "GRRport: no picture for the options page: {}", member);
        return;
    }
    serial = Textures::AddPicture(image.width, image.height, image.texels);
}

} // namespace

void Load() {
    std::thread([] {
        Common::SetCurrentThreadName("GRRport:SettingsPicture");
        // An exception that leaves a thread ends the game.
        try {
            LoadPlate(RaisedMember, g_raised);
            LoadPlate(SunkenMember, g_sunken);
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

Plates FindPlates() {
    const u32 raised = g_raised;
    const u32 sunken = g_sunken;
    if (raised == 0 || sunken == 0) {
        return {};
    }
    return {Textures::FindPicture(raised), Textures::FindPicture(sunken)};
}

} // namespace GrrPort::Grr::SettingsPicture
