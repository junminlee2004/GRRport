// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cctype>
#include <cstring>
#include <mutex>
#include <random>
#include <string>
#include <string_view>

#include "common/logging/log.h"
#include "common/singleton.h"
#include "core/libraries/error_codes.h"
#include "core/libraries/kernel/kernel.h"
#include "core/libraries/kernel/process.h"
#include "core/libraries/net/net.h"
#include "core/libraries/net/net_util.h"
#include "core/libraries/np/np_error.h"
#include "core/libraries/np/np_handler/np_handler.h"
#include "core/libraries/np/np_signaling/np_signaling_state.h"
#include "core/libraries/np/np_signaling/np_signaling_transport.h"

namespace Libraries::Np::NpSignaling {

using Libraries::Net::sceNetNtohs;

namespace {} // namespace

SignalingMutexGuard::SignalingMutexGuard()
    : lock(NpHandler::GetInstance().GetSignalingState().mutex) {}

long long NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

s64 NowUs() {
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

std::string OnlineIdToString(const OrbisNpOnlineId& online_id_in) {
    std::string online_id(online_id_in.data, ORBIS_NP_ONLINEID_MAX_LENGTH);
    const auto nul = online_id.find('\0');
    if (nul != std::string::npos) {
        online_id.resize(nul);
    }
    return online_id;
}

OrbisNpId NpIdFromOnlineId(const OrbisNpOnlineId& online_id) {
    OrbisNpId npid{};
    npid.handle = online_id;
    return npid;
}

bool OnlineIdEqualsString(const OrbisNpOnlineId& online_id, std::string_view value) {
    return OnlineIdToString(online_id) == value;
}

CtxNpIdKey MakeCtxNpIdKey(s32 ctx_id, const OrbisNpId& npid) {
    CtxNpIdKey key{};
    key.ctx_id = ctx_id;
    key.npid = npid;
    return key;
}

s32 AllocateConnectionIdLocked() {
    if (NpHandler::GetInstance().GetSignalingState().connection_id_seed == 0) {
        std::random_device rd;
        const u32 rnd = static_cast<u32>(rd());
        NpHandler::GetInstance().GetSignalingState().connection_id_seed = (rnd / 0x4001u) & 0x7fffu;
        if (NpHandler::GetInstance().GetSignalingState().connection_id_seed == 0) {
            NpHandler::GetInstance().GetSignalingState().connection_id_seed = 1;
        }
    }
    for (int tried = 0; tried <= 0xffff; ++tried) {
        const u32 candidate = NpHandler::GetInstance().GetSignalingState().connection_id_seed;
        NpHandler::GetInstance().GetSignalingState().connection_id_seed =
            NpHandler::GetInstance().GetSignalingState().connection_id_seed + 1;
        if (NpHandler::GetInstance().GetSignalingState().connection_id_seed == 0 ||
            NpHandler::GetInstance().GetSignalingState().connection_id_seed > 0x7fff) {
            NpHandler::GetInstance().GetSignalingState().connection_id_seed = 1;
        }
        if (candidate != 0 && NpHandler::GetInstance().GetSignalingState().connections.find(
                                  static_cast<s32>(candidate)) ==
                                  NpHandler::GetInstance().GetSignalingState().connections.end()) {
            return static_cast<s32>(candidate);
        }
    }
    return -1;
}

void RemoveConnectionLocked(s32 conn_id) {
    const auto it = NpHandler::GetInstance().GetSignalingState().connections.find(conn_id);
    if (it == NpHandler::GetInstance().GetSignalingState().connections.end()) {
        return;
    }
    const auto map_key = MakeCtxNpIdKey(it->second.ctx_id, it->second.npid);
    auto key_it = NpHandler::GetInstance().GetSignalingState().npid_to_conn.find(map_key);
    if (key_it != NpHandler::GetInstance().GetSignalingState().npid_to_conn.end() &&
        key_it->second == conn_id) {
        NpHandler::GetInstance().GetSignalingState().npid_to_conn.erase(key_it);
    }
    NpHandler::GetInstance().GetSignalingState().connections.erase(it);
}

namespace {} // namespace

static void StageBasicCallbackLocked(const NpSignalingContext& ctx, s32 ctx_id, s32 conn_id,
                                     s32 event_type, s32 event_data) {
    if (!ctx.callback) {
        return;
    }
    QueuedDispatch dispatch;
    dispatch.fire_at = std::chrono::steady_clock::now();
    dispatch.delay_ms = 0;
    dispatch.ctx_id = ctx_id;
    dispatch.conn_id = conn_id;
    dispatch.event_type = static_cast<u32>(event_type);
    dispatch.error_code = static_cast<u32>(event_data);
    dispatch.callback = ctx.callback;
    dispatch.callback_arg = ctx.callback_arg;
    {
        std::lock_guard<std::mutex> dlock(
            NpHandler::GetInstance().GetSignalingState().dispatch_mutex);
        if (NpHandler::GetInstance().GetSignalingState().dispatch_stop) {
            return;
        }
        NpHandler::GetInstance().GetSignalingState().dispatch_queue.emplace(dispatch.fire_at,
                                                                            std::move(dispatch));
    }
    NpHandler::GetInstance().GetSignalingState().dispatch_cv.notify_all();
}

void DispatchConnectionEvent(s32 conn_id, s32 event_type, s32 event_data) {
    SignalingMutexGuard lock;
    const auto conn_it = NpHandler::GetInstance().GetSignalingState().connections.find(conn_id);
    if (conn_it == NpHandler::GetInstance().GetSignalingState().connections.end()) {
        return;
    }
    const s32 owner_ctx = conn_it->second.ctx_id;
    const auto ctx_it = NpHandler::GetInstance().GetSignalingState().contexts.find(owner_ctx);
    if (ctx_it != NpHandler::GetInstance().GetSignalingState().contexts.end() &&
        ctx_it->second.active) {
        StageBasicCallbackLocked(ctx_it->second, owner_ctx, conn_id, event_type, event_data);
    }
}

void DispatchPeerActivatedEvent(s32 conn_id) {
    SignalingMutexGuard lock;
    const auto conn_it = NpHandler::GetInstance().GetSignalingState().connections.find(conn_id);
    if (conn_it == NpHandler::GetInstance().GetSignalingState().connections.end()) {
        return;
    }
    const s32 owner_ctx = conn_it->second.ctx_id;
    const auto owner_it = NpHandler::GetInstance().GetSignalingState().contexts.find(owner_ctx);
    const OrbisNpId local_npid =
        owner_it != NpHandler::GetInstance().GetSignalingState().contexts.end()
            ? owner_it->second.owner_npid
            : OrbisNpId{};
    for (auto& [cid, ctx] : NpHandler::GetInstance().GetSignalingState().contexts) {
        if (cid == owner_ctx || !ctx.active) {
            continue;
        }
        if (std::memcmp(&ctx.owner_npid, &local_npid, sizeof(local_npid)) == 0) {
            StageBasicCallbackLocked(ctx, cid, conn_id, ORBIS_NP_SIGNALING_EVENT_PEER_ACTIVATED, 0);
        }
    }
}

} // namespace Libraries::Np::NpSignaling
