// SPDX-FileCopyrightText: Copyright 2025-2026 shadLauncher4 Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "port_state.h"

std::shared_ptr<PortState> PortState::s_instance = nullptr;
std::mutex PortState::s_mutex;

PortState::PortState() {}

PortState::~PortState() {}

std::shared_ptr<PortState> PortState::GetInstance() {
    std::lock_guard<std::mutex> lock(s_mutex);
    if (!s_instance)
        s_instance = std::make_shared<PortState>();
    return s_instance;
}

void PortState::SetInstance(std::shared_ptr<PortState> instance) {
    std::lock_guard<std::mutex> lock(s_mutex);
    s_instance = instance;
}

bool PortState::IsAutoPatchesLoadEnabled() const {
    return m_load_patches_auto;
}
