// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <string>
#include <utility>

#include "imgui/notifications_layer.h"

// GRRport shows why online play is off, and none of the news about friends.
namespace ImGui::ShadNetNotify {

enum class Kind {
    FriendRequest,
    FriendNew,
    FriendLost,
    Online,
    Info,
    Warning,
};

inline void Push(Kind kind, std::string text) {
    if (kind == Kind::Info || kind == Kind::Warning) {
        shadNotifications::QueueNotification(std::move(text), 6.0f,
                                             shadNotifications::position::TopRight);
    }
}

} // namespace ImGui::ShadNetNotify
