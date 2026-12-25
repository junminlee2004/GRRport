// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <span>

#include "common/types.h"
#include "core/libraries/net/net_types.h"
#include "core/net/guest_net.h"

namespace Libraries::Kernel {
struct OrbisKernelStat;
}

namespace Libraries::Net {

// Called from the kernel's RegisterLib, before any net object exists.
void InstallKernelIntegration();
s32 KernelClose(s32 fd);
s64 KernelRead(s32 fd, void* buf, u64 nbytes);
s64 KernelWrite(s32 fd, const void* buf, u64 nbytes);
s32 KernelFstat(s32 fd, Libraries::Kernel::OrbisKernelStat* sb);

// libkernel / libScePosix socket calls

} // namespace Libraries::Net
