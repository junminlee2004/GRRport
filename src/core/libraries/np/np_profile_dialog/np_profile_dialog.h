// SPDX-FileCopyrightText: Copyright 2025-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <core/libraries/system/commondialog.h>
#include <core/libraries/system/userservice.h>
#include "common/types.h"
#include "core/libraries/np/np_types.h"

namespace Core::Loader {
class SymbolsResolver;
}

namespace Libraries::Np::NpProfileDialog {

enum class OrbisNpProfileDialogMode : u32 {
    ORBIS_NP_PROFILE_DIALOG_MODE_INVALID = 0,
    ORBIS_NP_PROFILE_DIALOG_MODE_NORMAL = 1,
    ORBIS_NP_PROFILE_DIALOG_MODE_FRIEND_REQUEST = 2,
    ORBIS_NP_PROFILE_DIALOG_MODE_ADD_TO_BLOCK_LIST = 3,
    ORBIS_NP_PROFILE_DIALOG_MODE_GRIEF_REPORT = 4,
};

struct OrbisNpProfileDialogParam {
    CommonDialog::BaseParam baseParam;
    u64 size;
    OrbisNpProfileDialogMode mode;
    Libraries::UserService::OrbisUserServiceUserId userId;
    Libraries::Np::OrbisNpOnlineId targetOnlineId;
    void* userData;
    u8 reserved[32];
};

struct OrbisNpProfileDialogResult {
    s32 result;
    CommonDialog::Result userAction;
    void* userData;
    u8 reserved[32];
};

Libraries::CommonDialog::Error PS4_SYSV_ABI
sceNpProfileDialogOpen(OrbisNpProfileDialogParam* param);
Libraries::CommonDialog::Error PS4_SYSV_ABI sceNpProfileDialogClose();
Libraries::CommonDialog::Error PS4_SYSV_ABI sceNpProfileDialogInitialize();
Libraries::CommonDialog::Error PS4_SYSV_ABI sceNpProfileDialogTerminate();
Libraries::CommonDialog::Status PS4_SYSV_ABI sceNpProfileDialogUpdateStatus();

void RegisterLib(Core::Loader::SymbolsResolver* sym);
} // namespace Libraries::Np::NpProfileDialog
