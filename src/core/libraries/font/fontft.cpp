// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "common/logging/log.h"
#include "core/libraries/error_codes.h"
#include "core/libraries/font/font.h"
#include "core/libraries/font/font_internal.h"
#include "core/libraries/font/fontft.h"
#include "core/libraries/font/fontft_internal.h"
#include "core/libraries/libs.h"

namespace Libraries::FontFt {

const OrbisFontLibrarySelection* PS4_SYSV_ABI sceFontSelectLibraryFt(int value) {
    LOG_INFO(Lib_FontFt, "called");
    LOG_DEBUG(Lib_FontFt, "params:\nvalue: {}\n", value);
    if (value == 0) {
        return Libraries::FontFt::Internal::GetDriverTable();
    }
    return nullptr;
}

const OrbisFontRendererSelection* PS4_SYSV_ABI sceFontSelectRendererFt(int value) {
    LOG_INFO(Lib_FontFt, "called");
    LOG_DEBUG(Lib_FontFt, "params:\nvalue: {}\n", value);
    if (value == 0) {
        return Libraries::FontFt::Internal::GetRendererSelectionTable();
    }
    return nullptr;
}

void RegisterLib(Core::Loader::SymbolsResolver* sym) {
    LIB_FUNCTION("oM+XCzVG3oM", "libSceFontFt", 1, "libSceFontFt", sceFontSelectLibraryFt);
    LIB_FUNCTION("Xx974EW-QFY", "libSceFontFt", 1, "libSceFontFt", sceFontSelectRendererFt);
};

} // namespace Libraries::FontFt
