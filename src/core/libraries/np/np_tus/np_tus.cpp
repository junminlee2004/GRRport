// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cstring>
#include <map>
#include <fmt/format.h>
#include "common/logging/log.h"
#include "core/libraries/error_codes.h"
#include "core/libraries/libs.h"
#include "core/libraries/np/np_error.h"
#include "core/libraries/np/np_handler/np_handler.h"
#include "core/libraries/np/np_manager.h"
#include "core/libraries/np/np_tus/np_tus.h"
#include "core/libraries/np/np_types.h"
#include "core/libraries/system/userservice.h"
#include "np_tus_ctx.h"

namespace Libraries::Np::NpTus {

// Installment state for the TUS blob-data
struct NpTusDataXfer {
    bool active = false;
    s32 slotId = -1;
    s64 accountId = 0;
    std::string virtualUser;
    std::vector<u8> sendBuf; // SetData: accumulated payload
    u64 totalSize = 0;       // SetData: totalSize from the first call
    std::vector<u8> info;    // SetData: info from the first call
    u64 recvOffset = 0;      // GetData: bytes already handed to the game

    bool SameTarget(s32 slot, s64 account, const std::string& vuser) const {
        return active && slotId == slot && accountId == account && virtualUser == vuser;
    }
    void Begin(s32 slot, s64 account, const std::string& vuser) {
        *this = NpTusDataXfer{};
        active = true;
        slotId = slot;
        accountId = account;
        virtualUser = vuser;
    }
};

struct NpTusRequest {
    int titleCtxId = 0;
    std::shared_ptr<TusRequestCtx> ctx;
    NpTusDataXfer xfer;
};

struct NpTusTitleContext {
    u32 serviceLabel = 0;
    OrbisNpId npId{};
};

constexpr size_t TusMaxTitleCtx = 32;
constexpr size_t TusMaxRequests = 256;
constexpr int TusMaxSlotsPerRequest = 64;
constexpr s32 TssMaxSlotId = 15;

static std::mutex g_mutex;
static std::map<int, NpTusTitleContext> g_title_ctxs;
static std::map<int, NpTusRequest> g_requests;

static int g_next_ctx_id = 1; // 0 stays invalid
static int g_next_req_id = 1;

s32 GetRequest(int requestId, NpTusRequest** out) {
    std::lock_guard lock(g_mutex);
    auto it = g_requests.find(requestId);
    if (it == g_requests.end()) {
        LOG_ERROR(Lib_NpTus, "Invalid requestId {}", requestId);
        return ORBIS_NP_COMMUNITY_ERROR_INVALID_ID;
    }
    *out = &it->second;
    return ORBIS_OK;
}
static s32 ResolveTus(int requestId, NpTusRequest** req_out, u32* svc_out, s32* uid_out,
                      std::string* selfNpId_out) {
    OrbisNpId selfNp{};
    {
        std::lock_guard lock(g_mutex);
        auto rit = g_requests.find(requestId);
        if (rit == g_requests.end()) {
            LOG_ERROR(Lib_NpTus, "Invalid requestId {}", requestId);
            return ORBIS_NP_COMMUNITY_ERROR_INVALID_ID;
        }
        auto cit = g_title_ctxs.find(rit->second.titleCtxId);
        if (cit == g_title_ctxs.end()) {
            LOG_ERROR(Lib_NpTus, " Invalid titleCtxId {} for request {}", rit->second.titleCtxId,
                      requestId);
            return ORBIS_NP_COMMUNITY_ERROR_INVALID_ID;
        }
        *req_out = &rit->second;
        *svc_out = cit->second.serviceLabel;
        selfNp = cit->second.npId;
    }
    *uid_out = Libraries::Np::NpHandler::GetInstance().GetUserIdByOnlineId(selfNp.handle);
    if (selfNpId_out) {
        *selfNpId_out = std::string(selfNp.handle.data);
    }
    return ORBIS_OK;
}

//***********************************
// Title context management functions
//***********************************
s32 PS4_SYSV_ABI sceNpTusCreateNpTitleCtx(OrbisNpServiceLabel serviceLabel, OrbisNpId* npId) {
    if (!npId) {
        LOG_ERROR(Lib_NpTus, "npId is null");
        return ORBIS_NP_COMMUNITY_ERROR_INSUFFICIENT_ARGUMENT;
    }
    if (serviceLabel == ORBIS_NP_INVALID_SERVICE_LABEL) {
        LOG_ERROR(Lib_NpTus, "Invalid serviceLabel {}", serviceLabel);
        return ORBIS_NP_COMMUNITY_ERROR_INVALID_ARGUMENT;
    }
    LOG_INFO(Lib_NpTus, "serviceLabel = {}, npId->data = {}", serviceLabel, npId->handle.data);

    std::lock_guard lock(g_mutex);
    if (g_title_ctxs.size() >= TusMaxTitleCtx) {
        LOG_ERROR(Lib_NpTus, "Max title contexts reached");
        return ORBIS_NP_COMMUNITY_ERROR_TOO_MANY_OBJECTS;
    }
    const int id = g_next_ctx_id++;
    NpTusTitleContext tc;
    tc.serviceLabel = serviceLabel;
    tc.npId = *npId;
    g_title_ctxs.emplace(id, tc);
    return id;
}

s32 PS4_SYSV_ABI sceNpTusDeleteNpTitleCtx(int ctxId) {
    LOG_INFO(Lib_NpTus, "ctxId = {}", ctxId);

    std::lock_guard lock(g_mutex);
    auto it = g_title_ctxs.find(ctxId);
    if (it == g_title_ctxs.end()) {
        LOG_ERROR(Lib_NpTus, "Invalid ctxId {}", ctxId);
        return ORBIS_NP_COMMUNITY_ERROR_INVALID_ID;
    }

    for (auto rit = g_requests.begin(); rit != g_requests.end();) {
        if (rit->second.titleCtxId == ctxId) {
            if (rit->second.ctx) {
                LOG_ERROR(Lib_NpTus, "Cannot delete title context {}: request {} is still active",
                          ctxId, rit->first);
                rit->second.ctx->SetResult(ORBIS_NP_COMMUNITY_ERROR_ABORTED);
            }
            rit = g_requests.erase(rit);
        } else {
            ++rit;
        }
    }
    g_title_ctxs.erase(it);
    return ORBIS_OK;
}

//***********************************
// Request management functions
//***********************************
s32 PS4_SYSV_ABI sceNpTusCreateRequest(int libCtxId) {
    LOG_INFO(Lib_NpTus, "libCtxId = {}", libCtxId);

    std::lock_guard lock(g_mutex);
    if (!g_title_ctxs.count(libCtxId)) {
        LOG_ERROR(Lib_NpTus, "Invalid libCtxId {}", libCtxId);
        return ORBIS_NP_COMMUNITY_ERROR_INVALID_ID;
    }
    if (g_requests.size() >= TusMaxRequests) {
        LOG_ERROR(Lib_NpTus, "Max requests reached");
        return ORBIS_NP_COMMUNITY_ERROR_TOO_MANY_OBJECTS;
    }
    const int id = g_next_req_id++;
    NpTusRequest r;
    r.titleCtxId = libCtxId;
    g_requests.emplace(id, std::move(r));
    return id;
}

s32 PS4_SYSV_ABI sceNpTusDeleteRequest(int requestId) {
    LOG_INFO(Lib_NpTus, "requestId = {:#x}", requestId);

    std::lock_guard lock(g_mutex);
    auto it = g_requests.find(requestId);
    if (it == g_requests.end()) {
        LOG_ERROR(Lib_NpTus, "Invalid requestId {}", requestId);
        return ORBIS_NP_COMMUNITY_ERROR_INVALID_ID;
    }
    if (it->second.ctx) {
        if (!it->second.ctx->HasResult()) {
            LOG_INFO(Lib_NpTus, "request {} still in flight, aborting it", requestId);
        }
        it->second.ctx->SetResult(ORBIS_NP_COMMUNITY_ERROR_ABORTED);
    }
    g_requests.erase(it);
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceNpTusWaitAsync(int reqId, int* result) {
    LOG_INFO(Lib_NpTus, "reqId = {:#x}", reqId);

    std::shared_ptr<TusRequestCtx> ctx;
    {
        std::lock_guard glock(g_mutex);
        auto it = g_requests.find(reqId);
        if (it == g_requests.end()) {
            LOG_ERROR(Lib_NpTus, "Invalid requestId {}", reqId);
            return ORBIS_NP_COMMUNITY_ERROR_INVALID_ID;
        }
        ctx = it->second.ctx;
    }

    if (!ctx) {
        LOG_ERROR(Lib_NpTus, "request not started");
        return ORBIS_NP_COMMUNITY_ERROR_INVALID_ARGUMENT;
    }

    std::unique_lock lock(ctx->mutex);
    ctx->cv.wait(lock, [&] { return ctx->result.has_value(); });
    const s32 res = *ctx->result;
    if (result) {
        *result = res;
    }
    if (res < 0) {
        LOG_ERROR(Lib_NpTus, "reqId = {:#x} finished with error {:#x}", reqId,
                  static_cast<u32>(res));
    } else {
        LOG_DEBUG(Lib_NpTus, "reqId = {:#x} finished, result = {}", reqId, res);
    }
    return ORBIS_OK;
}

//***********************************
// TUS functions
//***********************************
s32 PS4_SYSV_ABI sceNpTusGetMultiSlotVariableAsync(int reqId, OrbisNpId* npId, s32* slotIds,
                                                   OrbisNpTusVariable* variableArray,
                                                   u64 variablesSize, int arrayLen, void* option) {
    LOG_INFO(Lib_NpTus,
             "reqId = {}, npId = {}, slotIds = {}, variableArray = {}, variablesSize = {}, "
             "arrayLen = {}, option = {}",
             reqId, npId ? npId->handle.data : "", fmt::ptr(slotIds), fmt::ptr(variableArray),
             variablesSize, arrayLen, fmt::ptr(option));
    if (!slotIds || !variableArray) {
        LOG_ERROR(Lib_NpTus, "insufficient argument");
        return ORBIS_NP_COMMUNITY_ERROR_INSUFFICIENT_ARGUMENT;
    }
    if (arrayLen < 1 || option) {
        LOG_ERROR(Lib_NpTus, "Invalid argument");
        return ORBIS_NP_COMMUNITY_ERROR_INVALID_ARGUMENT;
    }
    if (arrayLen > TusMaxSlotsPerRequest) {
        LOG_ERROR(Lib_NpTus, "Too many slots requested: {}", arrayLen);
        return ORBIS_NP_COMMUNITY_ERROR_TOO_MANY_SLOTID;
    }
    if (std::any_of(slotIds, slotIds + arrayLen, [](s32 id) { return id < 0; })) {
        LOG_ERROR(Lib_NpTus, "Invalid slot ID found");
        return ORBIS_NP_COMMUNITY_ERROR_INVALID_ARGUMENT;
    }
    if (variablesSize != static_cast<u64>(arrayLen) * sizeof(OrbisNpTusVariable)) {
        LOG_ERROR(Lib_NpTus,
                  "size mismatch: variablesSize={} but arrayLen {} * sizeof(OrbisNpTusVariable)={}",
                  variablesSize, arrayLen, static_cast<u64>(arrayLen) * sizeof(OrbisNpTusVariable));
        return ORBIS_NP_COMMUNITY_ERROR_INVALID_ALIGNMENT;
    }

    NpTusRequest* req = nullptr;
    u32 svc = 0;
    s32 uid = -1;
    std::string self;
    if (auto ret = ResolveTus(reqId, &req, &svc, &uid, &self); ret < 0) {
        return ret;
    }
    const std::string owner =
        (npId && npId->handle.data[0]) ? std::string(npId->handle.data) : self;
    std::vector<s32> slots(slotIds, slotIds + arrayLen);
    const int n = arrayLen;
    auto ctx = std::make_shared<TusRequestCtx>();
    req->ctx = ctx;
    s32 submit = Libraries::Np::NpHandler::GetInstance().TusGetMultiSlotVariable(
        uid, static_cast<s32>(svc), owner, std::string(), slots, variableArray, static_cast<u64>(n),
        ctx);
    if (submit < 0) {
        return submit;
    }
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceNpTusGetMultiSlotVariable(int reqId, OrbisNpId* npId, s32* slotIds,
                                              OrbisNpTusVariable* variableArray, u64 variablesSize,
                                              int arrayLen, void* option) {
    auto ret = sceNpTusGetMultiSlotVariableAsync(reqId, npId, slotIds, variableArray, variablesSize,
                                                 arrayLen, option);
    if (ret < 0) {
        return ret;
    }

    if (auto wait = sceNpTusWaitAsync(reqId, &ret); wait < 0) {
        return wait;
    }

    return ret;
}

s32 PS4_SYSV_ABI sceNpTusSetMultiSlotVariableAsync(int reqId, OrbisNpId* npId, s32* slotIds,
                                                   s64* variables, int arrayLen, void* option) {
    LOG_INFO(Lib_NpTus,
             "reqId = {}, npId = {}, slotIds = {}, variables = {}, arrayLen = {}, option = {}",
             reqId, npId ? npId->handle.data : "", fmt::ptr(slotIds), fmt::ptr(variables), arrayLen,
             fmt::ptr(option));

    if (!slotIds || !variables) {
        LOG_ERROR(Lib_NpTus, "insufficient argument");
        return ORBIS_NP_COMMUNITY_ERROR_INSUFFICIENT_ARGUMENT;
    }
    if (arrayLen < 1 || option) {
        LOG_ERROR(Lib_NpTus, "Invalid argument");
        return ORBIS_NP_COMMUNITY_ERROR_INVALID_ARGUMENT;
    }
    if (arrayLen > TusMaxSlotsPerRequest) {
        LOG_ERROR(Lib_NpTus, "Too many slots requested: {}", arrayLen);
        return ORBIS_NP_COMMUNITY_ERROR_TOO_MANY_SLOTID;
    }
    if (std::any_of(slotIds, slotIds + arrayLen, [](s32 id) { return id < 0; })) {
        LOG_ERROR(Lib_NpTus, "Invalid slot ID found");
        return ORBIS_NP_COMMUNITY_ERROR_INVALID_ARGUMENT;
    }

    NpTusRequest* req = nullptr;
    u32 svc = 0;
    s32 uid = -1;
    std::string self;
    if (auto ret = ResolveTus(reqId, &req, &svc, &uid, &self); ret < 0) {
        return ret;
    }
    const std::string owner =
        (npId && npId->handle.data[0]) ? std::string(npId->handle.data) : self;
    std::vector<s32> slots(slotIds, slotIds + arrayLen);
    std::vector<s64> vals(variables, variables + arrayLen);
    auto ctx = std::make_shared<TusRequestCtx>();
    req->ctx = ctx;
    s32 submit = Libraries::Np::NpHandler::GetInstance().TusSetMultiSlotVariable(
        uid, static_cast<s32>(svc), owner, std::string(), slots, vals, ctx);
    if (submit < 0) {
        return submit;
    }

    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceNpTusSetMultiSlotVariable(int reqId, OrbisNpId* npId, s32* slotIds,
                                              s64* variables, int arrayLen, void* option) {
    auto ret = sceNpTusSetMultiSlotVariableAsync(reqId, npId, slotIds, variables, arrayLen, option);
    if (ret < 0) {
        return ret;
    }
    if (auto wait = sceNpTusWaitAsync(reqId, &ret); wait < 0) {
        return wait;
    }
    return ret;
}

s32 PS4_SYSV_ABI sceNpTusSetMultiSlotVariableVUserAsync(
    int reqId, const OrbisNpTusVirtualUserId* virtualUserId, s32* slotIds, const s64* variables,
    int arrayLen, void* option) {
    LOG_INFO(Lib_NpTus,
             "reqId = {}, virtualUserId = {}, slotIds = {}, variables = {}, arrayLen = {}, "
             "option = {}",
             reqId, virtualUserId ? virtualUserId->data : "", fmt::ptr(slotIds),
             fmt::ptr(variables), arrayLen, fmt::ptr(option));
    if (!virtualUserId || !slotIds || !variables) {
        LOG_ERROR(Lib_NpTus, "insufficient argument");
        return ORBIS_NP_COMMUNITY_ERROR_INSUFFICIENT_ARGUMENT;
    }
    if (arrayLen < 1 || option) {
        LOG_ERROR(Lib_NpTus, "Invalid argument");
        return ORBIS_NP_COMMUNITY_ERROR_INVALID_ARGUMENT;
    }
    if (arrayLen > TusMaxSlotsPerRequest) {
        LOG_ERROR(Lib_NpTus, "Too many slots requested: {}", arrayLen);
        return ORBIS_NP_COMMUNITY_ERROR_TOO_MANY_SLOTID;
    }
    if (std::any_of(slotIds, slotIds + arrayLen, [](s32 id) { return id < 0; })) {
        LOG_ERROR(Lib_NpTus, "Invalid slot ID found");
        return ORBIS_NP_COMMUNITY_ERROR_INVALID_ARGUMENT;
    }
    const std::string virtualUser(virtualUserId->data,
                                  strnlen(virtualUserId->data, sizeof(virtualUserId->data)));
    if (virtualUser.empty()) {
        LOG_ERROR(Lib_NpTus, "Invalid virtual user ID");
        return ORBIS_NP_COMMUNITY_ERROR_INVALID_ARGUMENT;
    }

    NpTusRequest* req = nullptr;
    u32 svc = 0;
    s32 uid = -1;
    std::string self;
    if (auto ret = ResolveTus(reqId, &req, &svc, &uid, &self); ret < 0) {
        return ret;
    }
    std::vector<s32> slots(slotIds, slotIds + arrayLen);
    std::vector<s64> values(variables, variables + arrayLen);
    auto ctx = std::make_shared<TusRequestCtx>();
    req->ctx = ctx;
    s32 submit = Libraries::Np::NpHandler::GetInstance().TusSetMultiSlotVariable(
        uid, static_cast<s32>(svc), /*ownerNpId=*/std::string(), virtualUser, slots, values, ctx);
    if (submit < 0) {
        return submit;
    }
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI
sceNpTusSetMultiSlotVariableVUser(int reqId, const OrbisNpTusVirtualUserId* targetVirtualUserId,
                                  s32* slotIds, s64* variables, int arrayLen, void* option) {
    auto ret = sceNpTusSetMultiSlotVariableVUserAsync(reqId, targetVirtualUserId, slotIds,
                                                      variables, arrayLen, option);
    if (ret < 0) {
        return ret;
    }

    if (auto wait = sceNpTusWaitAsync(reqId, &ret); wait < 0) {
        return wait;
    }

    return ret;
}

s32 PS4_SYSV_ABI sceNpTusGetDataAsync(int reqId, const OrbisNpId* targetNpId, s32 slotId,
                                      OrbisNpTusDataStatus* dataStatus, u64 dataStatusSize,
                                      void* data, u64 recvSize, void* option) {
    LOG_INFO(Lib_NpTus,
             "reqId = {}, targetNpId = {}, slotId = {}, dataStatus = {}, dataStatusSize = {}, "
             "data = {}, recvSize = {}, option = {}",
             reqId, targetNpId ? targetNpId->handle.data : "", slotId, fmt::ptr(dataStatus),
             dataStatusSize, fmt::ptr(data), recvSize, fmt::ptr(option));
    if (option) {
        LOG_ERROR(Lib_NpTus, "invalid argument");
        return ORBIS_NP_COMMUNITY_ERROR_INVALID_ARGUMENT;
    }
    if (!dataStatus || dataStatusSize == 0) {
        LOG_ERROR(Lib_NpTus, "insufficient argument");
        return ORBIS_NP_COMMUNITY_ERROR_INSUFFICIENT_ARGUMENT;
    }
    if (slotId < 0) {
        LOG_ERROR(Lib_NpTus, "invalid slotId");
        return ORBIS_NP_COMMUNITY_ERROR_INVALID_ARGUMENT;
    }

    NpTusRequest* req = nullptr;
    u32 svc = 0;
    s32 uid = -1;
    std::string self;
    if (auto ret = ResolveTus(reqId, &req, &svc, &uid, &self); ret < 0) {
        return ret;
    }
    const std::string owner =
        (targetNpId && targetNpId->handle.data[0]) ? std::string(targetNpId->handle.data) : self;

    u64 offset = 0;
    {
        std::lock_guard lock(g_mutex);
        if (!req->xfer.SameTarget(slotId, 0, owner)) {
            req->xfer.Begin(slotId, 0, owner);
        }
        offset = req->xfer.recvOffset;
        if (data) {
            req->xfer.recvOffset += recvSize;
        }
    }

    auto ctx = std::make_shared<TusRequestCtx>();
    req->ctx = ctx;
    s32 submit = Libraries::Np::NpHandler::GetInstance().TusGetData(
        uid, static_cast<s32>(svc), owner, /*virtualUser=*/std::string(), /*ownerAccountId=*/0,
        slotId, /*statusAOut=*/nullptr, dataStatusSize, data, data ? recvSize : 0, offset, ctx,
        /*statusOut=*/dataStatus);
    if (submit < 0) {
        return submit;
    }
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceNpTusGetDataVUserAsync(int reqId,
                                           const OrbisNpTusVirtualUserId* targetVirtualUserId,
                                           s32 slotId, OrbisNpTusDataStatus* dataStatus,
                                           u64 dataStatusSize, void* data, u64 recvSize,
                                           void* option) {
    LOG_INFO(Lib_NpTus,
             "reqId = {}, targetVirtualUserId = {}, slotId = {}, dataStatus = {}, "
             "dataStatusSize = {}, data = {}, recvSize = {}, option = {}",
             reqId, targetVirtualUserId ? targetVirtualUserId->data : "", slotId,
             fmt::ptr(dataStatus), dataStatusSize, fmt::ptr(data), recvSize, fmt::ptr(option));
    if (option) {
        LOG_ERROR(Lib_NpTus, "invalid argument");
        return ORBIS_NP_COMMUNITY_ERROR_INVALID_ARGUMENT;
    }
    if (!targetVirtualUserId || !dataStatus || dataStatusSize == 0) {
        LOG_ERROR(Lib_NpTus, "insufficient argument");
        return ORBIS_NP_COMMUNITY_ERROR_INSUFFICIENT_ARGUMENT;
    }
    if (slotId < 0) {
        LOG_ERROR(Lib_NpTus, "invalid slotId");
        return ORBIS_NP_COMMUNITY_ERROR_INVALID_ARGUMENT;
    }
    const std::string virtualUser(
        targetVirtualUserId->data,
        strnlen(targetVirtualUserId->data, sizeof(targetVirtualUserId->data)));
    if (virtualUser.empty()) {
        LOG_ERROR(Lib_NpTus, "invalid vuser");
        return ORBIS_NP_COMMUNITY_ERROR_INVALID_ARGUMENT;
    }

    NpTusRequest* req = nullptr;
    u32 svc = 0;
    s32 uid = -1;
    std::string self;
    if (auto ret = ResolveTus(reqId, &req, &svc, &uid, &self); ret < 0) {
        return ret;
    }

    u64 offset = 0;
    {
        std::lock_guard lock(g_mutex);
        if (!req->xfer.SameTarget(slotId, 0, virtualUser)) {
            req->xfer.Begin(slotId, 0, virtualUser);
        }
        offset = req->xfer.recvOffset;
        if (data) {
            req->xfer.recvOffset += recvSize;
        }
    }

    auto ctx = std::make_shared<TusRequestCtx>();
    req->ctx = ctx;
    s32 submit = Libraries::Np::NpHandler::GetInstance().TusGetData(
        uid, static_cast<s32>(svc), /*ownerNpId=*/std::string(), virtualUser, /*ownerAccountId=*/0,
        slotId, /*statusAOut=*/nullptr, dataStatusSize, data, data ? recvSize : 0, offset, ctx,
        /*statusOut=*/dataStatus);
    if (submit < 0) {
        return submit;
    }
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceNpTusSetDataAsync(int reqId, const OrbisNpId* targetNpId, s32 slotId,
                                      u64 totalSize, u64 sendSize, const void* data,
                                      const OrbisNpTusDataInfo* info, u64 infoStructSize,
                                      const OrbisNpId* isLastChangedAuthor,
                                      const Libraries::Rtc::OrbisRtcTick* isLastChangedDate,
                                      void* option) {
    LOG_INFO(Lib_NpTus,
             "reqId = {}, targetNpId = {}, slotId = {}, totalSize = {}, sendSize = {}, data = {}, "
             "info = {}, infoStructSize = {}, option = {}",
             reqId, targetNpId ? targetNpId->handle.data : "", slotId, totalSize, sendSize,
             fmt::ptr(data), fmt::ptr(info), infoStructSize, fmt::ptr(option));
    if (option) {
        LOG_ERROR(Lib_NpTus, "Invalid argument");
        return ORBIS_NP_COMMUNITY_ERROR_INVALID_ARGUMENT;
    }
    if (!data || sendSize == 0) {
        LOG_ERROR(Lib_NpTus, "insufficient argument");
        return ORBIS_NP_COMMUNITY_ERROR_INSUFFICIENT_ARGUMENT;
    }
    if (slotId < 0 || sendSize > totalSize) {
        LOG_ERROR(Lib_NpTus, "Invalid argument");
        return ORBIS_NP_COMMUNITY_ERROR_INVALID_ARGUMENT;
    }

    NpTusRequest* req = nullptr;
    u32 svc = 0;
    s32 uid = -1;
    std::string self;
    if (auto ret = ResolveTus(reqId, &req, &svc, &uid, &self); ret < 0) {
        return ret;
    }
    const std::string owner =
        (targetNpId && targetNpId->handle.data[0]) ? std::string(targetNpId->handle.data) : self;

    std::vector<u8> blob;
    std::vector<u8> infoBytes;
    bool complete = false;
    {
        std::lock_guard lock(g_mutex);
        auto& x = req->xfer;
        if (!x.SameTarget(slotId, 0, owner)) {
            x.Begin(slotId, 0, owner);
            x.totalSize = totalSize;
            x.sendBuf.reserve(totalSize);
            if (info && infoStructSize >= sizeof(OrbisNpTusDataInfo)) {
                const u64 n = std::min<u64>(info->size, sizeof(info->data));
                x.info.assign(info->data, info->data + n);
            }
        }
        const u8* src = static_cast<const u8*>(data);
        x.sendBuf.insert(x.sendBuf.end(), src, src + sendSize);
        if (x.sendBuf.size() >= x.totalSize) {
            blob = x.sendBuf;
            infoBytes = x.info;
            complete = true;
            x = NpTusDataXfer{};
        }
    }

    auto ctx = std::make_shared<TusRequestCtx>();
    req->ctx = ctx;
    if (!complete) {
        ctx->SetResult(ORBIS_OK);
        return ORBIS_OK;
    }
    const bool hasAuthorCheck = isLastChangedAuthor != nullptr;
    const bool hasDateCheck = isLastChangedDate != nullptr;
    const std::string authorNpId =
        hasAuthorCheck ? std::string(isLastChangedAuthor->handle.data) : std::string();
    s32 submit = Libraries::Np::NpHandler::GetInstance().TusSetData(
        uid, static_cast<s32>(svc), owner, /*virtualUser=*/std::string(), /*ownerAccountId=*/0,
        slotId, blob, infoBytes, hasAuthorCheck, /*isLastChangedAuthor=*/0, authorNpId,
        hasDateCheck, hasDateCheck ? isLastChangedDate->tick : 0, ctx);
    if (submit < 0) {
        return submit;
    }
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceNpTusSetDataVUserAsync(int reqId,
                                           const OrbisNpTusVirtualUserId* targetVirtualUserId,
                                           s32 slotId, u64 totalSize, u64 sendSize,
                                           const void* data, const OrbisNpTusDataInfo* info,
                                           u64 infoStructSize, const OrbisNpId* isLastChangedAuthor,
                                           const Libraries::Rtc::OrbisRtcTick* isLastChangedDate,
                                           void* option) {
    LOG_INFO(Lib_NpTus,
             "reqId = {}, targetVirtualUserId = {}, slotId = {}, totalSize = {}, sendSize = {}, "
             "data = {}, info = {}, infoStructSize = {}, option = {}",
             reqId, targetVirtualUserId ? targetVirtualUserId->data : "", slotId, totalSize,
             sendSize, fmt::ptr(data), fmt::ptr(info), infoStructSize, fmt::ptr(option));
    if (option) {
        LOG_ERROR(Lib_NpTus, "Invalid argument");
        return ORBIS_NP_COMMUNITY_ERROR_INVALID_ARGUMENT;
    }
    if (!targetVirtualUserId || !data || sendSize == 0) {
        LOG_ERROR(Lib_NpTus, "insufficient argument");
        return ORBIS_NP_COMMUNITY_ERROR_INSUFFICIENT_ARGUMENT;
    }
    if (slotId < 0 || sendSize > totalSize) {
        LOG_ERROR(Lib_NpTus, "Invalid argument");
        return ORBIS_NP_COMMUNITY_ERROR_INVALID_ARGUMENT;
    }
    const std::string virtualUser(
        targetVirtualUserId->data,
        strnlen(targetVirtualUserId->data, sizeof(targetVirtualUserId->data)));
    if (virtualUser.empty()) {
        LOG_ERROR(Lib_NpTus, "Invalid vuser");
        return ORBIS_NP_COMMUNITY_ERROR_INVALID_ARGUMENT;
    }

    NpTusRequest* req = nullptr;
    u32 svc = 0;
    s32 uid = -1;
    std::string self;
    if (auto ret = ResolveTus(reqId, &req, &svc, &uid, &self); ret < 0) {
        return ret;
    }

    std::vector<u8> blob;
    std::vector<u8> infoBytes;
    bool complete = false;
    {
        std::lock_guard lock(g_mutex);
        auto& x = req->xfer;
        if (!x.SameTarget(slotId, 0, virtualUser)) {
            x.Begin(slotId, 0, virtualUser);
            x.totalSize = totalSize;
            x.sendBuf.reserve(totalSize);
            if (info && infoStructSize >= sizeof(OrbisNpTusDataInfo)) {
                const u64 n = std::min<u64>(info->size, sizeof(info->data));
                x.info.assign(info->data, info->data + n);
            }
        }
        const u8* src = static_cast<const u8*>(data);
        x.sendBuf.insert(x.sendBuf.end(), src, src + sendSize);
        if (x.sendBuf.size() >= x.totalSize) {
            blob = x.sendBuf;
            infoBytes = x.info;
            complete = true;
            x = NpTusDataXfer{};
        }
    }

    auto ctx = std::make_shared<TusRequestCtx>();
    req->ctx = ctx;
    if (!complete) {
        ctx->SetResult(ORBIS_OK);
        return ORBIS_OK;
    }

    const bool hasAuthorCheck = isLastChangedAuthor != nullptr;
    const bool hasDateCheck = isLastChangedDate != nullptr;
    const std::string authorNpId =
        hasAuthorCheck ? std::string(isLastChangedAuthor->handle.data) : std::string();
    s32 submit = Libraries::Np::NpHandler::GetInstance().TusSetData(
        uid, static_cast<s32>(svc), /*ownerNpId=*/std::string(), virtualUser, /*ownerAccountId=*/0,
        slotId, blob, infoBytes, hasAuthorCheck, /*isLastChangedAuthor=*/0, authorNpId,
        hasDateCheck, hasDateCheck ? isLastChangedDate->tick : 0, ctx);
    if (submit < 0) {
        return submit;
    }
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceNpTusGetData(int reqId, const OrbisNpId* targetNpId, s32 slotId,
                                 OrbisNpTusDataStatus* dataStatus, u64 dataStatusSize, void* data,
                                 u64 recvSize, void* option) {
    auto ret = sceNpTusGetDataAsync(reqId, targetNpId, slotId, dataStatus, dataStatusSize, data,
                                    recvSize, option);
    if (ret < 0) {
        return ret;
    }
    // Returns the size of the received data (>= 0).
    if (auto wait = sceNpTusWaitAsync(reqId, &ret); wait < 0) {
        return wait;
    }
    return ret;
}

s32 PS4_SYSV_ABI sceNpTusGetDataVUser(int reqId, const OrbisNpTusVirtualUserId* targetVirtualUserId,
                                      s32 slotId, OrbisNpTusDataStatus* dataStatus,
                                      u64 dataStatusSize, void* data, u64 recvSize, void* option) {
    auto ret = sceNpTusGetDataVUserAsync(reqId, targetVirtualUserId, slotId, dataStatus,
                                         dataStatusSize, data, recvSize, option);
    if (ret < 0) {
        return ret;
    }
    if (auto wait = sceNpTusWaitAsync(reqId, &ret); wait < 0) {
        return wait;
    }
    return ret;
}

s32 PS4_SYSV_ABI sceNpTusSetData(int reqId, const OrbisNpId* targetNpId, s32 slotId, u64 totalSize,
                                 u64 sendSize, const void* data, const OrbisNpTusDataInfo* info,
                                 u64 infoStructSize, const OrbisNpId* isLastChangedAuthor,
                                 const Libraries::Rtc::OrbisRtcTick* isLastChangedDate,
                                 void* option) {
    auto ret = sceNpTusSetDataAsync(reqId, targetNpId, slotId, totalSize, sendSize, data, info,
                                    infoStructSize, isLastChangedAuthor, isLastChangedDate, option);
    if (ret < 0) {
        return ret;
    }
    // Returns 0 on normal termination.
    if (auto wait = sceNpTusWaitAsync(reqId, &ret); wait < 0) {
        return wait;
    }
    return ret;
}

s32 PS4_SYSV_ABI sceNpTusSetDataVUser(int reqId, const OrbisNpTusVirtualUserId* targetVirtualUserId,
                                      s32 slotId, u64 totalSize, u64 sendSize, const void* data,
                                      const OrbisNpTusDataInfo* info, u64 infoStructSize,
                                      const OrbisNpId* isLastChangedAuthor,
                                      const Libraries::Rtc::OrbisRtcTick* isLastChangedDate,
                                      void* option) {
    auto ret = sceNpTusSetDataVUserAsync(reqId, targetVirtualUserId, slotId, totalSize, sendSize,
                                         data, info, infoStructSize, isLastChangedAuthor,
                                         isLastChangedDate, option);
    if (ret < 0) {
        return ret;
    }
    if (auto wait = sceNpTusWaitAsync(reqId, &ret); wait < 0) {
        return wait;
    }
    return ret;
}

s32 PS4_SYSV_ABI sceNpTusGetMultiSlotVariableVUser(
    int reqId, const OrbisNpTusVirtualUserId* targetVirtualUserId, s32* slotIds,
    OrbisNpTusVariable* variableArray, u64 variableArraySize, int arrayLen, void* option) {
    auto ret = sceNpTusGetMultiSlotVariableVUserAsync(
        reqId, targetVirtualUserId, slotIds, variableArray, variableArraySize, arrayLen, option);
    if (ret < 0) {
        return ret;
    }
    // Returns the number of variables read (>= 0).
    if (auto wait = sceNpTusWaitAsync(reqId, &ret); wait < 0) {
        return wait;
    }
    return ret;
}

s32 PS4_SYSV_ABI sceNpTusGetMultiSlotVariableVUserAsync(
    int reqId, const OrbisNpTusVirtualUserId* targetVirtualUserId, s32* slotIds,
    OrbisNpTusVariable* variableArray, u64 variableArraySize, int arrayLen, void* option) {
    LOG_INFO(Lib_NpTus,
             "reqId = {}, targetVirtualUserId = {}, slotIds = {}, variableArray = {}, "
             "variableArraySize = {}, arrayLen = {}, option = {}",
             reqId, targetVirtualUserId ? targetVirtualUserId->data : "", fmt::ptr(slotIds),
             fmt::ptr(variableArray), variableArraySize, arrayLen, fmt::ptr(option));
    if (!targetVirtualUserId || !slotIds || !variableArray || arrayLen < 1) {
        LOG_ERROR(Lib_NpTus, "insufficient argument");
        return ORBIS_NP_COMMUNITY_ERROR_INSUFFICIENT_ARGUMENT;
    }
    if (option) {
        LOG_ERROR(Lib_NpTus, "invalid argument");
        return ORBIS_NP_COMMUNITY_ERROR_INVALID_ARGUMENT;
    }
    if (arrayLen > TusMaxSlotsPerRequest) {
        LOG_ERROR(Lib_NpTus, "too many slots: arrayLen={} (max {})", arrayLen,
                  TusMaxSlotsPerRequest);
        return ORBIS_NP_COMMUNITY_ERROR_TOO_MANY_SLOTID;
    }
    if (std::any_of(slotIds, slotIds + arrayLen, [](s32 id) { return id < 0; })) {
        LOG_ERROR(Lib_NpTus, "invalid argument");
        return ORBIS_NP_COMMUNITY_ERROR_INVALID_ARGUMENT;
    }
    if (variableArraySize != static_cast<u64>(arrayLen) * sizeof(OrbisNpTusVariable)) {
        LOG_ERROR(
            Lib_NpTus,
            "size mismatch: variableArraySize={} but arrayLen {} * sizeof(OrbisNpTusVariable)={}",
            variableArraySize, arrayLen, static_cast<u64>(arrayLen) * sizeof(OrbisNpTusVariable));
        return ORBIS_NP_COMMUNITY_ERROR_INVALID_ALIGNMENT;
    }
    const std::string virtualUser(
        targetVirtualUserId->data,
        strnlen(targetVirtualUserId->data, sizeof(targetVirtualUserId->data)));
    if (virtualUser.empty()) {
        LOG_ERROR(Lib_NpTus, "invalid argument");
        return ORBIS_NP_COMMUNITY_ERROR_INVALID_ARGUMENT;
    }

    NpTusRequest* req = nullptr;
    u32 svc = 0;
    s32 uid = -1;
    std::string self;
    if (auto ret = ResolveTus(reqId, &req, &svc, &uid, &self); ret < 0) {
        return ret;
    }
    std::vector<s32> slots(slotIds, slotIds + arrayLen);
    auto ctx = std::make_shared<TusRequestCtx>();
    req->ctx = ctx;
    s32 submit = Libraries::Np::NpHandler::GetInstance().TusGetMultiSlotVariable(
        uid, static_cast<s32>(svc), /*ownerNpId=*/std::string(), virtualUser, slots,
        /*variablesOut=*/variableArray, static_cast<u64>(arrayLen), ctx,
        /*variablesAOut=*/nullptr, /*ownerAccountId=*/0);
    if (submit < 0) {
        return submit;
    }
    return ORBIS_OK;
}

//***********************************
// TSS functions
//***********************************
s32 PS4_SYSV_ABI sceNpTssGetDataAsync(int reqId, s32 slotId, OrbisNpTssDataStatus* dataStatus,
                                      u64 dataStatusSize, void* data, u64 recvSize,
                                      OrbisNpTssGetDataOptParam* option) {
    LOG_INFO(Lib_NpTus,
             "reqId = {:#x}, slotId = {}, dataStatus = {}, dataStatusSize = {}, data = {}, "
             "recvSize = {}, option = {}",
             reqId, slotId, fmt::ptr(dataStatus), dataStatusSize, fmt::ptr(data), recvSize,
             fmt::ptr(option));
    if (!dataStatus) {
        LOG_ERROR(Lib_NpTus, "insufficient argument: dataStatus is NULL");
        return ORBIS_NP_COMMUNITY_ERROR_INSUFFICIENT_ARGUMENT;
    }
    if (dataStatusSize != sizeof(OrbisNpTssDataStatus)) {
        LOG_ERROR(Lib_NpTus, "size mismatch: dataStatusSize={} but sizeof(OrbisNpTssDataStatus)={}",
                  dataStatusSize, sizeof(OrbisNpTssDataStatus));
        return ORBIS_NP_COMMUNITY_ERROR_INVALID_ALIGNMENT;
    }
    if (slotId < 0 || slotId > TssMaxSlotId) {
        LOG_ERROR(Lib_NpTus, "invalid slot id {} (valid 0-{})", slotId, TssMaxSlotId);
        return ORBIS_NP_COMMUNITY_ERROR_INVALID_ARGUMENT;
    }

    bool hasOffset = false, hasLastByte = false, hasIfParam = false;
    u64 offset = 0, lastByte = 0, ifLastModified = 0;
    s32 ifType = 0;
    if (option) {
        if (option->size != sizeof(OrbisNpTssGetDataOptParam)) {
            LOG_ERROR(Lib_NpTus,
                      "size mismatch: option->size={} but sizeof(OrbisNpTssGetDataOptParam)={}",
                      option->size, sizeof(OrbisNpTssGetDataOptParam));
            return ORBIS_NP_COMMUNITY_ERROR_INVALID_ALIGNMENT;
        }
        if (option->offset) {
            hasOffset = true;
            offset = *option->offset;
        }
        if (option->lastByte) {
            hasLastByte = true;
            lastByte = *option->lastByte;
        }
        if (option->ifParam) {
            hasIfParam = true;
            ifType = static_cast<s32>(option->ifParam->ifType);
            ifLastModified = option->ifParam->lastModified.tick;
        }
    }

    NpTusRequest* req = nullptr;
    u32 svc = 0;
    s32 uid = -1;
    std::string self;
    if (auto ret = ResolveTus(reqId, &req, &svc, &uid, &self); ret < 0) {
        return ret;
    }

    u64 startOffset = offset;
    {
        std::lock_guard lock(g_mutex);
        if (!req->xfer.SameTarget(slotId, 0, std::string())) {
            req->xfer.Begin(slotId, 0, std::string());
        } else if (!hasOffset) {
            hasOffset = true;
            startOffset = req->xfer.recvOffset;
        }
        if (data) {
            req->xfer.recvOffset += recvSize;
        }
    }

    auto ctx = std::make_shared<TusRequestCtx>();
    req->ctx = ctx;
    s32 submit = Libraries::Np::NpHandler::GetInstance().TssGetData(
        uid, static_cast<s32>(svc), slotId, hasOffset, startOffset, hasLastByte, lastByte,
        hasIfParam, ifType, ifLastModified, dataStatus, data, data ? recvSize : 0, ctx);
    if (submit < 0) {
        return submit;
    }
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceNpTssGetData(int reqId, s32 slotId, OrbisNpTssDataStatus* dataStatus,
                                 u64 dataStatusSize, void* data, u64 recvSize,
                                 OrbisNpTssGetDataOptParam* option) {
    auto ret =
        sceNpTssGetDataAsync(reqId, slotId, dataStatus, dataStatusSize, data, recvSize, option);
    if (ret < 0) {
        return ret;
    }
    // Returns 0 on normal termination.
    if (auto wait = sceNpTusWaitAsync(reqId, &ret); wait < 0) {
        return wait;
    }
    return ret;
}

void RegisterLib(Core::Loader::SymbolsResolver* sym) {
    LIB_FUNCTION("-SUR+UoLS6c", "libSceNpTus", 1, "libSceNpTus", sceNpTssGetData);
    LIB_FUNCTION("BIkMmUfNKWM", "libSceNpTus", 1, "libSceNpTus", sceNpTusCreateNpTitleCtx);
    LIB_FUNCTION("3bh2aBvvmvM", "libSceNpTus", 1, "libSceNpTus", sceNpTusCreateRequest);
    LIB_FUNCTION("H3uq7x0sZOI", "libSceNpTus", 1, "libSceNpTus", sceNpTusDeleteNpTitleCtx);
    LIB_FUNCTION("CcIH40dYS88", "libSceNpTus", 1, "libSceNpTus", sceNpTusDeleteRequest);
    LIB_FUNCTION("XOzszO4ONWU", "libSceNpTus", 1, "libSceNpTus", sceNpTusGetData);
    LIB_FUNCTION("GQHCksS7aLs", "libSceNpTus", 1, "libSceNpTus", sceNpTusGetDataVUser);
    LIB_FUNCTION("F+eQlfcka98", "libSceNpTus", 1, "libSceNpTus", sceNpTusGetMultiSlotVariable);
    LIB_FUNCTION("uFxVYJEkcmc", "libSceNpTus", 1, "libSceNpTus", sceNpTusGetMultiSlotVariableVUser);
    LIB_FUNCTION("4NrufkNCkiE", "libSceNpTus", 1, "libSceNpTus", sceNpTusSetData);
    LIB_FUNCTION("+RhzSuuXwxo", "libSceNpTus", 1, "libSceNpTus", sceNpTusSetDataVUser);
    LIB_FUNCTION("c6aYoa47YgI", "libSceNpTus", 1, "libSceNpTus", sceNpTusSetMultiSlotVariable);
    LIB_FUNCTION("1Cz0hTJFyh4", "libSceNpTus", 1, "libSceNpTus", sceNpTusSetMultiSlotVariableVUser);
};

} // namespace Libraries::Np::NpTus