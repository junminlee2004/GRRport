// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <chrono>
#include <string>
#include <vector>

#include "graphics/grrport/device.h"

// With low latency on, the game's main thread waits for the vblank before it reads the pad, instead
// of its draw thread before it flips, and each vblank flips every flip waiting. Reflex and Anti-Lag
// 2 add their drivers' sleep, Universal the time the last frames still waited for the draw thread.
// The setting is read when the renderer starts.
namespace GrrPort::Grr::LowLatency {

/// A frame of the game: its number, or 0 for none, and when it took its input.
struct Frame {
    u64 number = 0;
    std::chrono::steady_clock::time_point input{};
};

/// Before the device is made: adds what the chosen mode needs to it, if the GPU has the mode.
void ExtendDevice(const Device& device, std::vector<const char*>& extensions,
                  vk::PhysicalDeviceFeatures2& features,
                  vk::PhysicalDeviceVulkan12Features& features12);

/// Render thread, once the device is made: turns the mode on.
void Start(const Device& device);

/// Any thread: whether a mode is on.
bool On();

/// Any thread: whether the game's frames keep step with the ones the GPU draws.
bool TakesTurns();

/// Render thread, before and after it takes a scene, or waits for one.
void BeforeTake();
void AfterTake();

/// Present thread, after a vblank took its flips: the frame waiting for it starts.
void OnFlipVblank();

/// The game's main thread, before it reads the pad.
void BeforeInput();

/// Any game thread, before and after it waits on semaphore. The main thread waits for its draw
/// thread on one of them.
void BeforeWait(u32 semaphore);
void AfterWait(u32 semaphore);

/// Draw thread, before it publishes frame, which has a 3D scene or only 2D.
void Publishes(u64 frame, bool scene);

/// Render thread: the game's frame whose scene was published as frame.
Frame FrameOf(u64 frame);

/// Render thread: whether swapchains are made for Reflex.
bool ReflexSwapchain();

/// Render thread, after a swapchain is made, and before it is destroyed.
void SwapchainMade(vk::SwapchainKHR swapchain);
void SwapchainGone();

/// The id that Reflex knows the frame's submit and first present by, or 0.
u64 PresentId(const Frame& frame);

/// Render thread, after the submit of frame, and around its first present, which the thread of the
/// paced presents makes for the frames handed to it.
void Submitted(const Frame& frame);
void BeforePresent(const Frame& frame);
void AfterPresent(const Frame& frame);

/// Render thread: the mode and the frames' waits since the last report.
std::string Report();

} // namespace GrrPort::Grr::LowLatency
