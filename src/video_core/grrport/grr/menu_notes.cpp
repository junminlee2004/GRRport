// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstring>
#include <fstream>
#include <string>
#include <string_view>

#include <SDL3/SDL_events.h>
#include <imgui.h>

#include "common/elf_info.h"
#include "common/logging/log.h"
#include "core/emulator_settings.h"
#include "core/language/language.h"
#include "imgui/renderer/imgui_core.h"
#include "input/game_functions.h"
#include "input/input_handler.h"
#include "video_core/grrport/grr/menu_notes.h"
#include "video_core/grrport/hooks.h"

namespace GrrPort::Grr::MenuNotes {

namespace {

// void FUN_00581760(): each frame, opens the pause menu and the map on the pad's buttons.
constexpr Hooks::Entry OpenMenus{0x581760, 6, Hooks::FramePrologue};

// The six slots of the open comics, which the menus are too: a comic, and the hash of its name.
constexpr u64 Slots = 0x22d9d18;
constexpr u64 SlotCount = 6;
constexpr u64 SlotSize = 0xa0;
constexpr u64 SlotName = 0x18;
constexpr u64 SlotState = 0x34;
// A comic that runs, one that has ended, and then one that stays until its script closes it: the
// title's script does that when the game it started is loaded.
constexpr s32 StateRuns = 0;
constexpr s32 StateEnded = 1;
constexpr s32 StateHeld = 4;
// What a slot without a comic points at, or null.
constexpr u64 NoComic = 0x22da2f4;
// The last argument of the scripts' ComicDemo:setUserInteract: whether the menu takes buttons.
constexpr u64 ComicTakesInput = 0x207;

// FUN_0040f490 gets the buttons and sticks of the pad from its vtable + 0x28; the buttons pressed
// in this frame are there at + 4.
constexpr u64 Pad = 0x22a72c8;
constexpr u64 PadState = 0x28;
constexpr u64 StatePressed = 0x4;
constexpr u32 TouchPadButton = 0x100000;

// Canvas pixels.
constexpr float Margin = 24.0f;

using OpenMenusFunction = void PS4_SYSV_ABI (*)();
using PadStateFunction = u64 PS4_SYSV_ABI (*)(u64 pad, u32 user);

VAddr g_base = 0;
OpenMenusFunction g_open_menus = nullptr;
// The key bound to the touch pad's button, or empty.
std::string g_key;

template <typename T>
T Load(u64 address) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
    return value;
}

// FUN_005eb730(name), the game's hash of a name.
constexpr u32 Hash(std::string_view name) {
    u32 hash = 0x811c9dc5;
    for (const char character : name) {
        hash = (hash ^ static_cast<u8>(character)) * 0x1000193;
    }
    return hash;
}

enum class Note : u32 {
    None,
    Exit,
    Tip,
};

Note DueNote() {
    const VAddr data = g_base - Hooks::CodeBase;
    for (u64 i = 0; i < SlotCount; i++) {
        const u64 slot = data + Slots + i * SlotSize;
        const u32 name = Load<u32>(slot + SlotName);
        const u64 comic = Load<u64>(slot);
        const s32 state = Load<s32>(slot + SlotState);
        if ((name != Hash("pause") && name != Hash("title")) || comic == 0 ||
            comic == data + NoComic) {
            continue;
        }
        if (state == StateRuns && Load<u8>(comic + ComicTakesInput) != 0) {
            return Note::Exit;
        }
        if (name == Hash("title") && (state == StateEnded || state == StateHeld)) {
            return Note::Tip;
        }
    }
    return Note::None;
}

std::atomic<Note> g_note{Note::None};

bool TouchPadPressed() {
    const u64 pad = Load<u64>(g_base + Pad - Hooks::CodeBase);
    if (pad == 0) {
        return false;
    }
    const auto state = reinterpret_cast<PadStateFunction>(Load<u64>(Load<u64>(pad) + PadState));
    return (Load<u32>(state(pad, 0) + StatePressed) & TouchPadButton) != 0;
}

void PS4_SYSV_ABI OnOpenMenus() {
    g_open_menus();
    const Note note = DueNote();
    g_note.store(note, std::memory_order_relaxed);
    if (note == Note::Exit && TouchPadPressed()) {
        SDL_Event event{.type = SDL_EVENT_QUIT_DIALOG};
        SDL_PushEvent(&event);
    }
}

// shortcut: read once, so a key changed while the game runs shows here from the next start.
std::string TouchPadKey() {
    const std::string game = EmulatorSettings.IsUseUnifiedInputConfig()
                                 ? "default"
                                 : std::string(Common::ElfInfo::Instance().GameSerial());
    std::ifstream file(Input::GetInputConfigFile(game));
    for (std::string line; std::getline(file, line);) {
        line.erase(line.begin() + std::min(line.find('#'), line.size()), line.end());
        std::erase_if(line, [](unsigned char c) { return std::isspace(c) != 0; });
        const size_t equals = line.find('=');
        if (equals == std::string::npos) {
            continue;
        }
        const auto* const function =
            Input::GameFunctions::Find(std::string_view(line).substr(0, equals));
        std::string key = line.substr(equals + 1);
        if (function != nullptr && function->output == "touchpad_center" && key != "unmapped") {
            std::ranges::transform(key, key.begin(), [](unsigned char c) {
                return static_cast<char>(std::toupper(c));
            });
            return key;
        }
    }
    return {};
}

// A small window whose anchor, 0 to 1 of its size, is at the same place of the picture's inside.
bool BeginNote(ImVec2 anchor) {
    const ImGuiViewport* const viewport = ImGui::GetMainViewport();
    const ImVec2 position(
        viewport->WorkPos.x + Margin + (viewport->WorkSize.x - 2.0f * Margin) * anchor.x,
        viewport->WorkPos.y + Margin + (viewport->WorkSize.y - 2.0f * Margin) * anchor.y);
    ImGui::SetNextWindowPos(position, ImGuiCond_Always, anchor);
    ImGui::SetNextWindowBgAlpha(0.6f);
    return ImGui::Begin("##MenuNote", nullptr,
                        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                            ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoFocusOnAppearing |
                            ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking);
}

} // namespace

void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    g_base = module_base;
    g_key = TouchPadKey();
    const void* original = nullptr;
    if (Hooks::Replace(module_base, OpenMenus, c, capacity,
                       reinterpret_cast<const void*>(&OnOpenMenus),
                       &original) != Hooks::Result::Hooked) {
        LOG_ERROR(Render_Vulkan, "GRRport: the menus' opening is not the expected code");
        return;
    }
    g_open_menus = reinterpret_cast<OpenMenusFunction>(const_cast<void*>(original));
}

void Draw() {
    const Note note = g_note.load(std::memory_order_relaxed);
    // A window that holds the pad, such as the one the exit note opens, hides the notes.
    if (note == Note::None || ImGui::Core::IsGamepadInputCaptured()) {
        return;
    }
    if (BeginNote(note == Note::Exit ? ImVec2(1.0f, 0.0f) : ImVec2(0.5f, 1.0f))) {
        if (note == Note::Exit) {
            ImGui::TextUnformatted(Language::Text("Exit to Desktop").c_str());
            std::string button = Language::Text("Tap the touch pad");
            if (!g_key.empty()) {
                button += " / " + g_key;
            }
            ImGui::TextDisabled("%s", button.c_str());
        } else {
            const std::array labels{Language::Text("Render Resolution"), Language::Text("Display")};
            ImGui::TextUnformatted(
                Language::Text("TIP: if the display looks blurry, set {0} on the launcher's {1} "
                               "tab to match your monitor",
                               labels)
                    .c_str());
        }
    }
    ImGui::End();
}

} // namespace GrrPort::Grr::MenuNotes
