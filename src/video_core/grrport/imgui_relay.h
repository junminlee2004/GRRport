// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "video_core/grrport/device.h"

struct ImDrawData;
union SDL_Event;

namespace ImGui {
struct Texture;
}

namespace GrrPort {
class Memory;
}

// ImGui's windows (save and load prompts, messages, notices) over the renderer's picture. Each
// ImGui frame's draw lists are copied on the present thread, with the pixels of the textures they
// sample, and the renderer draws them last, scaled from ImGui's canvas to the window.
namespace GrrPort::ImGuiRelay {

/// Present thread, after ImGui::Render: copies the frame and answers ImGui's texture requests, as
/// its renderer backend.
void Capture(ImDrawData& draw_data);

/// Any thread: the RGBA8 pixels of a texture a layer decodes itself, width * height of them.
void KeepPixels(const ImGui::Texture* texture, const void* pixels, u32 width, u32 height);

/// Any thread: the layer's texture is gone.
void Forget(const ImGui::Texture* texture);

/// Main thread, for the ImGui backend: a mouse event of the window with the mouse in the
/// canvas's coordinates, in copy. Other events come back as they are.
const SDL_Event* ForImGui(const SDL_Event* event, SDL_Event& copy);

/// ImGui's frame, as it hides the idle cursor: when the mouse is over the window, puts it back
/// where it is there to show the change, and returns true.
bool WarpBack();

/// Render thread: the pipeline draws in window_pass's kind. hdr_white is 0 for an SDR window, else
/// the HDR window's paper white in units of 10000 nits.
bool Start(const Device& device, Memory& memory, vk::RenderPass window_pass, float hdr_white);

/// Render thread, with the GPU idle: the pipeline for another window_pass, as Start's.
bool Resize(vk::RenderPass window_pass, float hdr_white);

/// Render thread, before the frame's last rendering: uploads the textures the latest ImGui frame
/// samples, and its vertices. Frames up to completed are done on the GPU.
void Update(vk::CommandBuffer cmd, u64 frame, u64 completed);

/// Render thread, inside the frame's last rendering, over the picture.
void Record(vk::CommandBuffer cmd, vk::Extent2D extent);

} // namespace GrrPort::ImGuiRelay
