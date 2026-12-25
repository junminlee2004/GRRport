// SPDX-FileCopyrightText: Copyright 2025-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <functional>
#include <string>

#include "common/types.h"
#include "core/libraries/net/net_types.h"

namespace Libraries::Net {

int DestroyResolver(s32 id);
void SetResolverOnlineCheck(std::function<bool()> is_online);

} // namespace Libraries::Net
