// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>
#include "common/types.h"
#include "video_core/grrport/grr/scene.h"
#include "video_core/grrport/memory.h"

namespace Xbyak {
class CodeGenerator;
}

// The game's particles (JfParticle, FUN_006a6570 inside the 3D frame, after the transparents):
// each emitter's quads as the device wrapper draws them, captured with their vertices and
// constants, and drawn over the scene with the renderer's port of JfParticle's programs.
namespace GrrPort::Grr::Particles {

/// When the executable loads: observes the particle pass and the device wrapper's indexed draws.
bool Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity);

/// Game's render thread, as the 3D frame is captured: the particle pass's draws go into slot,
/// with header, until the next call (null: left out).
void Begin(u8* slot, Scene::Header* header);

/// Render thread: the set and the pipelines, which draw in overlay_pass's kind; ring holds the
/// scene ring's slots.
bool Create(const Device& device, vk::RenderPass overlay_pass);

/// Render thread: points the particles' set at ring.
void Rebind(vk::Buffer ring);

/// Render thread: points the distortion particles at the scene's half-size copy.
void BindCopy(vk::ImageView copy);

/// Render thread, inside the pass over the scene with its viewport set: the packet's particles
/// of program (Scene::ParticlePlain for both of JfParticle's plain programs, or a distortion
/// list), at offset in the ring. Leaves its own pipeline and sets bound.
void Record(vk::CommandBuffer cmd, const Scene::Header& header, const u8* slot, u64 offset,
            u32 program);

} // namespace GrrPort::Grr::Particles
