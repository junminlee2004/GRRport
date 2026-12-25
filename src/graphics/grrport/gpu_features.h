// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "graphics/grrport/settings.h"
#include "graphics/renderer_vulkan/vk_common.h"

namespace GrrPort {

/// Which of the upscalers, frame generations and low latency modes a GPU runs.
struct GpuFeatures {
    bool fsr3 = false;
    bool fsr4 = false;
    bool dlss = false;
    bool xess = false;
    bool fsr314 = false;
    bool fsr316 = false;
    bool reflex = false;
    bool anti_lag = false;

    /// Off, SGSR 2 and FSR 1 run on every GPU the renderer takes.
    bool Runs(Settings::Upscaler upscaler) const;
    bool Runs(Settings::FrameGeneration generation) const;
    bool Runs(Settings::LowLatency mode) const;
};

/// What gpu runs, and what of it this build and the user folder's files have.
GpuFeatures FeaturesOf(vk::PhysicalDevice gpu, const vk::detail::DispatchLoaderDynamic& dispatch);

/// Whether gpu runs the low latency mode.
bool RunsLowLatency(vk::PhysicalDevice gpu, const vk::detail::DispatchLoaderDynamic& dispatch,
                    Settings::LowLatency mode);

/// Mesa's layer, which gives drivers without AMD Anti-Lag 2 the extension, or null when the PC
/// lacks it. The loader leaves it out unless an instance asks for it.
const char* AntiLagLayer(const vk::detail::DispatchLoaderDynamic& dispatch);

/// Any thread: the features of the GPU the renderer picks (the first discrete one, else the first),
/// looked up once with an instance of its own.
const GpuFeatures& DetectedGpu();

} // namespace GrrPort
