// SPDX-FileCopyrightText: Copyright 2025-2026 shadPS4 Emulator Project
// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include "layer.h"

#include <algorithm>
#include <array>
#include <atomic>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_mouse.h>
#include <imgui.h>

#include "SDL3/SDL_log.h"
#include "common/singleton.h"
#include "common/types.h"
#include "core/debug_state.h"
#include "core/language/language.h"
#include "core/port_settings.h"
#include "core/port_state.h"
#include "imgui/imgui_std.h"
#include "imgui/renderer/imgui_core.h"
#include "imgui_internal.h"

#include "graphics/grrport/frame_stats.h"

using namespace ImGui;
using namespace ::Core::Devtools;
using L = ::Core::Devtools::Layer;

// The main thread turns the counter on and off, and the present thread draws it.
static std::atomic<bool> show_simple_fps{false};
// The F10 counter's font: small, medium or large, the scales of FpsScales.
static std::atomic<u32> fps_size{0};
static constexpr std::array<float, 3> FpsScales{1.0f, 1.5f, 2.0f};
static std::atomic<bool> visibility_toggled{false};
static bool fps_pinned = false;
static bool show_quit_window = false;
// The pad is held from the game while the quit window is open.
static bool quit_window_has_pad = false;

static bool show_volume = false;
static float volume_start_time;

void L::DrawSimple() {
    GrrPort::FrameStats::Draw();
}

void L::SetupSettings() {
    show_simple_fps = PortSettings.IsShowFpsCounter();
    visibility_toggled = show_simple_fps.load();
}

bool L::ShouldKeepDrawing() {
    return false;
}

void L::Draw() {
    PushID("DevtoolsLayer");

    if (DebugState.IsGuestThreadsPaused()) {
        ImVec2 pos = ImVec2(10, 10);
        ImU32 color = IM_COL32(255, 255, 255, 255);
        ImGui::GetForegroundDrawList()->AddText(pos, color, "Game Paused");
    }

    if (show_simple_fps) {
        // GRRport: a hidden cursor (idle, or held for the camera) must not drag the overlay unseen.
        SDL_Window* mouse_window = SDL_GetMouseFocus();
        const bool cursor_hidden =
            !SDL_CursorVisible() ||
            (mouse_window != nullptr && SDL_GetWindowRelativeMouseMode(mouse_window));
        if (Begin("Video Info", nullptr,
                  ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoDecoration |
                      ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDocking |
                      ImGuiWindowFlags_NoBackground |
                      (cursor_hidden ? ImGuiWindowFlags_NoMove : ImGuiWindowFlags_None))) {
            if (visibility_toggled) {
                fps_pinned = true;
                visibility_toggled = false;
            }
            SetWindowFontScale(FpsScales[fps_size]);
            if (GetCurrentContext()->MovingWindow == GetCurrentWindowRead() &&
                IsMouseDragging(ImGuiMouseButton_Left)) {
                fps_pinned = false;
            }
            if (fps_pinned) {
                SetWindowPos({GetIO().DisplaySize.x - GetCurrentWindowRead()->SizeFull.x, 0.0f});
            }
            KeepWindowInside();
            DrawSimple();
        }
        End();
    }

    if (show_quit_window && !quit_window_has_pad) {
        ImGui::Core::AcquireGamepadInputCapture();
        quit_window_has_pad = true;
    } else if (!show_quit_window && quit_window_has_pad && !ImGui::Core::IsKeyHeld()) {
        ImGui::Core::ReleaseGamepadInputCapture();
        quit_window_has_pad = false;
    }
    if (show_quit_window) {
        ImVec2 center = ImGui::GetMainViewport()->GetCenter();
        ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));

        if (Begin("Quit Notification", nullptr,
                  ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoDecoration |
                      ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDocking)) {
            SetWindowFontScale(1.5f);
            Overlay::TextCentered(
                GrrPort::Language::Text("Are you sure you want to quit to desktop?"));
            NewLine();
            Text("%s: Escape, Circle / B", GrrPort::Language::Text("Cancel").c_str());
            Text("%s: Enter, Cross / A", GrrPort::Language::Text("Quit").c_str());

            if (IsKeyPressed(ImGuiKey_Escape, false) ||
                (IsKeyPressed(ImGuiKey_GamepadFaceRight, false))) {
                show_quit_window = false;
            }

            if (IsKeyPressed(ImGuiKey_Enter, false) ||
                (IsKeyPressed(ImGuiKey_GamepadFaceDown, false))) {
                SDL_Event event;
                SDL_memset(&event, 0, sizeof(event));
                event.type = SDL_EVENT_QUIT;
                SDL_PushEvent(&event);
            }
        }
        End();
    }

    if (show_volume) {
        float current_time = ImGui::GetTime();

        // Show volume for 3 seconds
        if (current_time - volume_start_time >= 3.0) {
            show_volume = false;
        } else {
            SetNextWindowPos(ImVec2(ImGui::GetMainViewport()->WorkPos.x +
                                        ImGui::GetMainViewport()->WorkSize.x - 10,
                                    ImGui::GetMainViewport()->WorkPos.y + 10),
                             ImGuiCond_Always, ImVec2(1.0f, 0.0f));

            if (ImGui::Begin("Volume Window", &show_volume,
                             ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoDecoration |
                                 ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDocking)) {
                Text("Volume: %d", PortSettings.GetVolumeSlider());
            }
            End();
        }
    }

    PopID();
}

namespace Overlay {

void TextCentered(const std::string& text) {
    float window_width = GetContentRegionAvail().x;
    float text_width = CalcTextSize(text.c_str()).x;
    float text_indentation = (window_width - text_width) * 0.5f;

    SetCursorPosX(text_indentation);
    Text("%s", text.c_str());
}

// Off, then the counter in small, medium and large font, then off again.
void ToggleSimpleFps() {
    if (!show_simple_fps) {
        show_simple_fps = true;
        fps_size = 0;
    } else if (fps_size + 1 < FpsScales.size()) {
        fps_size++;
    } else {
        show_simple_fps = false;
    }
    visibility_toggled = true;
}

void ToggleQuitWindow() {
    show_quit_window = !show_quit_window;
}

void ShowVolume() {
    volume_start_time = ImGui::GetTime();
    show_volume = true;
}

} // namespace Overlay
