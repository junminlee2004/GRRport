// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include "common/logging/log.h"
#include "video_core/grrport/overlays.h"

namespace GrrPort {

void LogOverlays() {
#ifdef _WIN32
    LOG_INFO(Render_Vulkan, "GRRport: RTSS hooks in the process: {}",
             GetModuleHandleW(L"RTSSHooks64.dll") != nullptr);
#else
    void* const mangohud = dlopen("libMangoHud.so", RTLD_NOW | RTLD_NOLOAD);
    LOG_INFO(Render_Vulkan, "GRRport: MangoHud in the process: {}", mangohud != nullptr);
    if (mangohud != nullptr) {
        dlclose(mangohud);
    }
#endif
}

} // namespace GrrPort
