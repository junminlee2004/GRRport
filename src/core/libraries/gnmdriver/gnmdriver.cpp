// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include "common/types.h"
#include "core/libraries/gnmdriver/gnmdriver.h"
#include "core/libraries/libs.h"

namespace Libraries::GnmDriver {

namespace {

// The words the initial state takes at a command buffer's start, which the game leaves room for.
constexpr u32 InitialStateWords = 0x100;

s32 PS4_SYSV_ABI Nothing() {
    return 0;
}

} // namespace

u32 PS4_SYSV_ABI sceGnmDrawInitDefaultHardwareState200(u32* cmdbuf, u32 size) {
    return InitialStateWords;
}

s32 PS4_SYSV_ABI sceGnmAreSubmitsAllowed() {
    return 1;
}

void RegisterLib(Core::Loader::SymbolsResolver* sym) {
    LIB_FUNCTION("0H2vBYbTLHI", "libSceGnmDriver", 1, "libSceGnmDriver",
                 sceGnmDrawInitDefaultHardwareState200);
    LIB_FUNCTION("nF6bFRUBRAU", "libSceGnmDriver", 1, "libSceGnmDriver",
                 sceGnmDrawInitDefaultHardwareState200);
    LIB_FUNCTION("b08AgtPlHPg", "libSceGnmDriver", 1, "libSceGnmDriver", sceGnmAreSubmitsAllowed);
    for (const char* const nid : {
             "TLV4mswiZ4A", // sceGnmDriverCaptureInProgress
             "iBt3Oe00Kvc", // sceGnmFlushGarlic
             "UoYY0DWMC0U", // sceGnmGetEqEventType
             "7qZVNgEu+SY", // sceGnmInsertPopMarker
             "aPIZJTXC+cU", // sceGnmInsertPushColorMarker
             "W1Etj-jlW7Y", // sceGnmInsertPushMarker
             "aj3L-iaFmyk", // sceGnmInsertSetColorMarker
             "jiItzS6+22g", // sceGnmInsertSetMarker
             "1qXLHIpROPE", // sceGnmInsertWaitFlipDone
             "jg33rEKLfVs", // sceGnmIsUserPaEnabled
             "26PM5Mzl8zc", // sceGnmLogicalCuIndexToPhysicalCuIndex
             "RU74kek-N0c", // sceGnmLogicalCuMaskToPhysicalCuMask
             "29oKvKXzEZo", // sceGnmMapComputeQueue
             "A+uGq+3KFtQ", // sceGnmMapComputeQueueWithPriority
             "KXltnCwEJHQ", // sceGnmSetCsShader
             "FUHG8sQ3R58", // sceGnmSetEsShader
             "UJwNuMBcUAk", // sceGnmSetGsShader
             "VJNjFtqiF5w", // sceGnmSetHsShader
             "vckdzbQ46SI", // sceGnmSetLsShader
             "bQVd5YzCal0", // sceGnmSetPsShader
             "gAhCn6UiU4Y", // sceGnmSetVsShader
             "zwY0YV91TTI", // sceGnmSubmitCommandBuffers
             "yvZ73uQUqrk", // sceGnmSubmitDone
             "nLM2i2+65hA", // sceGnmUpdateGsShader
             "GNlx+y7xPdE", // sceGnmUpdateHsShader
             "4MgRw-bVNQU", // sceGnmUpdatePsShader
             "V31V01UiScY", // sceGnmUpdateVsShader
         }) {
        LIB_FUNCTION(nid, "libSceGnmDriver", 1, "libSceGnmDriver", Nothing);
    }
}

} // namespace Libraries::GnmDriver
