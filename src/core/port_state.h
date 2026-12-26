// SPDX-FileCopyrightText: Copyright 2025-2026 shadLauncher4 Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <memory>
#include <mutex>

class PortState {
public:
    PortState();
    ~PortState();

    static std::shared_ptr<PortState> GetInstance();
    static void SetInstance(std::shared_ptr<PortState> instance);

    bool IsAutoPatchesLoadEnabled() const;

private:
    static std::shared_ptr<PortState> s_instance;
    static std::mutex s_mutex;

    bool m_load_patches_auto = true;
};
