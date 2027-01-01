// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <boost/container/small_vector.hpp>
#include "common/logging/log.h"
#include "core/libraries/error_codes.h"
#include "core/libraries/libs.h"
#include "core/libraries/ngs2/ngs2.h"
#include "core/libraries/ngs2/ngs2_error.h"
#include "core/libraries/ngs2/ngs2_impl.h"
#include "core/libraries/ngs2/ngs2_mixer.h"
#include "core/recompiled/recompiled.h"

namespace Libraries::Ngs2 {

// Ngs2

s32 PS4_SYSV_ABI sceNgs2RackCreate(OrbisNgs2Handle systemHandle, u32 rackId,
                                   const OrbisNgs2RackOption* option,
                                   const OrbisNgs2ContextBufferInfo* bufferInfo,
                                   OrbisNgs2Handle* outHandle) {
    LOG_INFO(Lib_Ngs2, "rackId = {:#x}", rackId);
    if (!bufferInfo) {
        LOG_ERROR(Lib_Ngs2, "Invalid rack buffer info {}", (void*)bufferInfo);
        return ORBIS_NGS2_ERROR_INVALID_BUFFER_INFO;
    }
    if (!outHandle) {
        LOG_ERROR(Lib_Ngs2, "Invalid rack handle address {}", (void*)outHandle);
        return ORBIS_NGS2_ERROR_INVALID_OUT_ADDRESS;
    }
    return RackSetup(systemHandle, rackId, option, bufferInfo, nullptr, outHandle);
}

s32 PS4_SYSV_ABI sceNgs2RackCreateWithAllocator(OrbisNgs2Handle systemHandle, u32 rackId,
                                                const OrbisNgs2RackOption* option,
                                                const OrbisNgs2BufferAllocator* allocator,
                                                OrbisNgs2Handle* outHandle) {
    LOG_INFO(Lib_Ngs2, "rackId = {:#x}", rackId);
    if (!allocator || !allocator->allocHandler) {
        LOG_ERROR(Lib_Ngs2, "Invalid rack buffer allocator {}", (void*)allocator);
        return ORBIS_NGS2_ERROR_INVALID_BUFFER_ALLOCATOR;
    }
    if (!outHandle) {
        LOG_ERROR(Lib_Ngs2, "Invalid rack handle address {}", (void*)outHandle);
        return ORBIS_NGS2_ERROR_INVALID_OUT_ADDRESS;
    }
    OrbisNgs2ContextBufferInfo bufferInfo;
    s32 result = RackQueryBufferSize(option, &bufferInfo);
    if (result < 0) {
        return result;
    }
    bufferInfo.userData = allocator->userData;
    result = Core::Recompiled::Call(allocator->allocHandler, &bufferInfo);
    if (result < 0) {
        return result;
    }
    const OrbisNgs2BufferFreeHandler hostFree = allocator->freeHandler;
    result = RackSetup(systemHandle, rackId, option, &bufferInfo, hostFree, outHandle);
    if (result < 0 && hostFree) {
        Core::Recompiled::Call(hostFree, &bufferInfo);
    }
    return result;
}

s32 PS4_SYSV_ABI sceNgs2RackDestroy(OrbisNgs2Handle rackHandle,
                                    OrbisNgs2ContextBufferInfo* outBufferInfo) {
    LOG_INFO(Lib_Ngs2, "called");
    return RackCleanup(rackHandle, outBufferInfo);
}

s32 PS4_SYSV_ABI sceNgs2RackGetVoiceHandle(OrbisNgs2Handle rackHandle, u32 voiceIndex,
                                           OrbisNgs2Handle* outHandle) {
    return RackVoiceHandle(rackHandle, voiceIndex, outHandle);
}

s32 PS4_SYSV_ABI sceNgs2RackQueryBufferSize(u32 rackId, const OrbisNgs2RackOption* option,
                                            OrbisNgs2ContextBufferInfo* outBufferInfo) {
    LOG_DEBUG(Lib_Ngs2, "rackId = {:#x}", rackId);
    return RackQueryBufferSize(option, outBufferInfo);
}

s32 PS4_SYSV_ABI sceNgs2SystemCreateWithAllocator(const OrbisNgs2SystemOption* option,
                                                  const OrbisNgs2BufferAllocator* allocator,
                                                  OrbisNgs2Handle* outHandle) {
    s32 result;
    if (allocator && allocator->allocHandler != 0) {
        OrbisNgs2BufferAllocHandler hostAlloc = allocator->allocHandler;
        if (outHandle) {
            OrbisNgs2BufferFreeHandler hostFree = allocator->freeHandler;
            OrbisNgs2ContextBufferInfo bufferInfo;
            result = SystemSetup(option, &bufferInfo, 0, 0);
            if (result >= 0) {
                bufferInfo.userData = allocator->userData;
                result = Core::Recompiled::Call(hostAlloc, &bufferInfo);
                if (result >= 0) {
                    OrbisNgs2Handle* handleCopy = outHandle;
                    result = SystemSetup(option, &bufferInfo, hostFree, handleCopy);
                    if (result < 0) {
                        if (hostFree) {
                            Core::Recompiled::Call(hostFree, &bufferInfo);
                        }
                    }
                }
            }
        } else {
            result = ORBIS_NGS2_ERROR_INVALID_OUT_ADDRESS;
            LOG_ERROR(Lib_Ngs2, "Invalid system handle address {}", (void*)outHandle);
        }
    } else {
        result = ORBIS_NGS2_ERROR_INVALID_BUFFER_ALLOCATOR;
        LOG_ERROR(Lib_Ngs2, "Invalid system buffer allocator {}", (void*)allocator);
    }
    LOG_INFO(Lib_Ngs2, "called");
    return result;
}

s32 PS4_SYSV_ABI sceNgs2SystemDestroy(OrbisNgs2Handle systemHandle,
                                      OrbisNgs2ContextBufferInfo* outBufferInfo) {
    LOG_INFO(Lib_Ngs2, "called");
    return SystemCleanup(systemHandle, outBufferInfo);
}

s32 PS4_SYSV_ABI sceNgs2SystemRender(OrbisNgs2Handle systemHandle,
                                     const OrbisNgs2RenderBufferInfo* aBufferInfo,
                                     u32 numBufferInfo) {
    Mixer::System* system = SystemFromHandle(systemHandle);
    if (!system) {
        return HandleReportInvalid(systemHandle, 1);
    }
    boost::container::small_vector<Mixer::RenderBuffer, 4> buffers;
    for (u32 i = 0; i < numBufferInfo; ++i) {
        buffers.push_back({aBufferInfo[i].buffer, aBufferInfo[i].bufferSize,
                           aBufferInfo[i].waveformType, aBufferInfo[i].numChannels});
    }
    return Mixer::Render(system, buffers.data(), numBufferInfo);
}

// The voice a patch leads to. A rack as the destination is its first voice.
static Mixer::Voice* PatchDestination(u64 handle) {
    if (Mixer::Voice* voice = VoiceFromHandle(handle)) {
        return voice;
    }
    Mixer::Rack* rack = RackFromHandle(handle);
    return rack ? Mixer::GetVoice(rack, 0) : nullptr;
}

s32 PS4_SYSV_ABI sceNgs2VoiceControl(OrbisNgs2Handle voiceHandle,
                                     const OrbisNgs2VoiceParamHeader* paramList) {
    Mixer::Voice* voice = VoiceFromHandle(voiceHandle);
    if (!voice) {
        return HandleReportInvalid(voiceHandle, 4);
    }
    return Mixer::Control(voice, paramList, PatchDestination);
}

s32 PS4_SYSV_ABI sceNgs2VoiceGetState(OrbisNgs2Handle voiceHandle, OrbisNgs2VoiceState* outState,
                                      size_t stateSize) {
    Mixer::Voice* voice = VoiceFromHandle(voiceHandle);
    if (!voice) {
        return HandleReportInvalid(voiceHandle, 4);
    }
    return Mixer::GetState(voice, outState, stateSize);
}

// Ngs2Custom

// Ngs2Geom

// Ngs2Pan

// Ngs2Report

// Unknown

void RegisterLib(Core::Loader::SymbolsResolver* sym) {
    LIB_FUNCTION("cLV4aiT9JpA", "libSceNgs2", 1, "libSceNgs2", sceNgs2RackCreate);
    LIB_FUNCTION("U546k6orxQo", "libSceNgs2", 1, "libSceNgs2", sceNgs2RackCreateWithAllocator);
    LIB_FUNCTION("lCqD7oycmIM", "libSceNgs2", 1, "libSceNgs2", sceNgs2RackDestroy);
    LIB_FUNCTION("MwmHz8pAdAo", "libSceNgs2", 1, "libSceNgs2", sceNgs2RackGetVoiceHandle);
    LIB_FUNCTION("0eFLVCfWVds", "libSceNgs2", 1, "libSceNgs2", sceNgs2RackQueryBufferSize);
    LIB_FUNCTION("mPYgU4oYpuY", "libSceNgs2", 1, "libSceNgs2", sceNgs2SystemCreateWithAllocator);
    LIB_FUNCTION("u-WrYDaJA3k", "libSceNgs2", 1, "libSceNgs2", sceNgs2SystemDestroy);
    LIB_FUNCTION("i0VnXM-C9fc", "libSceNgs2", 1, "libSceNgs2", sceNgs2SystemRender);
    LIB_FUNCTION("uu94irFOGpA", "libSceNgs2", 1, "libSceNgs2", sceNgs2VoiceControl);
    LIB_FUNCTION("-TOuuAQ-buE", "libSceNgs2", 1, "libSceNgs2", sceNgs2VoiceGetState);
};

} // namespace Libraries::Ngs2
