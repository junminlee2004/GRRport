// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstdint>
#include <SDL3/SDL_events.h>
#include <imgui.h>

#include "common/path_util.h"
#include "core/debug_state.h"
#include "core/devtools/layer.h"
#include "core/emulator_settings.h"
#include "font_data.h"
#include "font_stack.h"
#include "imgui/imgui_layer.h"
#include "imgui_core.h"
#include "imgui_impl_sdl3.h"
#include "imgui_internal.h"
#include "sdl_window.h"
#include "texture_manager.h"

#include "graphics/grrport/imgui_relay.h"

// The font atlas grows to this size at most, which every GPU the renderer runs on can make.
constexpr int AtlasMaxSize = 8192;
// ImGui lays its windows out on a canvas of this size, which the renderer scales to fit the
// window and centres.
constexpr ImVec2 CanvasSize{1280.0f, 720.0f};

static std::vector<ImGui::Layer*> layers;

// Update layers before rendering to allow layer changes to be applied during rendering.
// Using deque to keep the order of changes in case a Layer is removed then added again between
// frames.
static std::deque<std::pair<bool, ImGui::Layer*>> change_layers{};
static std::mutex change_layers_mutex{};

static ImGuiID dock_id;
static std::atomic<std::uint32_t> force_gamepad_input_capture_count{0};

namespace ImGui {

namespace Core {

// ImGui's dark style with greys and white for its blue, amber and yellow.
static void StyleColorsBlackAndWhite() {
    StyleColorsDark();
    auto& colors = GetStyle().Colors;
    for (ImVec4& color : colors) {
        const auto [low, high] = std::minmax({color.x, color.y, color.z});
        // White text stands on the coloured ones, so their greys are dark.
        const float grey = high - low > 0.1f ? high * 0.4f : high;
        color = {grey, grey, grey, color.w};
    }
    for (const ImGuiCol mark :
         {ImGuiCol_CheckMark, ImGuiCol_SliderGrab, ImGuiCol_SliderGrabActive,
          ImGuiCol_SeparatorHovered, ImGuiCol_SeparatorActive, ImGuiCol_TabSelectedOverline,
          ImGuiCol_TextLink, ImGuiCol_DragDropTarget, ImGuiCol_NavCursor}) {
        colors[mark] = {1.0f, 1.0f, 1.0f, colors[mark].w};
    }
    // Without a hue, these need greys of their own to stand out.
    colors[ImGuiCol_TextDisabled] = {0.7f, 0.7f, 0.7f, 1.0f};
    colors[ImGuiCol_ButtonActive] = {0.3f, 0.3f, 0.3f, 1.0f};
    colors[ImGuiCol_Header].w = 0.6f;
    colors[ImGuiCol_PlotHistogram] = {0.46f, 0.46f, 0.46f, 1.0f};
    // Outlines every box and button: an empty checkbox is hard to see in grey on black.
    GetStyle().FrameBorderSize = 1.0f;
}

void AcquireGamepadInputCapture() {
    force_gamepad_input_capture_count.fetch_add(1, std::memory_order_relaxed);
}

void ReleaseGamepadInputCapture() {
    force_gamepad_input_capture_count.fetch_sub(1, std::memory_order_relaxed);
}

bool IsGamepadInputCaptured() {
    return force_gamepad_input_capture_count.load(std::memory_order_relaxed) > 0;
}

bool IsKeyHeld() {
    for (int key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_GamepadLStickLeft; ++key) {
        const bool direction = key >= ImGuiKey_GamepadDpadLeft && key <= ImGuiKey_GamepadDpadDown;
        if (!direction && IsKeyDown(static_cast<ImGuiKey>(key))) {
            return true;
        }
    }
    return false;
}

void Initialize(const Frontend::WindowSDL& window) {

    const auto config_path = GetUserPath(Common::FS::PathType::UserDir) / "imgui.ini";
    const auto log_path = GetUserPath(Common::FS::PathType::LogDir) / "imgui_log.txt";

    CreateContext();
    ImGuiIO& io = GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    // Escape and Circle go back; without this they would also take the selection away.
    io.ConfigNavEscapeClearFocusItem = false;
    io.DisplaySize = CanvasSize;
    PushStyleVar(ImGuiStyleVar_WindowRounding, 6.0f); // Makes the window edges rounded

    auto path = config_path.u8string();
    char* config_file_buf = new char[path.size() + 1]();
    std::memcpy(config_file_buf, path.c_str(), path.size());
    io.IniFilename = config_file_buf;

    path = log_path.u8string();
    char* log_file_buf = new char[path.size() + 1]();
    std::memcpy(log_file_buf, path.c_str(), path.size());
    io.LogFilename = log_file_buf;

    ImFontConfig font_cfg{};
    font_cfg.OversampleH = 2;
    font_cfg.OversampleV = 1;
    io.Fonts->Flags |= ImFontAtlasFlags_NoPowerOfTwoHeight;
    const int console_language = EmulatorSettings.GetConsoleLanguage();
    io.FontDefault = FontStack::AddPrimaryUiFont(io.Fonts, 32.0f, console_language, font_cfg, true);

    io.Fonts->AddFontFromMemoryCompressedTTF(imgui_font_proggyvector_regular_compressed_data,
                                             imgui_font_proggyvector_regular_compressed_size,
                                             32.0f);

    io.Fonts->TexMaxWidth = AtlasMaxSize;
    io.Fonts->TexMaxHeight = AtlasMaxSize;

    io.FontGlobalScale = 0.5f;

    StyleColorsBlackAndWhite();

    ::Core::Devtools::Layer::SetupSettings();
    Sdl::Init(window.GetSDLWindow());

    // GRRport's renderer draws the frames: it takes vertex offsets and ImGui's texture requests.
    io.BackendRendererName = "GRRport";
    io.BackendFlags |=
        ImGuiBackendFlags_RendererHasVtxOffset | ImGuiBackendFlags_RendererHasTextures;

    TextureManager::StartWorker();

    char label[32];
    ImFormatString(label, IM_ARRAYSIZE(label), "WindowOverViewport_%08X", GetMainViewport()->ID);
    dock_id = ImHashStr(label);

    std::at_quick_exit([] { SaveIniSettingsToDisk(GetIO().IniFilename); });
}

void Shutdown() {
    TextureManager::StopWorker();

    ImGuiIO& io = GetIO();
    const auto ini_filename = (void*)io.IniFilename;
    const auto log_filename = (void*)io.LogFilename;

    // ImGui's own textures end with the backend that took their requests.
    for (ImTextureData* texture : GetPlatformIO().Textures) {
        if (texture->RefCount == 1) {
            texture->SetTexID(ImTextureID_Invalid);
            texture->SetStatus(ImTextureStatus_Destroyed);
        }
    }
    io.BackendRendererName = nullptr;
    io.BackendFlags &=
        ~(ImGuiBackendFlags_RendererHasVtxOffset | ImGuiBackendFlags_RendererHasTextures);
    Sdl::Shutdown();
    DestroyContext();

    delete[] (char*)ini_filename;
    delete[] (char*)log_filename;
}

bool ProcessEvent(SDL_Event* event) {
    SDL_Event relayed;
    Sdl::ProcessEvent(GrrPort::ImGuiRelay::ForImGui(event, relayed));
    switch (event->type) {
    // Don't block release/up events
    case SDL_EVENT_MOUSE_MOTION:
    case SDL_EVENT_MOUSE_WHEEL:
    case SDL_EVENT_MOUSE_BUTTON_DOWN: {
        const auto& io = GetIO();
        return io.WantCaptureMouse && io.Ctx->NavWindow != nullptr &&
               (io.Ctx->NavWindow->Flags & ImGuiWindowFlags_NoNav) == 0;
    }
    case SDL_EVENT_TEXT_INPUT:
    case SDL_EVENT_KEY_DOWN: {
        if (IsGamepadInputCaptured()) {
            // Keep keyboard events flowing through the regular input-binding path while IME/OSK
            // captures gamepad input, so keyboard equivalents of pad buttons still update the
            // virtual controller state.
            return false;
        }
        const auto& io = GetIO();
        return io.WantCaptureKeyboard && io.Ctx->NavWindow != nullptr &&
               io.Ctx->NavWindow->ID != dock_id;
    }
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
    case SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN:
    case SDL_EVENT_GAMEPAD_TOUCHPAD_UP:
    case SDL_EVENT_GAMEPAD_TOUCHPAD_MOTION:
    case SDL_EVENT_GAMEPAD_SENSOR_UPDATE: {
        if (IsGamepadInputCaptured()) {
            // Let controller events continue to input bindings so OSK shortcuts and virtual
            // controller state keep updating; game-side pad reads are blocked in libScePad.
            return false;
        }
        const auto& io = GetIO();
        return io.NavActive && io.Ctx->NavWindow != nullptr && io.Ctx->NavWindow->ID != dock_id;
    }
    default:
        return false;
    }
}

ImGuiID NewFrame() {
    {
        std::scoped_lock lock{change_layers_mutex};
        while (!change_layers.empty()) {
            const auto [to_be_added, layer] = change_layers.front();
            if (to_be_added) {
                layers.push_back(layer);
            } else {
                const auto [begin, end] = std::ranges::remove(layers, layer);
                layers.erase(begin, end);
            }
            change_layers.pop_front();
        }
    }

    Sdl::NewFrame();
    ImGui::NewFrame();
    SetKeyOwner(ImGuiKey_GamepadFaceUp, ImHashStr("grrport/pad"));

    ImGuiWindowFlags flags =
        ImGuiDockNodeFlags_PassthruCentralNode | ImGuiDockNodeFlags_AutoHideTabBar;
    if (!DebugState.IsShowingDebugMenuBar()) {
        flags |= ImGuiDockNodeFlags_NoTabBar;
    }
    ImGuiID dockId = DockSpaceOverViewport(0, GetMainViewport(), flags);

    for (auto* layer : layers) {
        layer->Draw();
    }

    return dockId;
}

void Render() {
    ImGui::Render();
    TextureManager::Submit();
    GrrPort::ImGuiRelay::Capture(*GetDrawData());
}

bool MustKeepDrawing() {
    return std::ranges::any_of(layers, [](Layer* layer) { return layer->ShouldKeepDrawing(); }) ||
           change_layers.size() > 1;
}

} // namespace Core

void Layer::AddLayer(Layer* layer) {
    std::scoped_lock lock{change_layers_mutex};
    change_layers.emplace_back(true, layer);
}

void Layer::RemoveLayer(Layer* layer) {
    std::scoped_lock lock{change_layers_mutex};
    change_layers.emplace_back(false, layer);
}

} // namespace ImGui
