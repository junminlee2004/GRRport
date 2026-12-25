// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/types.h"

namespace Core::Loader {
class SymbolsResolver;
}

namespace Libraries::FontFt {

struct OrbisFontLibrarySelection {
    u32 magic;
    u32 reserved;
    void* reserved_ptr1;
    uintptr_t get_pixel_resolution_fn;
    uintptr_t init_fn;
    uintptr_t term_fn;
    uintptr_t support_fn;
};

struct OrbisFontRendererSelection {
    u32 magic;
    u32 size;
    uintptr_t create_fn;
    uintptr_t destroy_fn;
    uintptr_t query_fn;
};

const OrbisFontLibrarySelection* PS4_SYSV_ABI sceFontSelectLibraryFt(int value);
const OrbisFontRendererSelection* PS4_SYSV_ABI sceFontSelectRendererFt(int value);

void RegisterLib(Core::Loader::SymbolsResolver* sym);
} // namespace Libraries::FontFt
