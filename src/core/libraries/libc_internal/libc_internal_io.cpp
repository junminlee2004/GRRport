// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <cstdarg>
#include <cstdio>
#include <map>

#include <common/va_ctx.h>
#include "common/alignment.h"
#include "common/assert.h"
#include "common/logging/log.h"
#include "core/libraries/error_codes.h"
#include "core/libraries/kernel/file_system.h"
#include "core/libraries/kernel/kernel.h"
#include "core/libraries/kernel/posix_error.h"
#include "core/libraries/libc_internal/libc_internal_io.h"
#include "core/libraries/libc_internal/libc_internal_threads.h"
#include "core/libraries/libs.h"

namespace Libraries::LibcInternal {

std::map<s32, OrbisFILE*> g_files{};

void PS4_SYSV_ABI internal__Lockfilelock(OrbisFILE* file) {
    if (file != nullptr && file->_Mutex != nullptr) {
        internal__Mtxlock(&file->_Mutex);
    }
}

void PS4_SYSV_ABI internal__Unlockfilelock(OrbisFILE* file) {
    if (file != nullptr && file->_Mutex != nullptr) {
        internal__Mtxunlock(&file->_Mutex);
    }
}

s32 PS4_SYSV_ABI internal_fflush(OrbisFILE* file) {
    if (file == nullptr) {
        std::scoped_lock lk{g_file_mtx};
        s32 fflush_result = 0;
        for (auto& file : g_files) {
            s32 res = internal_fflush(file.second);
            if (res < 0) {
                fflush_result = -1;
            }
        }
        return fflush_result;
    }
    if ((file->_Mode & 0x2000) != 0) {
        internal__Lockfilelock(file);
        u16 file_mode = file->_Mode;
        u8* file_buf_start = file->_Buf;
        u8* file_buf_end = file->_Next;
        while (file_buf_start < file_buf_end) {
            u64 size_to_write = static_cast<u64>(file_buf_end - file_buf_start);
            s32 write_bytes =
                Libraries::Kernel::sceKernelWrite(file->_Handle, file_buf_start, size_to_write);
            if (write_bytes < 1) {
                file_buf_start = file->_Buf;
                file->_Next = file_buf_start;
                file->_Wend = file_buf_start;
                file->_WWend = file_buf_start;
                u8* off_mode = reinterpret_cast<u8*>(&file->_Mode) + 1;
                *off_mode = *off_mode | 2;
                internal__Unlockfilelock(file);
                return -1;
            }
            file_buf_end = file->_Next;
            file_buf_start += write_bytes;
        }
        file->_Next = file_buf_start;
        file->_Wend = file_buf_start;
        file->_WWend = file_buf_start;
        file->_Mode = file_mode & 0xdfff;
        internal__Unlockfilelock(file);
    }
    return 0;
}

void RegisterlibSceLibcInternalIo(Core::Loader::SymbolsResolver* sym) {
    LIB_FUNCTION("MUjC4lbHrK4", "libSceLibcInternal", 1, "libSceLibcInternal", internal_fflush);
}

} // namespace Libraries::LibcInternal