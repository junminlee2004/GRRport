// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "core/libraries/ngs2/ngs2_impl.h"

#include <atomic>
#include <mutex>
#include <vector>
#include "common/types.h"

namespace Core::Loader {
class SymbolsResolver;
}

namespace Libraries::Ngs2 {

enum class OrbisNgs2HandleType : u32 {
    Invalid = 0,
    System = 1,
    Rack = 2,
    Voice = 3,
    VoiceControl = 6
};

struct OrbisNgs2BufferAllocator {
    OrbisNgs2BufferAllocHandler allocHandler;
    OrbisNgs2BufferFreeHandler freeHandler;
    uintptr_t userData;
};

struct OrbisNgs2RenderBufferInfo {
    void* buffer;
    size_t bufferSize;
    u32 waveformType;
    u32 numChannels;
};

struct OrbisNgs2RackOption {
    size_t size;
    char name[ORBIS_NGS2_RACK_NAME_LENGTH];

    u32 flags;
    u32 maxGrainSamples;
    u32 maxVoices;
    u32 maxInputDelayBlocks;
    u32 maxMatrices;
    u32 maxPorts;
    u32 aReserved[20];
};

struct OrbisNgs2VoiceParamHeader {
    u16 size;
    s16 next;
    u32 id;
};

struct OrbisNgs2VoiceState {
    u32 stateFlags;
};

void RegisterLib(Core::Loader::SymbolsResolver* sym);

} // namespace Libraries::Ngs2
