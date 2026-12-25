// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <queue>

#include "common/logging/log.h"

#include <core/user_settings.h>
#include <queue>
#include "common/singleton.h"
#include "core/emulator_settings.h"
#include "core/libraries/libs.h"
#include "core/libraries/np/np_handler/np_handler.h"
#include "core/libraries/np/np_manager.h"
#include "core/libraries/system/userservice.h"
#include "core/libraries/system/userservice_error.h"
#include "core/tls.h"
#include "input/controller.h"

namespace Libraries::UserService {

static bool g_shadnet_enabled = false;

std::queue<OrbisUserServiceEvent> user_service_event_queue = {};

void AddUserServiceEvent(const OrbisUserServiceEvent e) {
    LOG_DEBUG(Lib_UserService, "Event added to queue: {} {}", (u8)e.event, e.userId);
    user_service_event_queue.push(e);
}

s32 PS4_SYSV_ABI sceUserServiceGetInitialUser(int* user_id) {
    LOG_DEBUG(Lib_UserService, "called");
    if (user_id == nullptr) {
        LOG_ERROR(Lib_UserService, "user_id is null");
        return ORBIS_USER_SERVICE_ERROR_INVALID_ARGUMENT;
    }
    *user_id = UserManagement.GetDefaultUser().user_id;
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceUserServiceGetUserName(int user_id, char* user_name, std::size_t size) {
    LOG_DEBUG(Lib_UserService, "called user_id = {}, size = {} ", user_id, size);
    if (user_id == ORBIS_USER_SERVICE_USER_ID_INVALID) {
        LOG_ERROR(Lib_UserService, "invalid user_id");
        return ORBIS_USER_SERVICE_ERROR_INVALID_ARGUMENT;
    }
    if (user_name == nullptr) {
        LOG_ERROR(Lib_UserService, "user_name is null");
        return ORBIS_USER_SERVICE_ERROR_INVALID_ARGUMENT;
    }

    std::string name = "GRRport";
    auto const* u = UserManagement.GetUserByID(user_id);
    if (u != nullptr) {
        name = u->user_name;
    } else {
        LOG_ERROR(Lib_UserService, "No user found");
    }
    // once signed in shadnet onlineid is set as username
    if (g_shadnet_enabled && Libraries::Np::NpHandler::GetInstance().IsPsnSignedIn(user_id)) {
        const auto np_id = Libraries::Np::NpHandler::GetInstance().GetNpId(user_id);
        const std::size_t handle_len = strnlen(np_id.handle.data, sizeof(np_id.handle.data));
        if (handle_len > 0) {
            name.assign(np_id.handle.data, handle_len);
        }
    }

    if (size < name.length() + 1) {
        LOG_ERROR(Lib_UserService, "buffer is too short");
        return ORBIS_USER_SERVICE_ERROR_BUFFER_TOO_SHORT;
    }
    snprintf(user_name, size, "%s", name.c_str());
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceUserServiceInitialize(const OrbisUserServiceInitializeParams* initParams) {
    LOG_WARNING(Lib_UserService, "(dummy) called");
    return ORBIS_OK;
}

int PS4_SYSV_ABI sceUserServiceTerminate() {
    LOG_ERROR(Lib_UserService, "(STUBBED) called");
    return ORBIS_OK;
}

void RegisterLib(Core::Loader::SymbolsResolver* sym) {
    g_shadnet_enabled = EmulatorSettings.IsShadNetEnabled();
    LIB_FUNCTION("CdWp0oHWGr0", "libSceUserService", 1, "libSceUserService",
                 sceUserServiceGetInitialUser);
    LIB_FUNCTION("1xxcMiGu2fo", "libSceUserService", 1, "libSceUserService",
                 sceUserServiceGetUserName);
    LIB_FUNCTION("j3YMu1MVNNo", "libSceUserService", 1, "libSceUserService",
                 sceUserServiceInitialize);
    LIB_FUNCTION("bwFjS+bX9mA", "libSceUserService", 1, "libSceUserService",
                 sceUserServiceTerminate);
};

} // namespace Libraries::UserService
