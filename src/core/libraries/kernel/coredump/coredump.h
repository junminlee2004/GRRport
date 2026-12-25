// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once
#include "common/types.h"

namespace Core::Loader {
class SymbolsResolver;
}

namespace Libraries::Kernel {

typedef s32 PS4_SYSV_ABI (*OrbisCoredumpHandler)(void* common);

void RegisterCoredump(Core::Loader::SymbolsResolver* sym);

} // namespace Libraries::Kernel