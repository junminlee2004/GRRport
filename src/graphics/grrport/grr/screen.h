// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <cstddef>
#include <vector>
#include "common/types.h"
#include "graphics/grrport/grr/scene.h"
#include "graphics/grrport/grr/scene_ring.h"
#include "graphics/grrport/memory.h"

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
    /// Shows the texture as the game's comics do: smoothly, times the colour, blended over.
    bool art = false;
    /// Lies under the controls of the PS Vita's options page, and stays when they scroll.
    bool under = false;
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

/// The passes that draw the picture into a window's image of that format instead: the first over
/// what it held, and those that draw over the picture as LoadPass does. Both leave it in the
/// attachment layout. A framebuffer or pipeline of one fits the other.
vk::RenderPass WindowPass(bool first);

/// Render thread, with the GPU idle: makes the mask of a back buffer of extent. False without room.
bool CreateMask(vk::Extent2D extent);

/// Render thread, with the GPU idle: the held frame (the frame the game captured, of extent, in the
/// shader-read layout) that draws of Scene::ScreenTextureHeld read.
void SetHeldFrame(vk::ImageView view, vk::Extent2D extent);

/// Render thread: how many of the packet's first 2D draws hide all that was drawn before them, the
/// scene too, as the last of them covers the whole screen; 0 when the frame shows through. It never
/// falls while the packet is held.
u32 Cover(const SceneRing::Packet& packet);

/// Render thread: whether the packet's 2D draws come out the same when they are drawn once more.
/// The mask keeps what earlier frames drew, so they must start it anew.
bool CanRepeat(const SceneRing::Packet& packet);

/// Render thread, outside a render pass, after the screen's target or the window's image holds the
/// frame, which with cover (the packet's) it need not: draws the packet's 2D draws over it
/// (framebuffer, of extent, made for LoadPass or, with window, WindowPass) and into the mask. With
/// over_scene the target's alpha keeps the share of the scene that the draws leave, for the HDR
/// window's present.
void Record(vk::CommandBuffer cmd, const SceneRing::Packet& packet, bool window,
            vk::Framebuffer framebuffer, vk::Extent2D extent, bool over_scene, u32 cover);

/// Draw thread, as a draw of the device wrapper is called: its CB_BLEND0_CONTROL, with the bit for
/// a separate alpha blend, which the wrapper only sets as it writes the draw's commands
/// (FUN_00413dd0: when the colour's blend and the alpha's are not the same).
u32 BlendControl(u64 device);

/// A blend factor of CB_BLEND0_CONTROL as Vulkan's, of the ten the game uses.
vk::BlendFactor BlendFactor(u32 factor);

} // namespace GrrPort::Grr::Screen
