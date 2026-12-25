// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>

#include "common/types.h"
#include "core/libraries/np/np_types.h"
#include "core/libraries/system/userservice.h"

namespace Core::Loader {
class SymbolsResolver;
}

namespace Libraries::Np::NpUtility {

// ---- NpLookup ----
constexpr s32 ORBIS_NP_LOOKUP_MAX_CTX_NUM = 32;
constexpr s32 ORBIS_NP_LOOKUP_MAX_REQUEST_NUM = 32;

using OrbisNpLookupTitleCtxId = s32;
using OrbisNpLookupRequestId = s32;

constexpr s32 ORBIS_NP_WORD_FILTER_MAX_CTX_NUM = 32;
constexpr s32 ORBIS_NP_WORD_FILTER_MAX_REQUEST_NUM = 32;
constexpr s32 ORBIS_NP_WORD_FILTER_TITLE_CTX_ID_OFFSET = 0x01000000;
constexpr s32 ORBIS_NP_WORD_FILTER_REQUEST_ID_OFFSET = 0x02000000;
constexpr std::size_t ORBIS_NP_WORD_FILTER_COMMENT_MAX_LENGTH = 0x400;
constexpr s32 ORBIS_NP_WORD_FILTER_POLL_ASYNC_RET_FINISHED = 0;
constexpr s32 ORBIS_NP_WORD_FILTER_POLL_ASYNC_RET_RUNNING = 1;

using OrbisNpWordFilterTitleCtxId = s32;
using OrbisNpWordFilterRequestId = s32;

struct OrbisNpWordFilterCreateAsyncRequestParameter {
    u64 size;
    u64 cpuAffinityMask;
    s32 threadPriority;
    u8 padding[4];
};
static_assert(sizeof(OrbisNpWordFilterCreateAsyncRequestParameter) == 0x18);

s32 PS4_SYSV_ABI sceNpBandwidthTestGetStatus();
s32 PS4_SYSV_ABI sceNpBandwidthTestInitStart();
s32 PS4_SYSV_ABI sceNpBandwidthTestShutdown();
s32 PS4_SYSV_ABI sceNpLookupCreateRequest(OrbisNpLookupTitleCtxId titleCtxId);
s32 PS4_SYSV_ABI sceNpLookupCreateTitleCtx(const OrbisNpId* selfNpId);
s32 PS4_SYSV_ABI sceNpLookupDeleteRequest(OrbisNpLookupRequestId reqId);
s32 PS4_SYSV_ABI sceNpLookupDeleteTitleCtx(OrbisNpLookupTitleCtxId titleCtxId);
s32 PS4_SYSV_ABI sceNpLookupNpId(OrbisNpLookupRequestId reqId, const OrbisNpOnlineId* onlineId,
                                 OrbisNpId* npId, void* option);
s32 PS4_SYSV_ABI sceNpWordFilterAbortRequest(OrbisNpWordFilterRequestId reqId);
s32 PS4_SYSV_ABI sceNpWordFilterCensorComment(OrbisNpWordFilterRequestId reqId, const char* comment,
                                              void* option);
s32 PS4_SYSV_ABI
sceNpWordFilterCreateAsyncRequest(OrbisNpWordFilterTitleCtxId titleCtxId,
                                  const OrbisNpWordFilterCreateAsyncRequestParameter* param);
s32 PS4_SYSV_ABI sceNpWordFilterCreateRequest(OrbisNpWordFilterTitleCtxId titleCtxId);
s32 PS4_SYSV_ABI sceNpWordFilterCreateTitleCtx(const OrbisNpId* selfNpId);
s32 PS4_SYSV_ABI sceNpWordFilterDeleteRequest(OrbisNpWordFilterRequestId reqId);
s32 PS4_SYSV_ABI sceNpWordFilterDeleteTitleCtx(OrbisNpWordFilterTitleCtxId titleCtxId);
s32 PS4_SYSV_ABI sceNpWordFilterPollAsync(OrbisNpWordFilterRequestId reqId, s32* result);
s32 PS4_SYSV_ABI sceNpWordFilterSanitizeComment(OrbisNpWordFilterRequestId reqId,
                                                const char* comment, char* sanitizedComment,
                                                void* option);

void RegisterLib(Core::Loader::SymbolsResolver* sym);
} // namespace Libraries::Np::NpUtility
