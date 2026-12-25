// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <thread>

#include "aio.h"
#include "common/assert.h"
#include "common/logging/log.h"
#include "core/libraries/kernel/equeue.h"
#include "core/libraries/kernel/orbis_error.h"
#include "core/libraries/libs.h"
#include "file_system.h"

namespace Libraries::Kernel {

static constexpr s32 ORBIS_KERNEL_AIO_MAX_QUEUES = 512;

static s32* id_state;
static s32 id_index;

void RegisterAio(Core::Loader::SymbolsResolver* sym) {
    id_index = 1;
    id_state = reinterpret_cast<s32*>(malloc(sizeof(s32) * ORBIS_KERNEL_AIO_MAX_QUEUES));
    memset(id_state, 0, sizeof(s32) * ORBIS_KERNEL_AIO_MAX_QUEUES);
}

} // namespace Libraries::Kernel