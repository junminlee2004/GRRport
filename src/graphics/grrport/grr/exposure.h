// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/types.h"
#include "graphics/grrport/memory.h"

// The game's auto exposure measure (FUN_006734a0), whose result the game reads back from the GPU
// at each frame's start: measured from the bloom's quarter target and written into the game's
// memory once the frame is done.
namespace GrrPort::Grr::Exposure {

/// Render thread: the pipeline and a result for each of slots frames in flight.
bool Create(const Device& device, Memory& memory, u32 slots);

/// Render thread, with the GPU idle: the bloom's quarter target (shader-read layout) it reads.
void SetSource(vk::ImageView view);

/// Render thread, outside a render pass, once the bloom's quarter target holds the frame's down
/// sample and before anything writes it again: the measure into slot's result, which Complete
/// writes to target in the game's memory (0: nowhere). frame: the ring's number of the frame,
/// drawn with exposure.
void Record(vk::CommandBuffer cmd, u32 slot, u64 target, u64 frame, float exposure);

/// Render thread, in place of Record for a black frame, once slot's last frame is done and
/// Complete took its measure.
void Black(u32 slot, u64 target, u64 frame, float exposure);

/// Render thread, once slot's frame is done.
void Complete(u32 slot);

/// A frame's mean and max luma.
struct Measure {
    u64 frame = 0;
    float mean = 0.0f;
    float max = 0.0f;
};

/// The measure of frame, or of the last one before it that has one.
Measure At(u64 frame);

} // namespace GrrPort::Grr::Exposure
