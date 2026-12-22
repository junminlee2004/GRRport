// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <string_view>

#include "common/types.h"

// A renderer for Gravity Rush 2 that draws the game's scene with its own device, memory and
// shaders, apart from the emulated GPU.
namespace GrrPort {

/// Installs the hooks when the module is the Gravity Rush 2 or Gravity Rush Remastered executable,
/// or Gravity Rush Remastered's file library.
void Install(VAddr module_base, std::string_view name);

} // namespace GrrPort
