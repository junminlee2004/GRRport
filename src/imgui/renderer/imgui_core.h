// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <imgui.h>

#include "common/types.h"

union SDL_Event;

namespace Frontend {
class WindowSDL;
}

namespace ImGui::Core {

void Initialize(const Frontend::WindowSDL& window);

void Shutdown();

/// The window thread's events: queues the event for ImGui's next frame and says whether ImGui
/// takes it, by what ImGui wanted at the end of its last frame.
bool ProcessEvent(SDL_Event* event);

/// While captured, the game reads a neutral pad. Each call needs its release.
void AcquireGamepadInputCapture();
void ReleaseGamepadInputCapture();
bool IsGamepadInputCaptured();
/// Whether a key or a pad button is held; the mouse, the sticks and the pad's directions, which the
/// left stick presses too, do not count. What captured the pad releases it once none is, so the
/// game never reads the press that closed a window.
bool IsKeyHeld();

ImGuiID NewFrame();

/// Ends ImGui's frame and hands its draw lists and texture requests to GRRport's renderer.
void Render();

bool MustKeepDrawing(); // Force a redraw

} // namespace ImGui::Core
