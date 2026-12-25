// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "core/libraries/kernel/threads.h"
#include "core/libraries/libc_internal/libc_internal_threads.h"
#include "core/libraries/libs.h"

namespace Libraries::LibcInternal {

s32 PS4_SYSV_ABI internal__Mtxlock(Libraries::Kernel::PthreadMutexT* mtx) {
    s32 result = Libraries::Kernel::posix_pthread_mutex_lock(mtx);
    return result != 0;
}

s32 PS4_SYSV_ABI internal__Mtxunlock(Libraries::Kernel::PthreadMutexT* mtx) {
    s32 result = Libraries::Kernel::posix_pthread_mutex_unlock(mtx);
    return result != 0;
}

} // namespace Libraries::LibcInternal