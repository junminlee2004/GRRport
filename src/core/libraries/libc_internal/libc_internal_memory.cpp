// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "common/assert.h"
#include "common/logging/log.h"
#include "core/libraries/error_codes.h"
#include "core/libraries/libs.h"
#include "libc_internal_memory.h"

namespace Libraries::LibcInternal {

void* PS4_SYSV_ABI internal_memset(void* s, int c, size_t n) {
    return std::memset(s, c, n);
}

void* PS4_SYSV_ABI internal_memcpy(void* dest, const void* src, size_t n) {
    return std::memcpy(dest, src, n);
}

// The game's libc copies backwards where the two overlap, in memcpy too.
static void* PS4_SYSV_ABI libc_memmove(void* dest, const void* src, size_t n) {
    return std::memmove(dest, src, n);
}

// The difference of the first bytes that differ, as the game's libc returns it.
static s32 PS4_SYSV_ABI libc_memcmp(const void* s1, const void* s2, size_t n) {
    const u8* a = static_cast<const u8*>(s1);
    const u8* b = static_cast<const u8*>(s2);
    // Whole words while they are equal, then bytes.
    for (; n >= sizeof(u64); a += sizeof(u64), b += sizeof(u64), n -= sizeof(u64)) {
        u64 x;
        u64 y;
        std::memcpy(&x, a, sizeof(x));
        std::memcpy(&y, b, sizeof(y));
        if (x != y) {
            break;
        }
    }
    for (; n != 0; ++a, ++b, --n) {
        if (*a != *b) {
            return static_cast<s32>(*a) - static_cast<s32>(*b);
        }
    }
    return 0;
}

void RegisterlibSceLibcInternalMemory(Core::Loader::SymbolsResolver* sym) {

    LIB_FUNCTION("Q3VBxCXhUHs", "libSceLibcInternal", 1, "libSceLibcInternal", internal_memcpy);
    LIB_FUNCTION("8zTFvBIAIN8", "libSceLibcInternal", 1, "libSceLibcInternal", internal_memset);

    // The game ships its own libc, whose versions are string instructions.
    LIB_FUNCTION("Q3VBxCXhUHs", "libc", 1, "libc", libc_memmove);
    LIB_FUNCTION("+P6FRGH4LfA", "libc", 1, "libc", libc_memmove);
    LIB_FUNCTION("8zTFvBIAIN8", "libc", 1, "libc", internal_memset);
    LIB_FUNCTION("DfivPArhucg", "libc", 1, "libc", libc_memcmp);
}

} // namespace Libraries::LibcInternal
