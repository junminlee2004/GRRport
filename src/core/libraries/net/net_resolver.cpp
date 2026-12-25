// SPDX-FileCopyrightText: Copyright 2025-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include <fmt/format.h>

#include "common/logging/log.h"
#include "core/libraries/net/net_error.h"
#include "core/libraries/net/net_log.h"
#include "core/libraries/net/net_resolver.h"
#include "core/net/guest_net.h"
#include "core/net/host_net.h"

#ifndef _WIN32
#include <netdb.h>
#endif

namespace Libraries::Net {

namespace {

using Core::Net::Host::Error;

struct Resolver {
    std::string name;

    std::mutex mutex; // guards everything below
    bool running = false;
    bool destroyed = false;
    u64 lookup = 0; // bumped to orphan a running async lookup
    s32 status = 0;
    std::array<bool, 2> pending_abort{}; // indexed by LookupKind
};

std::mutex g_mutex;
std::unordered_map<s32, std::shared_ptr<Resolver>> g_resolvers;
std::function<bool()> g_is_online;

std::shared_ptr<Resolver> Find(s32 id) {
    std::scoped_lock lock{g_mutex};
    const auto it = g_resolvers.find(id);
    return it != g_resolvers.end() ? it->second : nullptr;
}

} // namespace

int DestroyResolver(s32 id) {
    std::shared_ptr<Resolver> resolver;
    {
        std::scoped_lock lock{g_mutex};
        const auto it = g_resolvers.find(id);
        if (it == g_resolvers.end()) {
            return ORBIS_NET_EBADF;
        }
        resolver = std::move(it->second);
        g_resolvers.erase(it);
    }
    {
        std::scoped_lock lock{resolver->mutex};
        resolver->destroyed = true; // keeps a running lookup from writing guest memory
    }
    Core::Net::ReleaseExternalId(id);
    return 0;
}

namespace {} // namespace

void SetResolverOnlineCheck(std::function<bool()> is_online) {
    std::scoped_lock lock{g_mutex};
    g_is_online = std::move(is_online);
}

} // namespace Libraries::Net
