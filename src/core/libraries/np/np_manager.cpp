// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <cctype>
#include <deque>
#include <map>
#include <mutex>
#include <vector>

#include "common/elf_info.h"
#include "common/logging/log.h"
#include "core/libraries/error_codes.h"
#include "core/libraries/kernel/process.h"
#include "core/libraries/libs.h"
#include "core/libraries/np/np_error.h"
#include "core/libraries/np/np_handler/np_handler.h"
#include "core/libraries/np/np_manager.h"
#include "core/port_settings.h"
#include "core/recompiled/recompiled.h"
#include "core/tls.h"
#include "core/user_manager.h"
#include "core/user_settings.h"

namespace Libraries::Np::NpManager {

static bool g_shadnet_enabled = false;
static s32 g_firmware_version = -1;
static s32 g_active_requests = 0;
static std::mutex g_request_mutex;

static std::map<std::string, std::function<void()>> g_np_callbacks;
static std::mutex g_np_callbacks_mutex;
static std::mutex g_np_state_events_mutex;
static std::mutex g_np_state_callbacks_mutex;

constexpr s32 ORBIS_NP_STATE_CALLBACK_MAX = 8;

// Internal types for storing request-related information
enum class NpRequestState {
    None = 0,
    Ready = 1,
    Aborted = 2,
    Complete = 3,
};

struct NpRequest {
    NpRequestState state;
    bool async;
    s32 result;
};

static std::vector<NpRequest> g_requests;

static s32 CreateNpRequest(bool async) {
    std::scoped_lock lk{g_request_mutex};

    if (g_active_requests == ORBIS_NP_MANAGER_REQUEST_LIMIT) {
        return ORBIS_NP_ERROR_REQUEST_MAX;
    }

    s32 req_index = 0;
    while (req_index < static_cast<s32>(g_requests.size())) {
        // Find first nonexistant request
        if (g_requests[req_index].state == NpRequestState::None) {
            // There is no request at this index, set the index to ready then break.
            g_requests[req_index].state = NpRequestState::Ready;
            g_requests[req_index].async = async;
            break;
        }
        req_index++;
    }

    if (req_index == static_cast<s32>(g_requests.size())) {
        // There are no requests to replace.
        NpRequest new_request{NpRequestState::Ready, async, 0};
        g_requests.emplace_back(new_request);
    }

    // Offset by one, first returned ID is 0x20000001
    g_active_requests++;
    return req_index + ORBIS_NP_MANAGER_REQUEST_ID_OFFSET + 1;
}

// Validate a request ID and return the NpRequest*, or nullptr + error code.
// Writes the error code to *out_err when returning nullptr.
static NpRequest* GetRequest(s32 req_id, s32* out_err) {
    if (req_id == 0) {
        *out_err = ORBIS_NP_ERROR_INVALID_ARGUMENT;
        return nullptr;
    }
    s32 req_index = req_id - ORBIS_NP_MANAGER_REQUEST_ID_OFFSET - 1;
    if (g_active_requests == 0 || req_index < 0 ||
        req_index >= static_cast<s32>(g_requests.size()) ||
        g_requests[req_index].state == NpRequestState::None) {
        *out_err = ORBIS_NP_ERROR_REQUEST_NOT_FOUND;
        return nullptr;
    }
    auto& req = g_requests[req_index];
    if (req.state == NpRequestState::Complete) {
        req.result = ORBIS_NP_ERROR_INVALID_ARGUMENT;
        *out_err = ORBIS_NP_ERROR_INVALID_ARGUMENT;
        return nullptr;
    }
    if (req.state == NpRequestState::Aborted) {
        req.result = ORBIS_NP_ERROR_ABORTED;
        *out_err = ORBIS_NP_ERROR_ABORTED;
        return nullptr;
    }
    return &req;
}

// Complete a request and return OK (or SIGNED_OUT for async when disabled).
static s32 CompleteRequest(NpRequest& req, s32 result) {
    req.state = NpRequestState::Complete;
    req.result = result;
    if (result != ORBIS_OK && req.async) {
        // Async requests always return OK immediately; result is read via PollAsync/WaitAsync.
        return ORBIS_OK;
    }
    return result;
}

s32 PS4_SYSV_ABI sceNpCreateRequest() {
    LOG_DEBUG(Lib_NpManager, "called");
    return CreateNpRequest(false);
}

s32 PS4_SYSV_ABI sceNpCheckNpAvailability(s32 req_id, OrbisNpOnlineId* online_id) {
    if (online_id == nullptr) {
        return ORBIS_NP_ERROR_INVALID_ARGUMENT;
    }
    const s32 user_id = Libraries::Np::NpHandler::GetInstance().GetUserIdByOnlineId(*online_id);
    if (user_id == -1) {
        return ORBIS_NP_ERROR_USER_NOT_FOUND;
    }
    return sceNpCheckNpAvailabilityA(req_id, user_id);
}

s32 PS4_SYSV_ABI sceNpCheckNpAvailabilityA(s32 req_id,
                                           Libraries::UserService::OrbisUserServiceUserId user_id) {
    if (user_id == Libraries::UserService::ORBIS_USER_SERVICE_USER_ID_INVALID) {
        LOG_ERROR(Lib_NpManager, "invalid user_id {}", user_id);
        return ORBIS_NP_ERROR_INVALID_ARGUMENT;
    }
    std::scoped_lock lk{g_request_mutex};
    s32 err;
    NpRequest* req = GetRequest(req_id, &err);
    if (!req)
        return err;
    if (!g_shadnet_enabled || !Libraries::Np::NpHandler::GetInstance().IsPsnSignedIn(user_id)) {
        return CompleteRequest(*req, ORBIS_NP_ERROR_SIGNED_OUT);
    }
    LOG_DEBUG(Lib_NpManager, "req_id = {:#x}, user_id = {}", req_id, user_id);
    return CompleteRequest(*req, ORBIS_OK);
}

s32 PS4_SYSV_ABI sceNpDeleteRequest(s32 req_id) {
    LOG_DEBUG(Lib_NpManager, "called req_id = {:#x}", req_id);

    std::scoped_lock lk{g_request_mutex};

    s32 req_index = req_id - ORBIS_NP_MANAGER_REQUEST_ID_OFFSET - 1;
    if (g_active_requests == 0 || req_index < 0 ||
        req_index >= static_cast<s32>(g_requests.size()) ||
        g_requests[req_index].state == NpRequestState::None) {
        return ORBIS_NP_ERROR_REQUEST_NOT_FOUND;
    }

    g_active_requests--;
    g_requests[req_index].state = NpRequestState::None;
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceNpGetNpId(Libraries::UserService::OrbisUserServiceUserId user_id,
                              OrbisNpId* np_id) {
    LOG_DEBUG(Lib_NpManager, "user_id {}", user_id);
    if (user_id == Libraries::UserService::ORBIS_USER_SERVICE_USER_ID_INVALID) {
        return (g_firmware_version >= 0 && g_firmware_version < Common::ElfInfo::FW_900)
                   ? ORBIS_NP_ERROR_USER_NOT_FOUND
                   : ORBIS_NP_ERROR_INVALID_ARGUMENT;
    }
    if (np_id == nullptr) {
        return ORBIS_NP_ERROR_INVALID_ARGUMENT;
    }
    if (!g_shadnet_enabled || !Libraries::Np::NpHandler::GetInstance().IsPsnSignedIn(user_id)) {
        LOG_WARNING(Lib_NpManager,
                    "sceNpGetNpId: SIGNED_OUT (user_id={} shadnet_enabled={} signed_in={})",
                    user_id, g_shadnet_enabled,
                    Libraries::Np::NpHandler::GetInstance().IsPsnSignedIn(user_id));
        return ORBIS_NP_ERROR_SIGNED_OUT;
    }
    *np_id = Libraries::Np::NpHandler::GetInstance().GetNpId(user_id);
    LOG_INFO(Lib_NpManager, "sceNpGetNpId: user_id={} handle.data='{}' (strnlen={})", user_id,
             np_id->handle.data, strnlen(np_id->handle.data, sizeof(np_id->handle.data)));
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceNpGetOnlineId(Libraries::UserService::OrbisUserServiceUserId user_id,
                                  OrbisNpOnlineId* online_id) {
    LOG_DEBUG(Lib_NpManager, "user_id {}", user_id);
    if (user_id == Libraries::UserService::ORBIS_USER_SERVICE_USER_ID_INVALID) {
        return (g_firmware_version >= 0 && g_firmware_version < Common::ElfInfo::FW_900)
                   ? ORBIS_NP_ERROR_USER_NOT_FOUND
                   : ORBIS_NP_ERROR_INVALID_ARGUMENT;
    }
    if (online_id == nullptr) {
        LOG_ERROR(Lib_NpManager, "invalid argument: online_id is null");
        return ORBIS_NP_ERROR_INVALID_ARGUMENT;
    }
    if (!g_shadnet_enabled || !Libraries::Np::NpHandler::GetInstance().IsPsnSignedIn(user_id)) {
        LOG_INFO(Lib_NpManager,
                 "sceNpGetOnlineId: SIGNED_OUT (user_id={} shadnet_enabled={} signed_in={})",
                 user_id, g_shadnet_enabled,
                 Libraries::Np::NpHandler::GetInstance().IsPsnSignedIn(user_id));
        return ORBIS_NP_ERROR_SIGNED_OUT;
    }
    *online_id = Libraries::Np::NpHandler::GetInstance().GetOnlineId(user_id);
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceNpGetState(Libraries::UserService::OrbisUserServiceUserId user_id,
                               OrbisNpState* state) {
    if (state == nullptr) {
        return ORBIS_NP_ERROR_INVALID_ARGUMENT;
    }
    if (user_id == Libraries::UserService::ORBIS_USER_SERVICE_USER_ID_INVALID) {
        if (g_firmware_version < 0 || g_firmware_version >= Common::ElfInfo::FW_900) {
            return ORBIS_NP_ERROR_INVALID_ARGUMENT;
        }
    }
    if (!g_shadnet_enabled) {
        *state = OrbisNpState::SignedOut;
        LOG_DEBUG(Lib_NpManager, "shadNet disabled,SignedOut");
        return ORBIS_OK;
    }
    *state = Libraries::Np::NpHandler::GetInstance().IsPsnSignedIn(user_id)
                 ? OrbisNpState::SignedIn
                 : OrbisNpState::SignedOut;
    LOG_DEBUG(Lib_NpManager, "user_id={} state={}", user_id,
              *state == OrbisNpState::SignedIn ? "SignedIn" : "SignedOut");
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceNpSetContentRestriction(const OrbisNpContentRestriction* restriction) {
    LOG_ERROR(Lib_NpManager, "(STUBBED) called");
    if (restriction == nullptr) {
        return ORBIS_NP_ERROR_INVALID_ARGUMENT;
    }
    if (restriction->size != sizeof(OrbisNpContentRestriction)) {
        return ORBIS_NP_ERROR_INVALID_SIZE;
    }
    if (restriction->default_age_restriction < 0 || restriction->age_restriction_count > 0x100) {
        return ORBIS_NP_ERROR_INVALID_ARGUMENT;
    }
    if (restriction->age_restriction_count > 0 && restriction->age_restriction == nullptr) {
        return ORBIS_NP_ERROR_INVALID_ARGUMENT;
    }
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceNpSetNpTitleId(const OrbisNpTitleId* title_id,
                                   const OrbisNpTitleSecret* title_secret) {
    if (title_id == nullptr || title_secret == nullptr) {
        LOG_ERROR(Lib_NpManager, "called with invalid arguments");
        return ORBIS_NP_ERROR_INVALID_ARGUMENT;
    }
    LOG_ERROR(Lib_NpManager, "(STUBBED) called, title_id = {}", title_id->id);
    return ORBIS_OK;
}

struct NpStateCallbackForNpToolkit {
    OrbisNpStateCallbackForNpToolkit func;
    void* userdata;
};

NpStateCallbackForNpToolkit NpStateCbForNp;

struct LegacyNpStateCallback {
    OrbisNpStateCallback func;
    void* userdata;
};

LegacyNpStateCallback LegacyNpStateCb;

struct NpStateCallbackAEntry {
    OrbisNpStateCallbackA func;
    void* userdata;
    bool in_use;
};

static std::array<NpStateCallbackAEntry, ORBIS_NP_STATE_CALLBACK_MAX> g_np_state_callbacks{};

struct NpReachabilityStateCallback {
    OrbisNpReachabilityStateCallback func;
    void* userdata;
};

NpReachabilityStateCallback NpReachabilityCb;

// Last reachability state delivered to NpReachabilityCb, per user. Keeps the reachability
// callback edge-triggered: it fires only when the derived state changes for that user.
static std::map<Libraries::UserService::OrbisUserServiceUserId, OrbisNpReachabilityState>
    g_np_reachability_last;

struct PendingNpStateEvent {
    Libraries::UserService::OrbisUserServiceUserId user_id;
    OrbisNpState state;
    OrbisNpId np_id;
    bool has_np_id;
};

static std::deque<PendingNpStateEvent> g_np_state_events;

static void QueueNpStateEvent(Libraries::UserService::OrbisUserServiceUserId user_id,
                              OrbisNpState state) {
    PendingNpStateEvent event{};
    event.user_id = user_id;
    event.state = state;
    event.has_np_id = state == OrbisNpState::SignedIn;
    if (event.has_np_id) {
        // NpId is built from the user's shadnet_npid at login; GetNpId returns by value.
        event.np_id = Libraries::Np::NpHandler::GetInstance().GetNpId(user_id);
    }

    std::scoped_lock lk{g_np_state_events_mutex};
    g_np_state_events.emplace_back(event);
}

static void DispatchPendingNpStateCallbacks() {
    std::deque<PendingNpStateEvent> pending_events;
    LegacyNpStateCallback legacy_callback{};
    NpStateCallbackForNpToolkit toolkit_callback{};
    NpReachabilityStateCallback reachability_callback{};
    std::array<NpStateCallbackAEntry, ORBIS_NP_STATE_CALLBACK_MAX> callbacks;
    std::vector<std::pair<Libraries::UserService::OrbisUserServiceUserId, OrbisNpReachabilityState>>
        reachability_changes;
    {
        std::scoped_lock lk{g_np_state_events_mutex, g_np_state_callbacks_mutex};
        if (g_np_state_events.empty()) {
            return;
        }
        pending_events.swap(g_np_state_events);
        legacy_callback = LegacyNpStateCb;
        callbacks = g_np_state_callbacks;
        toolkit_callback = NpStateCbForNp;
        reachability_callback = NpReachabilityCb;

        if (reachability_callback.func != nullptr) {
            for (const auto& event : pending_events) {
                const OrbisNpReachabilityState reach = event.state == OrbisNpState::SignedIn
                                                           ? OrbisNpReachabilityState::Reachable
                                                           : OrbisNpReachabilityState::Unavailable;
                auto it = g_np_reachability_last.find(event.user_id);
                if (it == g_np_reachability_last.end() || it->second != reach) {
                    g_np_reachability_last[event.user_id] = reach;
                    reachability_changes.emplace_back(event.user_id, reach);
                }
            }
        }
    }

    for (auto& event : pending_events) {
        if (legacy_callback.func != nullptr) {
            Core::Recompiled::Call(legacy_callback.func, event.user_id, event.state,
                                   event.has_np_id ? &event.np_id : nullptr,
                                   legacy_callback.userdata);
        }

        for (const auto& entry : callbacks) {
            if (!entry.in_use) {
                continue;
            }

            if (entry.func != nullptr) {
                Core::Recompiled::Call(entry.func, event.user_id, event.state, entry.userdata);
            }
        }

        if (toolkit_callback.func != nullptr) {
            Core::Recompiled::Call(toolkit_callback.func, event.user_id, event.state,
                                   toolkit_callback.userdata);
        }
    }

    // Reachability callback fires only on a change, after the state callbacks.
    for (const auto& [user_id, reach] : reachability_changes) {
        Core::Recompiled::Call(reachability_callback.func, user_id, reach,
                               reachability_callback.userdata);
    }
}

s32 PS4_SYSV_ABI sceNpCheckCallback() {
    LOG_DEBUG(Lib_NpManager, "called");
    DispatchPendingNpStateCallbacks();

    std::scoped_lock lk{g_np_callbacks_mutex};
    for (auto& [key, cb] : g_np_callbacks) {
        cb();
    }
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceNpRegisterStateCallback(OrbisNpStateCallback callback, void* userdata) {
    if (callback == nullptr) {
        return ORBIS_NP_ERROR_INVALID_ARGUMENT;
    }

    std::scoped_lock lk{g_np_state_callbacks_mutex};
    if (LegacyNpStateCb.func != nullptr) {
        return ORBIS_NP_ERROR_CALLBACK_ALREADY_REGISTERED;
    }

    LOG_INFO(Lib_NpManager, "called, userdata = {}", userdata);
    LegacyNpStateCb.func = callback;
    LegacyNpStateCb.userdata = userdata;
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceNpUnregisterStateCallback() {
    std::scoped_lock lk{g_np_state_callbacks_mutex};
    if (LegacyNpStateCb.func == nullptr) {
        return ORBIS_NP_ERROR_CALLBACK_NOT_REGISTERED;
    }
    LegacyNpStateCb.func = nullptr;
    LegacyNpStateCb.userdata = nullptr;
    return ORBIS_OK;
}

// shadNet has no live game-presence or PS Plus event source, so registered callbacks are
// stored but never invoked
using OrbisNpGamePresenceCallback = PS4_SYSV_ABI void (*)(const OrbisNpOnlineId* online_id,
                                                          void* userdata);
using OrbisNpPlusEventCallback = PS4_SYSV_ABI void (*)(
    Libraries::UserService::OrbisUserServiceUserId user_id, s32 event, void* userdata);

static OrbisNpGamePresenceCallback g_game_presence_cb = nullptr;
static void* g_game_presence_cb_userdata = nullptr;

static OrbisNpPlusEventCallback g_plus_event_cb = nullptr;
static void* g_plus_event_cb_userdata = nullptr;

void RegisterNpCallback(std::string key, std::function<void()> cb) {
    std::scoped_lock lk{g_np_callbacks_mutex};
    LOG_DEBUG(Lib_NpManager, "registering callback processing for {}", key);
    g_np_callbacks.emplace(key, cb);
}

void RegisterLib(Core::Loader::SymbolsResolver* sym) {
    ASSERT_MSG(Libraries::Kernel::sceKernelGetCompiledSdkVersion(&g_firmware_version) == ORBIS_OK,
               "Failed to get compiled SDK version.");
    g_shadnet_enabled = PortSettings.IsShadNetEnabled();

    // Route live NP state changes from NpHandler into the dispatch queue so they are
    // delivered on the game's thread during sceNpCheckCallback (single delivery path).
    // Registered before Initialize() so the initial SignedIn events are captured.
    Libraries::Np::NpHandler::GetInstance().RegisterStateCallback(
        [](Libraries::UserService::OrbisUserServiceUserId user_id, OrbisNpState state) {
            QueueNpStateEvent(user_id, state);
        },
        nullptr);
    Libraries::Np::NpHandler::GetInstance().Initialize();

    LIB_FUNCTION("GpLQDNKICac", "libSceNpManager", 1, "libSceNpManager", sceNpCreateRequest);
    LIB_FUNCTION("2rsFmlGWleQ", "libSceNpManager", 1, "libSceNpManager", sceNpCheckNpAvailability);
    LIB_FUNCTION("S7QTn72PrDw", "libSceNpManager", 1, "libSceNpManager", sceNpDeleteRequest);

    LIB_FUNCTION("p-o74CnoNzY", "libSceNpManager", 1, "libSceNpManager", sceNpGetNpId);
    LIB_FUNCTION("XDncXQIJUSk", "libSceNpManager", 1, "libSceNpManager", sceNpGetOnlineId);
    LIB_FUNCTION("eQH7nWPcAgc", "libSceNpManager", 1, "libSceNpManager", sceNpGetState);
    LIB_FUNCTION("A2CQ3kgSopQ", "libSceNpManager", 1, "libSceNpManager",
                 sceNpSetContentRestriction);
    LIB_FUNCTION("Ec63y59l9tw", "libSceNpManager", 1, "libSceNpManager", sceNpSetNpTitleId);
    LIB_FUNCTION("3Zl8BePTh9Y", "libSceNpManager", 1, "libSceNpManager", sceNpCheckCallback);
    LIB_FUNCTION("VfRSmPmj8Q8", "libSceNpManager", 1, "libSceNpManager",
                 sceNpRegisterStateCallback);
    LIB_FUNCTION("mjjTXh+NHWY", "libSceNpManager", 1, "libSceNpManager",
                 sceNpUnregisterStateCallback);
};

} // namespace Libraries::Np::NpManager
