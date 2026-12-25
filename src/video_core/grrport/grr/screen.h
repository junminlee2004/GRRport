// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <cstddef>
#include <vector>
#include "common/types.h"
#include "video_core/grrport/grr/scene.h"
#include "video_core/grrport/memory.h"

namespace Xbyak {
class CodeGenerator;
}

// The game's 2D pass (FUN_00467a20): its draws through the device wrapper, captured as it makes
// them with the data their programs read, and drawn with the renderer's ports of the Screen and
// ComicDemo programs over the screen's sRGB target, where the game draws them over its sRGB back
// buffer, and into the comic's mask.
namespace GrrPort::Grr::Screen {

/// When the executable loads: observes the device wrapper's draws.
bool Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

/// Game's render thread, as the 2D pass starts and ends: its draws go into slot, with header.
void Begin(u8* slot, Scene::Header& header);
void End();

/// A rectangle on the game's screen of 960 x 540: left, top, right, bottom, and its colour, times
/// its alpha where that is below 1. With a texture's descriptor it shows that instead, from the
/// texture coordinates left, top to right, bottom.
struct Box {
    std::array<float, 4> area;
    std::array<float, 4> colour;
    u32 texture = 0;
    std::array<float, 4> part{};
};

/// Game's thread, each frame: moves the pause menu's page up by scroll of its 540 rows, below its
/// header, and draws boxes there, under the texts that are placed OwnTextShift to the left. The
/// PS Vita's options page keeps its name and its two bubbles instead.
enum class Menu { Tabs, VitaOptions };
void ShowBoxes(float scroll, std::vector<Box> boxes, Menu menu = Menu::Tabs);
inline constexpr float OwnTextShift = 3000.0f;

/// A corner of a triangle on the game's screen of 960 x 540, and its colour, not premultiplied.
struct Point {
    std::array<float, 2> at;
    std::array<float, 4> colour;
};

/// Any thread: where on the game's screen of 960 x 540 a pixel of the window lies.
std::array<float, 2> FromWindow(float x, float y);

/// Render thread: creates the passes, the set and the pipelines; ring holds the scene ring's slots.
/// Only with hdr can Record draw over_scene.
bool Create(const Device& device, Memory& memory, bool hdr);

/// Render thread: points the pass's set at ring's 2D draws and data, which layout places.
void Rebind(vk::Buffer ring, const Scene::Layout& layout);

/// The pass that draws over the screen's target, R8G8B8A8_SRGB, which it keeps; the target is in
/// the shader-read layout before and after.
vk::RenderPass LoadPass();

/// Render thread, with the GPU idle: makes the mask of a back buffer of extent. False without room.
bool CreateMask(vk::Extent2D extent);

/// Render thread, with the GPU idle: the held frame (the frame the game captured, in the
/// shader-read layout) that draws of Scene::ScreenTextureHeld read.
void SetHeldFrame(vk::ImageView view);

/// Render thread: the descriptors of the textures that the packet's draws need and that were queued
/// as they were captured. slot is as for Record.
std::vector<u32> Queued(const Scene::Header& header, const u8* slot);

/// Render thread, outside a render pass, after the screen's target holds the frame: draws the
/// packet's 2D draws over it (framebuffer, LoadPass's, of extent) and into the mask. slot is the
/// packet's slot as the CPU sees it, at offset in the ring. With over_scene the target's alpha
/// keeps the share of the scene that the draws leave, for the HDR window's present.
void Record(vk::CommandBuffer cmd, const Scene::Header& header, const u8* slot, u64 offset,
            vk::Framebuffer framebuffer, vk::Extent2D extent, bool over_scene);

/// Draw thread, as a draw of the device wrapper is called: its CB_BLEND0_CONTROL, with the bit for
/// a separate alpha blend, which the wrapper only sets as it writes the draw's commands
/// (FUN_00413dd0: when the colour's blend and the alpha's are not the same).
u32 BlendControl(u64 device);

/// A blend factor of CB_BLEND0_CONTROL as Vulkan's, of the ten the game uses.
vk::BlendFactor BlendFactor(u32 factor);

} // namespace GrrPort::Grr::Screen
