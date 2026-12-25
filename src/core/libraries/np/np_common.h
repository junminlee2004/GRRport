// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/types.h"
#include "core/libraries/kernel/threads/pthread.h"
#include "core/libraries/np/np_types.h"

namespace Core::Loader {
class SymbolsResolver;
}

namespace Libraries::Np::NpCommon {

using NpThreadEntry = void* PS4_SYSV_ABI (*)(void*);
using OrbisNpCalloutHandler = void PS4_SYSV_ABI (*)(u64);

struct OrbisNpCalloutEntry {
    OrbisNpCalloutEntry* next;
    OrbisNpCalloutHandler handler;
    s64 deadline_usec;
    u64 arg;
};

struct OrbisNpCalloutContext {
    Libraries::Kernel::PthreadT thread;
    Libraries::Kernel::PthreadMutexT mutex;
    Libraries::Kernel::PthreadCondT cond;
    s32 active;
    s32 stop_requested;
    OrbisNpCalloutEntry* head;
};

s32 PS4_SYSV_ABI sceNpCreateThread(Libraries::Kernel::PthreadT* thread, NpThreadEntry start_routine,
                                   void* arg, s32 priority, u64 stack_size, u64 affinity_mask,
                                   const char* name);
u32 PS4_SYSV_ABI sceNpJoinThread(Libraries::Kernel::PthreadT thread, void** ret);

void RegisterLib(Core::Loader::SymbolsResolver* sym);
} // namespace Libraries::Np::NpCommon
