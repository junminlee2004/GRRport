// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <functional>

#include "video_core/grrport/device.h"

// The file that keeps the compiled pipelines between runs, and the threads that build pipelines
// at the start.
namespace GrrPort::Pipelines {

/// Makes the device's pipeline cache from its file. Each GPU and each set of extensions and
/// features the device was made with (info) keeps a file of its own.
void LoadCache(Device& d, const vk::DeviceCreateInfo& info);

/// Writes the cache's file when the cache has gained pipelines. No pipeline may be in the making.
void SaveCache(const Device& d);

/// Render thread: has another thread run build, which makes one pipeline. What build refers to
/// must last until Wait returns.
void Later(std::function<void()> build);

/// Render thread: returns once every build has run, and throws what one threw. Calls tick, if
/// any, several times a second with the builds that have run and all of them.
void Wait(const std::function<void(u32 made, u32 all)>& tick = {});

} // namespace GrrPort::Pipelines
