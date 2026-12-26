// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>
#include "common/types.h"
#include "graphics/grrport/grr/scene.h"
#include "graphics/grrport/grr/scene_ring.h"
#include "graphics/grrport/memory.h"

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

/// How a blend draws at half the scene's size (half_target.glsl), its colour multiplied by its
/// alpha: added to the scene or taken from it, and how much of its alpha it takes away from the
/// scene's colour and from the alpha that the ink contours come from.
struct HalfBlend {
    vk::BlendOp colour;
    float scene_share;
    float ink_share;
};

/// The blend state of both targets, alike as without the independentBlend feature.
vk::PipelineColorBlendAttachmentState HalfAttachment(const HalfBlend& blend);

/// The fragment stage's constants, which point into blend.
vk::SpecializationInfo HalfConstants(const HalfBlend& blend);

/// Render thread: the set and the pipelines, which draw in overlay_pass's kind, or at half the
/// scene's size in half_pass's; ring holds the scene ring's slots.
bool Create(const Device& device, vk::RenderPass overlay_pass, vk::RenderPass half_pass);

/// Render thread: points the particles' set at ring.
void Rebind(vk::Buffer ring);

/// Render thread: points the distortion particles at the scene's half-size copy.
void BindCopy(vk::ImageView copy);

/// Render thread, inside the pass over the scene with its viewport set: the packet's particles
/// of program (Scene::ParticlePlain for both of JfParticle's plain programs, or a distortion
/// list); half: into the target of the effects at half the scene's size (Thread::ToHalf). Leaves
/// its own pipeline and sets bound.
void Record(vk::CommandBuffer cmd, const SceneRing::Packet& packet, u32 program, bool half = false);

/// Whether the packet has plain particles and all of them can draw into that target.
bool FitHalf(const SceneRing::Packet& packet);

} // namespace GrrPort::Grr::Particles
