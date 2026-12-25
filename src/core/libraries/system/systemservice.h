// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// reference
// https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/blob/master/include/orbis/_types/sys_service.h
#pragma once

#include <mutex>
#include <queue>
#include "common/types.h"
#include "userservice.h"

namespace Core::Loader {
class SymbolsResolver;
}

namespace Libraries::SystemService {

enum class OrbisSystemServiceParamId {
    Lang = 1,
    DateFormat = 2,
    TimeFormat = 3,
    TimeZone = 4,
    Summertime = 5,
    SystemName = 6,
    GameParentalLevel = 7,
    EnterButtonAssign = 1000,
};

enum class OrbisSystemParamDateFormat {
    FmtYYYYMMDD = 0,
    FmtDDMMYYYY = 1,
    FmtMMDDYYYY = 2,
};

enum class OrbisSystemParamTimeFormat {
    Fmt12Hour = 0,
    Fmt24Hour = 1,
};

enum class OrbisSystemParamGameParentalLevel {
    Off = 0,
    Level01 = 1,
    Level02 = 2,
    Level03 = 3,
    Level04 = 4,
    Level05 = 5,
    Level06 = 6,
    Level07 = 7,
    Level08 = 8,
    Level09 = 9,
    Level10 = 10,
    Level11 = 11,
};

enum class OrbisSystemParamEnterButtonAssign {
    Circle = 0,
    Cross = 1,
};

enum class OrbisSystemServiceEventType {
    Invalid = -1,
    OnResume = 0x10000000,
    GameLiveStreamingStatusUpdate = 0x10000001,
    SessionInvitation = 0x10000002,
    EntitlementUpdate = 0x10000003,
    GameCustomData = 0x10000004,
    DisplaySafeAreaUpdate = 0x10000005,
    UrlOpen = 0x10000006,
    LaunchApp = 0x10000007,
    AppLaunchLink = 0x10000008,
    AddcontentInstall = 0x10000009,
    ResetVrPosition = 0x1000000a,
    JoinEvent = 0x1000000b,
    PlaygoLocusUpdate = 0x1000000c,
    PlayTogetherHost = 0x1000000d,
    ServiceEntitlementUpdate = 0x1000000e,
    EyeToEyeDistanceUpdate = 0x1000000f,
    JoinMatchEvent = 0x10000010,
    PlayTogetherHostA = 0x10000011,
    WebBrowserClosed = 0x10000012,
    ControllerSettingsClosed = 0x10000013,
    JoinTeamOnTeamMatchEvent = 0x10000014,
    OpenShareMenu = 0x30000000
};

struct OrbisSystemServiceEvent {
    OrbisSystemServiceEventType event_type;
    union {
        char param[8192];
        struct {
            char source[1024];
            char url[4096];
        } url_open;
        struct {
            u32 size;
            u8 arg[8188];
        } launch_app;
        struct {
            u32 size;
            u8 arg[2020];
        } app_launch_link;
        struct {
            s32 user_id;
            char event_id[37];
            char boot_argument[7169];
        } join_event;
        struct {
            Libraries::UserService::OrbisUserServiceUserId userId;
            u32 np_service_label;
            u8 reserved[8184];
        } service_entitlement_update;
        struct {
            Libraries::UserService::OrbisUserServiceUserId userId;
            u32 np_service_label;
            u8 reserved[8184];
        } unified_entitlement_update;
        u8 reserved[8192];
    };
};

int PS4_SYSV_ABI sceSystemServiceDisableMusicPlayer();
s32 PS4_SYSV_ABI sceSystemServiceHideSplashScreen();
s32 PS4_SYSV_ABI sceSystemServiceParamGetInt(OrbisSystemServiceParamId param_id, int* value);

void PushSystemServiceEvent(const OrbisSystemServiceEvent& event);

void RegisterLib(Core::Loader::SymbolsResolver* sym);
} // namespace Libraries::SystemService
