// SPDX-FileCopyrightText: Copyright 2025 shadPS4 Emulator Project
// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "imgui/imgui_layer.h"
#include "imgui/imgui_texture.h"

namespace shadNotifications {

enum class position {
    TopLeft,
    TopRight,
    BottomLeft,
    BottomRight,
};

struct NotificationInfo {
    std::string message;
    float timer;
    position pos;
    ImGui::RefCountedTexture icon;
};

class NotificationsUI final : public ImGui::Layer {
public:
    NotificationsUI(NotificationInfo info);
    ~NotificationsUI() override;

    void Draw() override;

private:
    NotificationInfo currentInfo;

    // notification animation
    const float animation_duration = 0.5f; // Animation duration
    float fade_opacity = 0.0f;             // Initial opacity (invisible)
    float elapsed_time = 0.0f;             // Animation time
};

/// Shows a message with GRRport's icon, or with the picture of pngData.
void QueueNotification(std::string message, float timer, position pos);
void QueueNotification(std::string message, float timer, position pos, std::vector<u8> pngData);

}; // namespace shadNotifications
