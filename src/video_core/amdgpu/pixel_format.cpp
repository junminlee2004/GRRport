// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include "video_core/amdgpu/pixel_format.h"

namespace AmdGpu {

constexpr std::array<s32, NUM_ENTRIES> BITS_PER_BLOCK = {
    0,   //  0 FormatInvalid
    8,   //  1 Format8
    16,  //  2 Format16
    16,  //  3 Format8_8
    32,  //  4 Format32
    32,  //  5 Format16_16
    32,  //  6 Format10_11_11
    32,  //  7 Format11_11_10
    32,  //  8 Format10_10_10_2
    32,  //  9 Format2_10_10_10
    32,  // 10 Format8_8_8_8
    64,  // 11 Format32_32
    64,  // 12 Format16_16_16_16
    96,  // 13 Format32_32_32
    128, // 14 Format32_32_32_32
    -1,  // 15
    16,  // 16 Format5_6_5
    16,  // 17 Format1_5_5_5
    16,  // 18 Format5_5_5_1
    16,  // 19 Format4_4_4_4
    32,  // 20 Format8_24
    32,  // 21 Format24_8
    64,  // 22 FormatX24_8_32
    -1,  // 23
    -1,  // 24
    -1,  // 25
    -1,  // 26
    -1,  // 27
    -1,  // 28
    -1,  // 29
    -1,  // 30
    -1,  // 31
    16,  // 32 FormatGB_GR
    16,  // 33 FormatBG_RG
    32,  // 34 Format5_9_9_9
    64,  // 35 FormatBc1
    128, // 36 FormatBc2
    128, // 37 FormatBc3
    64,  // 38 FormatBc4
    128, // 39 FormatBc5
    128, // 40 FormatBc6
    128, // 41 FormatBc7
};

} // namespace AmdGpu
