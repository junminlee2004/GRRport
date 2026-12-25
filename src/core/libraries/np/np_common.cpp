// SPDX-FileCopyrightText: Copyright 2025-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <cctype>
#include <cstddef>
#include <cstring>
#include <fmt/format.h>
#include "common/logging/log.h"
#include "core/libraries/error_codes.h"
#include "core/libraries/kernel/kernel.h"
#include "core/libraries/kernel/process.h"
#include "core/libraries/kernel/threads.h"
#include "core/libraries/kernel/threads/pthread.h"
#include "core/libraries/kernel/time.h"
#include "core/libraries/libs.h"
#include "core/libraries/np/np_common.h"
#include "core/libraries/np/np_error.h"
#include "core/libraries/np/np_types.h"

namespace Libraries::Np::NpCommon {

namespace {
static_assert(sizeof(OrbisNpCalloutEntry) == 0x20);
static_assert(offsetof(OrbisNpCalloutContext, thread) == 0x00);
static_assert(offsetof(OrbisNpCalloutContext, mutex) == 0x08);
static_assert(offsetof(OrbisNpCalloutContext, cond) == 0x10);
static_assert(offsetof(OrbisNpCalloutContext, active) == 0x18);
static_assert(offsetof(OrbisNpCalloutContext, stop_requested) == 0x1c);
static_assert(offsetof(OrbisNpCalloutContext, head) == 0x20);
static_assert(sizeof(OrbisNpCalloutContext) == 0x28);

s32 NormalizeNpCommonResult(int rc) {
    if (rc <= 0) {
        return rc;
    }
    return Libraries::Kernel::ErrnoToSceKernelError(rc);
}

} // namespace

s32 PS4_SYSV_ABI sceNpCmpNpId(OrbisNpId* np_id1, OrbisNpId* np_id2) {
    if (np_id1 == nullptr || np_id2 == nullptr) {
        return ORBIS_NP_ERROR_INVALID_ARGUMENT;
    }

    if (std::strncmp(np_id1->handle.data, np_id2->handle.data, ORBIS_NP_ONLINEID_MAX_LENGTH) != 0) {
        return ORBIS_NP_UTIL_ERROR_NOT_MATCH;
    }

    for (u32 i = 0; i < 8; i++) {
        if (np_id1->opt[i] != np_id2->opt[i]) {
            return ORBIS_NP_UTIL_ERROR_NOT_MATCH;
        }
    }

    for (u32 i = 0; i < 8; i++) {
        if (np_id1->reserved[i] != np_id2->reserved[i]) {
            return ORBIS_NP_UTIL_ERROR_NOT_MATCH;
        }
    }

    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceNpCreateThread(Libraries::Kernel::PthreadT* thread, NpThreadEntry start_routine,
                                   void* arg, s32 priority, u64 stack_size, u64 affinity_mask,
                                   const char* name) {
    LOG_DEBUG(Lib_NpCommon,
              "thread={:p} start={:#x} arg={:p} priority={} stack={:#x} "
              "affinity={:#x} name={:p}",
              fmt::ptr(thread), reinterpret_cast<u64>(start_routine), fmt::ptr(arg), priority,
              stack_size, affinity_mask, fmt::ptr(name));

    Libraries::Kernel::PthreadAttrT attr = nullptr;
    int rc = Libraries::Kernel::posix_pthread_attr_init(&attr);
    if (rc != 0) {
        return NormalizeNpCommonResult(rc);
    }

    rc = Libraries::Kernel::posix_pthread_attr_setstacksize(&attr, static_cast<size_t>(stack_size));
    if (rc == 0) {
        if (priority != 0) {
            s32 sdk_version = 0;
            rc = Libraries::Kernel::sceKernelGetCompiledSdkVersion(&sdk_version);
            if (rc >= 0 && sdk_version >= 0x2500000) {
                rc = Libraries::Kernel::posix_pthread_attr_setinheritsched(&attr, 0);
                if (rc == 0) {
                    rc = Libraries::Kernel::posix_pthread_attr_setschedpolicy(
                        &attr, Libraries::Kernel::SchedPolicy::Fifo);
                }
            }
            if (rc >= 0) {
                Libraries::Kernel::SchedParam param{.sched_priority = priority};
                rc = Libraries::Kernel::posix_pthread_attr_setschedparam(&attr, &param);
            }
        }
        if (rc == 0 && affinity_mask != 0) {
            rc = Libraries::Kernel::scePthreadAttrSetaffinity(&attr, affinity_mask);
        }
        if (rc == 0) {
            rc = Libraries::Kernel::posix_pthread_create_name_np(thread, &attr, start_routine, arg,
                                                                 name);
        }
    }

    Libraries::Kernel::posix_pthread_attr_destroy(&attr);
    return NormalizeNpCommonResult(rc);
}

u32 PS4_SYSV_ABI sceNpJoinThread(Libraries::Kernel::PthreadT thread, void** ret) {
    LOG_DEBUG(Lib_NpCommon, "thread={:p} ret={:p}", fmt::ptr(thread), fmt::ptr(ret));
    return static_cast<u32>(
        NormalizeNpCommonResult(Libraries::Kernel::posix_pthread_join(thread, ret)));
}

void RegisterLib(Core::Loader::SymbolsResolver* sym) {
    LIB_FUNCTION("i8UmXTSq7N4", "libSceNpCommon", 1, "libSceNpCommon", sceNpCmpNpId);
};

} // namespace Libraries::Np::NpCommon
