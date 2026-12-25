// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <core/libraries/rtc/rtc.h>
#include "common/types.h"

namespace Core::Loader {
class SymbolsResolver;
}

namespace Libraries::Np::NpTus {

struct OrbisNpTusVirtualUserId {
    char data[ORBIS_NP_ONLINEID_MAX_LENGTH];
    char term;
    char dummy[3];
};

enum class OrbisNpTssStatus : int {
    Ok = 0,
    Partial = 1,
    NotModified = 2,
};

struct OrbisNpTssDataStatus {
    Libraries::Rtc::OrbisRtcTick modified;
    OrbisNpTssStatus status;
    u64 contentLength;
};

enum class OrbisNpTssIfType : int {
    IfModifiedSince = 0,
    IfRange = 1,
};

struct OrbisNpTssIfModifiedSinceParam {
    OrbisNpTssIfType ifType;
    s8 padding[4];
    Libraries::Rtc::OrbisRtcTick lastModified;
};

struct OrbisNpTssGetDataOptParam {
    u64 size;
    u64* offset;
    u64* lastByte;
    OrbisNpTssIfModifiedSinceParam* ifParam;
};

struct OrbisNpTusDataInfo {
    u64 size;
    u8 data[384];
};

struct OrbisNpTusDataStatus {
    OrbisNpId ownerId;
    s32 hasData;
    Libraries::Rtc::OrbisRtcTick lastChangedDate;
    OrbisNpId lastChangedAuthorId;
    u8 pad[4];
    void* data;
    u64 dataSize;
    OrbisNpTusDataInfo info;
};

struct OrbisNpTusDataStatusA {
    OrbisNpOnlineId ownerId;
    u8 reserved1[16];
    s32 hasData;
    Libraries::Rtc::OrbisRtcTick lastChangedDate;
    OrbisNpOnlineId lastChangedAuthorId;
    u8 reserved2[20];
    void* data;
    u64 dataSize;
    OrbisNpTusDataInfo info;
    OrbisNpAccountId ownerAccountId;
    OrbisNpAccountId lastChangedAuthorAccountId;
    u8 reserved[16];
};

#pragma pack(push, 4)
struct OrbisNpTusVariable {
    OrbisNpId ownerId;
    s32 hasData;
    u8 pad[4];
    Libraries::Rtc::OrbisRtcTick lastChangedDate;
    OrbisNpId lastChangedAuthorId;
    s64 variable;
    s64 oldVariable;
    OrbisNpAccountId ownerAccountId;
    OrbisNpAccountId lastChangedAuthorAccountId;
};

struct OrbisNpTusVariableA {
    OrbisNpOnlineId ownerId;
    u8 reserved1[16];
    s32 hasData;
    Libraries::Rtc::OrbisRtcTick lastChangedDate;
    u8 pad[4];
    OrbisNpOnlineId lastChangedAuthorId;
    u8 reserved2[16];
    s64 variable;
    s64 oldVariable;
    OrbisNpAccountId ownerAccountId;
    OrbisNpAccountId lastChangedAuthorAccountId;
};
#pragma pack(pop)

struct OrbisNpTusVariableForCrossSave {
    OrbisNpId ownerId;
    s32 hasData;
    Libraries::Rtc::OrbisRtcTick lastChangedDate;
    u8 pad[4];
    OrbisNpId lastChangedAuthorId;
    s64 variable;
    s64 oldVariable;
    OrbisNpAccountId ownerAccountId;
    OrbisNpAccountId lastChangedAuthorAccountId;
};

struct OrbisNpTusDataStatusForCrossSave {
    OrbisNpId ownerId;
    s32 hasData;
    Libraries::Rtc::OrbisRtcTick lastChangedDate;
    OrbisNpId lastChangedAuthorId;
    u8 pad[4];
    void* data;
    u64 dataSize;
    OrbisNpTusDataInfo info;
    OrbisNpAccountId ownerAccountId;
    OrbisNpAccountId lastChangedAuthorAccountId;
    u8 reserved[16];
};

s32 PS4_SYSV_ABI sceNpTssGetData(int reqId, s32 slotId, OrbisNpTssDataStatus* dataStatus,
                                 u64 dataStatusSize, void* data, u64 recvSize,
                                 OrbisNpTssGetDataOptParam* option);
s32 PS4_SYSV_ABI sceNpTssGetDataAsync(int reqId, s32 slotId, OrbisNpTssDataStatus* dataStatus,
                                      u64 dataStatusSize, void* data, u64 dataSize,
                                      OrbisNpTssGetDataOptParam* option);
s32 PS4_SYSV_ABI sceNpTusCreateNpTitleCtx(OrbisNpServiceLabel serviceLabel, OrbisNpId* npId);
s32 PS4_SYSV_ABI sceNpTusCreateRequest(int libCtxId);
s32 PS4_SYSV_ABI sceNpTusDeleteNpTitleCtx(int ctxId);
s32 PS4_SYSV_ABI sceNpTusDeleteRequest(int requestId);
s32 PS4_SYSV_ABI sceNpTusGetData(int reqId, const OrbisNpId* targetNpId, s32 slotId,
                                 OrbisNpTusDataStatus* dataStatus, u64 dataStatusSize, void* data,
                                 u64 recvSize, void* option);
s32 PS4_SYSV_ABI sceNpTusGetDataAsync(int reqId, const OrbisNpId* targetNpId, s32 slotId,
                                      OrbisNpTusDataStatus* dataStatus, u64 dataStatusSize,
                                      void* data, u64 recvSize, void* option);
s32 PS4_SYSV_ABI sceNpTusGetDataVUser(int reqId, const OrbisNpTusVirtualUserId* targetVirtualUserId,
                                      s32 slotId, OrbisNpTusDataStatus* dataStatus,
                                      u64 dataStatusSize, void* data, u64 recvSize, void* option);
s32 PS4_SYSV_ABI sceNpTusGetDataVUserAsync(int reqId,
                                           const OrbisNpTusVirtualUserId* targetVirtualUserId,
                                           s32 slotId, OrbisNpTusDataStatus* dataStatus,
                                           u64 dataStatusSize, void* data, u64 recvSize,
                                           void* option);
s32 PS4_SYSV_ABI sceNpTusGetMultiSlotVariable(int reqId, OrbisNpId* npId, s32* slotIds,
                                              OrbisNpTusVariable* variableArray, u64 variablesSize,
                                              int arrayLen, void* option);
s32 PS4_SYSV_ABI sceNpTusGetMultiSlotVariableAsync(int reqId, OrbisNpId* npId, s32* slotIds,
                                                   OrbisNpTusVariable* variableArray,
                                                   u64 variablesSize, int arrayLen, void* option);
s32 PS4_SYSV_ABI sceNpTusGetMultiSlotVariableVUser(
    int reqId, const OrbisNpTusVirtualUserId* targetVirtualUserId, s32* slotIds,
    OrbisNpTusVariable* variableArray, u64 variableArraySize, int arrayLen, void* option);
s32 PS4_SYSV_ABI sceNpTusGetMultiSlotVariableVUserAsync(
    int reqId, const OrbisNpTusVirtualUserId* targetVirtualUserId, s32* slotIds,
    OrbisNpTusVariable* variableArray, u64 variableArraySize, int arrayLen, void* option);
s32 PS4_SYSV_ABI sceNpTusSetData(int reqId, const OrbisNpId* targetNpId, s32 slotId, u64 totalSize,
                                 u64 sendSize, const void* data, const OrbisNpTusDataInfo* info,
                                 u64 infoStructSize, const OrbisNpId* isLastChangedAuthor,
                                 const Libraries::Rtc::OrbisRtcTick* isLastChangedDate,
                                 void* option);
s32 PS4_SYSV_ABI sceNpTusSetDataAsync(int reqId, const OrbisNpId* targetNpId, s32 slotId,
                                      u64 totalSize, u64 sendSize, const void* data,
                                      const OrbisNpTusDataInfo* info, u64 infoStructSize,
                                      const OrbisNpId* isLastChangedAuthor,
                                      const Libraries::Rtc::OrbisRtcTick* isLastChangedDate,
                                      void* option);
s32 PS4_SYSV_ABI sceNpTusSetDataVUser(int reqId, const OrbisNpTusVirtualUserId* targetVirtualUserId,
                                      s32 slotId, u64 totalSize, u64 sendSize, const void* data,
                                      const OrbisNpTusDataInfo* info, u64 infoStructSize,
                                      const OrbisNpId* isLastChangedAuthor,
                                      const Libraries::Rtc::OrbisRtcTick* isLastChangedDate,
                                      void* option);
s32 PS4_SYSV_ABI sceNpTusSetDataVUserAsync(int reqId,
                                           const OrbisNpTusVirtualUserId* targetVirtualUserId,
                                           s32 slotId, u64 totalSize, u64 sendSize,
                                           const void* data, const OrbisNpTusDataInfo* info,
                                           u64 infoStructSize, const OrbisNpId* isLastChangedAuthor,
                                           const Libraries::Rtc::OrbisRtcTick* isLastChangedDate,
                                           void* option);
s32 PS4_SYSV_ABI sceNpTusSetMultiSlotVariable(int reqId, OrbisNpId* npId, s32* slotIds,
                                              s64* variables, int arrayLen, void* option);
s32 PS4_SYSV_ABI sceNpTusSetMultiSlotVariableAsync(int reqId, OrbisNpId* npId, s32* slotIds,
                                                   s64* variables, int arrayLen, void* option);
s32 PS4_SYSV_ABI
sceNpTusSetMultiSlotVariableVUser(int reqId, const OrbisNpTusVirtualUserId* targetVirtualUserId,
                                  s32* slotIds, s64* variables, int arrayLen, void* option);
s32 PS4_SYSV_ABI sceNpTusSetMultiSlotVariableVUserAsync(
    int reqId, const OrbisNpTusVirtualUserId* virtualUserId, s32* slotIds, const s64* variables,
    int arrayLen, void* option);
s32 PS4_SYSV_ABI sceNpTusWaitAsync(int reqId, int* result);

void RegisterLib(Core::Loader::SymbolsResolver* sym);
} // namespace Libraries::Np::NpTus