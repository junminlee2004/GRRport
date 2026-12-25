// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <vector>

#include <windows.h>

#include "common/alignment.h"
#include "common/types.h"

namespace GrrPort {

/// Holds the process's free address space below limit while it lives. A GPU driver reserves space
/// as it loads, which stays taken when it unloads: held, the space is left for the game's memory.
class HeldSpace {
public:
    explicit HeldSpace(uintptr_t limit) {
        constexpr uintptr_t Granularity = 0x10000;
        MEMORY_BASIC_INFORMATION info{};
        for (uintptr_t address = Granularity; address < limit;
             address = reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize) {
            if (VirtualQuery(reinterpret_cast<const void*>(address), &info, sizeof(info)) == 0) {
                break;
            }
            const auto base = reinterpret_cast<uintptr_t>(info.BaseAddress);
            const uintptr_t start = Common::AlignUp(base, Granularity);
            const uintptr_t end = std::min(base + info.RegionSize, limit);
            if (info.State != MEM_FREE || start >= end) {
                continue;
            }
            if (void* reserved = VirtualAlloc(reinterpret_cast<void*>(start), end - start,
                                              MEM_RESERVE, PAGE_NOACCESS)) {
                held.push_back(reserved);
            }
        }
    }
    ~HeldSpace() {
        for (void* reserved : held) {
            VirtualFree(reserved, 0, MEM_RELEASE);
        }
    }
    HeldSpace(const HeldSpace&) = delete;
    HeldSpace& operator=(const HeldSpace&) = delete;

private:
    std::vector<void*> held;
};

} // namespace GrrPort
