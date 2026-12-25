// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cctype>
#include <chrono>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <mutex>
#include <optional>
#include <random>
#include <source_location>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>
#include <fmt/format.h>

#include "common/logging/log.h"
#include "core/libraries/error_codes.h"
#include "core/libraries/kernel/orbis_error.h"
#include "core/libraries/kernel/threads.h"
#include "core/libraries/kernel/threads/pthread.h"
#include "core/libraries/kernel/time.h"
#include "core/libraries/libs.h"
#include "core/libraries/net/net.h"
#include "core/libraries/net/net_error.h"
#include "core/libraries/net/net_log.h"
#include "core/libraries/net/net_p2p.h"
#include "core/libraries/net/net_resolver.h"
#include "core/libraries/net/net_translate.h"
#include "core/net/guest_net.h"
#include "core/net/p2p_codec.h"
#include "core/net/p2p_tcp.h"

namespace Libraries::Net {

namespace {

using Host::Error;

thread_local s32 g_net_errno = 0;

constexpr s32 FirstPoolId = 3000;
constexpr size_t MaxPools = 31;
constexpr s32 MinPoolSize = 4 * 1024;
struct Pool {
    bool in_use = false;
    s32 size = 0;
    s32 users = 0; // ENOTEMPTY on destroy
};
std::mutex g_pools_mutex;
std::array<Pool, MaxPools> g_pools{};
std::unordered_map<OrbisNetId, s32> g_resolver_pools; // resolver id -> memory id

// Caller holds g_pools_mutex.
Pool* FindPool(s32 memid) {
    const auto index = static_cast<size_t>(memid - FirstPoolId);
    if (memid < FirstPoolId || index >= g_pools.size() || !g_pools[index].in_use) {
        return nullptr;
    }
    return &g_pools[index];
}

bool IsEpoll(OrbisNetId id) {
    return Core::Net::GetObjectKind(id) == Core::Net::NetObjectKind::Epoll;
}

std::atomic<void (*)(int)> g_kernel_errno_hook{nullptr};

s32 SetErrno(int orbis_errno, const std::source_location where = std::source_location::current()) {
    g_net_errno = orbis_errno;
    if (const auto hook = g_kernel_errno_hook.load(std::memory_order_relaxed)) {
        hook(orbis_errno);
    }
    LogFailure(orbis_errno, where);
    return ORBIS_NET_ERROR_BASE | orbis_errno;
}

s32 Return(const Core::Net::NetResult& result,
           const std::source_location where = std::source_location::current()) {
    if (result.error == Error::Ok) {
        return static_cast<s32>(result.value);
    }
    return SetErrno(ToOrbisErrno(result.error), where);
}

OrbisNetSockaddrIn AsP2PSockaddr(const OrbisNetSockaddr& addr) {
    OrbisNetSockaddrIn in;
    std::memcpy(&in, &addr, sizeof(in)); // caller checked length
    return in;
}

int CheckP2PBindAddress(const OrbisNetSockaddr& addr, P2PKind kind) {
    const OrbisNetSockaddrIn in = AsP2PSockaddr(addr);
    if ((ntohl(in.sin_addr) & 0xf0000000u) == 0xe0000000u) {
        return ORBIS_NET_EADDRNOTAVAIL;
    }
    if (kind == P2PKind::Datagram) {
        return in.sin_port == 0 ? ORBIS_NET_EADDRNOTAVAIL : 0;
    }
    // TODO: the PS4 only accepts 3658. The configured port is accepted too, for tests and setups
    // that change it.
    const u16 udp_port = ntohs(in.sin_vport);
    const bool ok = udp_port == 0 || udp_port == DefaultP2PUdpPort ||
                    udp_port == GetP2PBoundPort() || udp_port == GetP2PConfiguredPort();
    return ok ? 0 : ORBIS_NET_EINVAL;
}

bool IsCompleteP2PAddress(const OrbisNetSockaddr& addr, P2PKind kind) {
    const OrbisNetSockaddrIn in = AsP2PSockaddr(addr);
    return in.sin_addr != 0 && in.sin_port != 0 && (kind == P2PKind::Stream || in.sin_vport != 0);
}

bool IsP2PBound(OrbisNetId s) {
    u16 udp_port = 0;
    u16 vport = 0;
    return Core::Net::P2PSocketGetName(s, &udp_port, &vport).error == Error::Ok && vport != 0;
}

// Socket options

enum KindBits : u8 {
    KindTcp = 1u << 0,
    KindUdp = 1u << 1,
    KindRaw = 1u << 2,
    KindUdpP2P = 1u << 3,
    KindTcpP2P = 1u << 4,
};
constexpr u8 AllKinds = KindTcp | KindUdp | KindRaw | KindUdpP2P | KindTcpP2P;
constexpr u8 Streams = KindTcp | KindTcpP2P;
constexpr u8 Datagrams = KindUdp | KindUdpP2P;

u8 KindBit(const Core::Net::SocketInfo& info) {
    if (info.p2p) {
        return info.type == SOCK_STREAM ? KindTcpP2P : KindUdpP2P;
    }
    switch (info.type) {
    case SOCK_STREAM:
        return KindTcp;
    case SOCK_DGRAM:
        return KindUdp;
    default:
        return KindRaw;
    }
}

constexpr s32 BsdSndTimeo = 0x1005;
constexpr s32 BsdRcvTimeo = 0x1006;
constexpr s32 IpDontFrag = ORBIS_NET_IP_DONTFRAG;
constexpr s32 MaxSocketBuffer = 512 * 1024;

struct OptionRule {
    s32 level;
    s32 name;
    bool get;
    bool set;
    u8 valid_for;
    bool others_ignored; // ignored on other kinds
    bool stored;         // no host equivalent
    bool byte_or_int;    // u8 or int
};

// clang-format off
constexpr OptionRule OptionRules[] = {
    // level                  name                            get    set    valid_for             ignored stored byte
    {ORBIS_NET_SOL_SOCKET,  ORBIS_NET_SO_ACCEPTTIMEO,       true,  true,  AllKinds,            false, false, false},
    {ORBIS_NET_SOL_SOCKET,  ORBIS_NET_SO_BROADCAST,         true,  true,  Datagrams,           true,  false, false},
    {ORBIS_NET_SOL_SOCKET,  ORBIS_NET_SO_CONNECTTIMEO,      true,  true,  AllKinds,            false, false, false},
    {ORBIS_NET_SOL_SOCKET,  ORBIS_NET_SO_ERROR,             true,  false, AllKinds,            false, false, false},
    {ORBIS_NET_SOL_SOCKET,  ORBIS_NET_SO_ERROR_EX,          true,  false, AllKinds,            false, false, false},
    {ORBIS_NET_SOL_SOCKET,  ORBIS_NET_SO_KEEPALIVE,         true,  true,  Streams,             false, false, false},
    {ORBIS_NET_SOL_SOCKET,  ORBIS_NET_SO_LINGER,            true,  true,  Streams,             false, false, false},
    {ORBIS_NET_SOL_SOCKET,  ORBIS_NET_SO_NAME,              false, true,  AllKinds,            false, false, false},
    {ORBIS_NET_SOL_SOCKET,  ORBIS_NET_SO_NBIO,              true,  true,  AllKinds,            false, false, false},
    {ORBIS_NET_SOL_SOCKET,  ORBIS_NET_SO_ONESBCAST,         true,  true,  AllKinds,            false, true,  false},
    {ORBIS_NET_SOL_SOCKET,  ORBIS_NET_SO_POLICY,            true,  true,  AllKinds,            false, false, false},
    {ORBIS_NET_SOL_SOCKET,  ORBIS_NET_SO_PRIORITY,          true,  true,  AllKinds,            false, false, false},
    {ORBIS_NET_SOL_SOCKET,  ORBIS_NET_SO_RCVBUF,            true,  true,  AllKinds,            false, false, false},
    {ORBIS_NET_SOL_SOCKET,  ORBIS_NET_SO_RCVTIMEO,          true,  true,  AllKinds,            false, false, false},
    {ORBIS_NET_SOL_SOCKET,  BsdRcvTimeo,                   true,  true,  AllKinds,            false, false, false},
    {ORBIS_NET_SOL_SOCKET,  ORBIS_NET_SO_REUSEADDR,         true,  true,  AllKinds,            false, false, false},
    {ORBIS_NET_SOL_SOCKET,  ORBIS_NET_SO_REUSEPORT,         true,  true,  AllKinds,            false, true,  false},
    {ORBIS_NET_SOL_SOCKET,  ORBIS_NET_SO_SNDBUF,            true,  true,  AllKinds,            false, false, false},
    {ORBIS_NET_SOL_SOCKET,  ORBIS_NET_SO_SNDTIMEO,          true,  true,  AllKinds,            false, false, false},
    {ORBIS_NET_SOL_SOCKET,  BsdSndTimeo,                   true,  true,  AllKinds,            false, false, false},
    {ORBIS_NET_SOL_SOCKET,  ORBIS_NET_SO_TYPE,              true,  false, AllKinds,            false, false, false},
    {ORBIS_NET_SOL_SOCKET,  ORBIS_NET_SO_USECRYPTO,         true,  true,  KindUdpP2P | KindTcpP2P, false, false, false},
    {ORBIS_NET_SOL_SOCKET,  ORBIS_NET_SO_USESIGNATURE,      true,  true,  KindUdpP2P | KindTcpP2P, false, false, false},
    {ORBIS_NET_IPPROTO_IP,  ORBIS_NET_IP_ADD_MEMBERSHIP,    false, true,  KindUdp | KindRaw,  false, false, false},
    {ORBIS_NET_IPPROTO_IP,  ORBIS_NET_IP_DROP_MEMBERSHIP,   false, true,  KindUdp | KindRaw,  false, false, false},
    {ORBIS_NET_IPPROTO_IP,  IpDontFrag,                    true,  true,  Datagrams | KindRaw, false, true, false},
    {ORBIS_NET_IPPROTO_IP,  ORBIS_NET_IP_HDRINCL,           true,  true,  KindRaw,             false, false, false},
    {ORBIS_NET_IPPROTO_IP,  ORBIS_NET_IP_MAXTTL,            true,  false, AllKinds & ~KindRaw, false, true, false},
    {ORBIS_NET_IPPROTO_IP,  ORBIS_NET_IP_MULTICAST_IF,      true,  true,  KindUdp,             false, false, false},
    {ORBIS_NET_IPPROTO_IP,  ORBIS_NET_IP_MULTICAST_LOOP,    true,  true,  KindUdp | KindRaw,  false, false, true},
    {ORBIS_NET_IPPROTO_IP,  ORBIS_NET_IP_MULTICAST_TTL,     true,  true,  KindUdp | KindRaw,  false, false, true},
    {ORBIS_NET_IPPROTO_IP,  ORBIS_NET_IP_TOS,               true,  true,  AllKinds,            false, false, false},
    {ORBIS_NET_IPPROTO_IP,  ORBIS_NET_IP_TTL,               true,  true,  AllKinds,            false, false, false},
    {ORBIS_NET_IPPROTO_IP,  ORBIS_NET_IP_TTLCHK,            true,  true,  AllKinds & ~KindRaw, false, true, false},
    {ORBIS_NET_IPPROTO_TCP, ORBIS_NET_TCP_MAXSEG,           true,  true,  Streams,             false, false, false},
    {ORBIS_NET_IPPROTO_TCP, ORBIS_NET_TCP_MSS_TO_ADVERTISE, true,  true,  Streams,             false, true,  false},
    {ORBIS_NET_IPPROTO_TCP, ORBIS_NET_TCP_NODELAY,          true,  true,  Streams,             false, false, false},
    {ORBIS_NET_IPPROTO_TCP, ORBIS_NET_TCP_KEEPLISTEN,       true,  true,  KindTcp,             false, true,  false},
    {ORBIS_NET_IPPROTO_UDP, ORBIS_NET_UDP_SND_ON_SUSPEND,   true,  true,  KindUdp,             false, true,  false},
};
// clang-format on

const OptionRule* FindOptionRule(s32 level, s32 name) {
    for (const auto& rule : OptionRules) {
        if (rule.level == level && rule.name == name) {
            return &rule;
        }
    }
    return nullptr;
}

s32 StoredOption(OrbisNetId s, s32 level, s32 name, const Core::Net::SocketInfo& info) {
    Core::Net::SocketAttributes attributes;
    Core::Net::SocketGetAttributes(s, &attributes);
    if (const auto it = attributes.stored_options.find({level, name});
        it != attributes.stored_options.end()) {
        return it->second;
    }
    if (level == ORBIS_NET_IPPROTO_TCP && name == ORBIS_NET_TCP_NODELAY) {
        return info.p2p ? 1 : 0; // on for STREAM_P2P
    }
    if (level == ORBIS_NET_IPPROTO_TCP && name == ORBIS_NET_TCP_MAXSEG && info.p2p) {
        return Core::Net::P2P::TcpConfig{}.mss;
    }
    if (level == ORBIS_NET_IPPROTO_IP && name == ORBIS_NET_IP_TTL) {
        return 64; // TODO: FreeBSD default
    }
    if (level == ORBIS_NET_IPPROTO_IP &&
        (name == ORBIS_NET_IP_MULTICAST_TTL || name == ORBIS_NET_IP_MULTICAST_LOOP)) {
        return 1;
    }
    return 0;
}

// FreeBSD timeval on the PS4: two 8-byte fields.
struct OrbisTimeval {
    s64 tv_sec;
    s64 tv_usec;
};

std::optional<std::chrono::microseconds> ReadTimeval(const void* optval, u32 optlen) {
    if (optval == nullptr || optlen < sizeof(OrbisTimeval)) {
        return std::nullopt;
    }
    OrbisTimeval tv;
    std::memcpy(&tv, optval, sizeof(tv));
    if (tv.tv_sec < 0 || tv.tv_usec < 0 || tv.tv_usec > 999'999) {
        return std::nullopt;
    }
    return std::chrono::seconds{tv.tv_sec} + std::chrono::microseconds{tv.tv_usec};
}

// Each host OS spells IP_DONTFRAG differently. Returns 0 or the guest errno.
int SetHostDontFragment(OrbisNetId s, bool enable) {
#if defined(_WIN32)
    const DWORD value = enable ? 1 : 0;
    const auto r =
        Core::Net::SocketSetHostOption(s, IPPROTO_IP, IP_DONTFRAGMENT, &value, sizeof(value));
#elif defined(IP_MTU_DISCOVER)
    const int value = enable ? IP_PMTUDISC_DO : IP_PMTUDISC_DONT;
    const auto r =
        Core::Net::SocketSetHostOption(s, IPPROTO_IP, IP_MTU_DISCOVER, &value, sizeof(value));
#elif defined(IP_DONTFRAG)
    const int value = enable ? 1 : 0;
    const auto r =
        Core::Net::SocketSetHostOption(s, IPPROTO_IP, IP_DONTFRAG, &value, sizeof(value));
#else
    (void)s;
    (void)enable;
    const Core::Net::NetResult r = Core::Net::NetResult::Ok();
#endif
    return r.error == Error::Ok ? 0 : ToOrbisErrno(r.error);
}

// P2P SO_LINGER: on/off is stored under the option, seconds under this key.
constexpr s32 LingerSecondsKey = -ORBIS_NET_SO_LINGER;

bool IsBound(OrbisNetId s) {
    sockaddr_storage local{};
    socklen_t len = sizeof(local);
    if (Core::Net::SocketGetName(s, reinterpret_cast<sockaddr*>(&local), &len).error != Error::Ok) {
        return false; // Windows: unbound sockets have no name
    }
    if (local.ss_family == AF_INET) {
        return reinterpret_cast<const sockaddr_in*>(&local)->sin_port != 0;
    }
    if (local.ss_family == AF_INET6) {
        return reinterpret_cast<const sockaddr_in6*>(&local)->sin6_port != 0;
    }
    return true;
}

s32 SetMembership(OrbisNetId s, bool add, const HostOption& option, const void* optval,
                  u32 optlen) {
    std::array<u8, 8> request{};
    if (optval == nullptr || optlen < request.size()) {
        return SetErrno(ORBIS_NET_EINVAL);
    }
    std::memcpy(request.data(), optval, request.size());
    bool was_pending = false;
    if (!add) {
        Core::Net::SocketUpdateAttributes(s, [&](Core::Net::SocketAttributes& a) {
            was_pending = std::erase(a.pending_memberships, request) > 0;
        });
        if (was_pending) {
            return ORBIS_OK;
        }
    }
    const auto r =
        Core::Net::SocketSetHostOption(s, option.level, option.name, optval, request.size());
    if (add && r.error == Error::Inval && !IsBound(s)) {
        return Return(Core::Net::SocketUpdateAttributes(
            s, [&](Core::Net::SocketAttributes& a) { a.pending_memberships.push_back(request); }));
    }
    return Return(r);
}

void ApplyPendingMemberships(OrbisNetId s) {
    std::vector<std::array<u8, 8>> pending;
    Core::Net::SocketUpdateAttributes(
        s, [&](Core::Net::SocketAttributes& a) { pending.swap(a.pending_memberships); });
    for (const auto& request : pending) {
        const auto r = Core::Net::SocketSetHostOption(s, IPPROTO_IP, IP_ADD_MEMBERSHIP,
                                                      request.data(), request.size());
        if (r.error != Error::Ok) {
            LOG_WARNING(Lib_Net, "multicast join after bind failed: {}", static_cast<int>(r.error));
        }
    }
}

constexpr s32 MaxRawSend = 8192;
constexpr u64 MaxPeekLen = 512 * 1024;

s32 SetSendOnSuspend(OrbisNetId s, const Core::Net::SocketInfo& info, const void* optval,
                     u32 optlen) {
    if (optval == nullptr || optlen < sizeof(OrbisNetUdpSndOnSuspend)) {
        return SetErrno(ORBIS_NET_EINVAL);
    }
    OrbisNetUdpSndOnSuspend value;
    std::memcpy(&value, optval, sizeof(value));
    if (value.onoff != 0) {
        if (value.addr == nullptr || value.data == nullptr || value.datalen == 0 ||
            value.datalen > ORBIS_NET_UDP_SND_ON_SUSPEND_DATALEN_MAX) {
            return SetErrno(ORBIS_NET_EINVAL);
        }
        if (info.connected) {
            return SetErrno(ORBIS_NET_EPROCUNAVAIL); // not allowed after connect
        }
    }
    return Return(Core::Net::SocketUpdateAttributes(s, [&](Core::Net::SocketAttributes& a) {
        a.stored_options[{ORBIS_NET_IPPROTO_UDP, ORBIS_NET_UDP_SND_ON_SUSPEND}] =
            value.onoff != 0 ? 1 : 0;
    }));
}

constexpr int ReservedPortErrno = ORBIS_NET_EACCES;

P2PKind KindOf(const Core::Net::SocketInfo& info) {
    return info.type == SOCK_STREAM ? P2PKind::Stream : P2PKind::Datagram;
}

std::mutex g_hooks_mutex;
SystemHooks g_hooks;

template <typename T>
constexpr T ToBigEndian(T value) {
    if constexpr (std::endian::native == std::endian::little) {
        return std::byteswap(value);
    } else {
        return value;
    }
}

} // namespace

namespace {
using In6Addr = std::array<u8, 16>;
constexpr In6Addr In6Any{};
constexpr In6Addr In6Loopback{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
constexpr In6Addr In6NodeLocalAllNodes{0xff, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
constexpr In6Addr In6LinkLocalAllNodes{0xff, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
constexpr In6Addr In6LinkLocalAllRouters{0xff, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2};
// Guests may hold non-const pointers, so give each export its own writable copy.
In6Addr g_in6addr_any = In6Any;
In6Addr g_in6addr_loopback = In6Loopback;
In6Addr g_sce_net_in6addr_any = In6Any;
In6Addr g_sce_net_in6addr_loopback = In6Loopback;
In6Addr g_sce_net_in6addr_nodelocal_allnodes = In6NodeLocalAllNodes;
In6Addr g_sce_net_in6addr_linklocal_allnodes = In6LinkLocalAllNodes;
In6Addr g_sce_net_in6addr_linklocal_allrouters = In6LinkLocalAllRouters;
} // namespace

static OrbisNetId sceNetAcceptImpl(OrbisNetId s, OrbisNetSockaddr* addr, u32* paddrlen) {
    if (addr != nullptr && paddrlen == nullptr) {
        return SetErrno(ORBIS_NET_EFAULT);
    }
    Core::Net::SocketInfo info{};
    if (const auto r = Core::Net::SocketGetInfo(s, &info); r.error != Error::Ok) {
        return Return(r);
    }
    if (info.p2p) {
        P2P::Endpoint peer;
        u16 peer_vport = 0;
        const auto r = Core::Net::P2PSocketAccept(s, &peer, &peer_vport);
        if (r.error == Error::Ok && addr != nullptr) {
            ToOrbisP2PAddress(peer, peer_vport, P2PKind::Stream, addr, paddrlen);
        }
        return Return(r);
    }
    sockaddr_storage host{};
    socklen_t host_len = sizeof(host);
    const auto r = Core::Net::SocketAccept(s, reinterpret_cast<sockaddr*>(&host), &host_len);
    if (r.error == Error::Ok && addr != nullptr) {
        ToOrbisSockaddr(reinterpret_cast<sockaddr*>(&host), host_len, addr, paddrlen);
    }
    return Return(r);
}

OrbisNetId PS4_SYSV_ABI sceNetAccept(OrbisNetId s, OrbisNetSockaddr* addr, u32* paddrlen) {
    const OrbisNetId r = sceNetAcceptImpl(s, addr, paddrlen);
    if (r >= 0) {
        LOG_DEBUG(Lib_Net, "s = {} -> new socket {}{}", s, r,
                  addr != nullptr && paddrlen != nullptr
                      ? " from " + FormatSockaddr(addr, *paddrlen)
                      : std::string{});
    }
    return r;
}

s32 PS4_SYSV_ABI sceNetBind(OrbisNetId s, const OrbisNetSockaddr* addr, u32 addrlen) {
    LOG_INFO(Lib_Net, "s = {}, addr = {}", s, FormatSockaddr(addr, addrlen));
    Core::Net::SocketInfo info{};
    if (const auto r = Core::Net::SocketGetInfo(s, &info); r.error != Error::Ok) {
        return Return(r);
    }
    if (info.p2p) {
        const P2PKind kind = KindOf(info);
        P2P::Endpoint udp;
        u16 port = 0;
        if (const int e = ToP2PAddress(addr, addrlen, kind, &udp, &port); e != 0) {
            return SetErrno(e);
        }
        // sa_len is not checked, games leave it 0 (seen binding DGRAM_P2P during boot).
        if (const int e = CheckP2PBindAddress(*addr, kind); e != 0) {
            return SetErrno(e);
        }
        // P2P sockets share the transport, so no UDP port is bound here.
        const bool reserved =
            kind == P2PKind::Stream ? IsReservedPort(port) : IsReservedP2PVport(port);
        if (port != 0 && reserved) {
            return SetErrno(ReservedPortErrno);
        }
        const auto r = Core::Net::P2PSocketBind(s, port);
        if (r.error == Error::Ok && kind == P2PKind::Stream && port != 0) {
            // Listener port. Connecting from it is EPROTO.
            Core::Net::SocketUpdateAttributes(
                s, [](Core::Net::SocketAttributes& a) { a.p2p_tcp_port_bound = true; });
        }
        return Return(r);
    }
    sockaddr_storage host{};
    socklen_t host_len = 0;
    if (const int e = ToHostSockaddr(addr, addrlen, &host, &host_len); e != 0) {
        return SetErrno(e);
    }
    u16 port = 0;
    if (host.ss_family == AF_INET) {
        port = ntohs(reinterpret_cast<const sockaddr_in*>(&host)->sin_port);
    } else if (host.ss_family == AF_INET6) {
        port = ntohs(reinterpret_cast<const sockaddr_in6*>(&host)->sin6_port);
    }
    if (port != 0 && IsReservedPort(port)) {
        return SetErrno(ReservedPortErrno);
    }
    const auto r = Core::Net::SocketBind(s, reinterpret_cast<sockaddr*>(&host), host_len);
    if (r.error == Error::Ok) {
        ApplyPendingMemberships(s);
    }
    return Return(r);
}

s32 PS4_SYSV_ABI sceNetConnect(OrbisNetId s, const OrbisNetSockaddr* addr, u32 addrlen) {
    LOG_DEBUG(Lib_Net, "s = {}, addr = {}", s, FormatSockaddr(addr, addrlen));
    Core::Net::SocketInfo info{};
    if (const auto r = Core::Net::SocketGetInfo(s, &info); r.error != Error::Ok) {
        return Return(r);
    }
    if (info.p2p) {
        const P2PKind kind = KindOf(info);
        const bool bound = IsP2PBound(s);
        if (!bound && kind == P2PKind::Datagram) {
            return SetErrno(ORBIS_NET_EINVAL);
        }
        P2P::Endpoint peer;
        u16 port = 0;
        if (const int e = ToP2PAddress(addr, addrlen, kind, &peer, &port); e != 0) {
            return SetErrno(e);
        }
        if (!IsCompleteP2PAddress(*addr, kind)) {
            return SetErrno(ORBIS_NET_EADDRNOTAVAIL);
        }
        if (info.listening) {
            return SetErrno(ORBIS_NET_EOPNOTSUPP);
        }
        if (kind == P2PKind::Stream) {
            Core::Net::SocketAttributes attributes;
            Core::Net::SocketGetAttributes(s, &attributes);
            if (attributes.p2p_tcp_port_bound) {
                return SetErrno(ORBIS_NET_EPROTO);
            }
            if (!bound) {
                if (const auto r = Core::Net::P2PSocketBind(s, 0); r.error != Error::Ok) {
                    return Return(r);
                }
                LOG_DEBUG(Lib_Net, "s = {}: connect on an unbound P2P stream, bound implicitly", s);
            }
        }
        if (kind == P2PKind::Datagram) {
            P2P::Endpoint current;
            u16 current_vport = 0;
            if (Core::Net::P2PSocketGetPeerName(s, &current, &current_vport).error == Error::Ok) {
                return SetErrno(ORBIS_NET_EISCONN);
            }
        }
        return Return(Core::Net::P2PSocketConnect(s, peer, port));
    }
    sockaddr_storage host{};
    socklen_t host_len = 0;
    if (const int e = ToHostSockaddr(addr, addrlen, &host, &host_len); e != 0) {
        return SetErrno(e);
    }
    if (info.type == SOCK_DGRAM &&
        StoredOption(s, ORBIS_NET_IPPROTO_UDP, ORBIS_NET_UDP_SND_ON_SUSPEND, info) != 0) {
        return SetErrno(ORBIS_NET_EPROCUNAVAIL);
    }
    if (info.type == SOCK_STREAM && host.ss_family == AF_INET &&
        reinterpret_cast<const sockaddr_in*>(&host)->sin_addr.s_addr ==
            ORBIS_NET_INADDR_BROADCAST) {
        return SetErrno(ORBIS_NET_EACCES);
    }
    return Return(Core::Net::SocketConnect(s, reinterpret_cast<sockaddr*>(&host), host_len));
}

s32 PS4_SYSV_ABI sceNetEpollControl(OrbisNetId eid, s32 op, OrbisNetId id,
                                    OrbisNetEpollEvent* event) {
    LOG_DEBUG(Lib_Net, "eid = {}, op = {}, id = {}, events = {}", eid,
              op == ORBIS_NET_EPOLL_CTL_ADD   ? "ADD"
              : op == ORBIS_NET_EPOLL_CTL_MOD ? "MOD"
              : op == ORBIS_NET_EPOLL_CTL_DEL ? "DEL"
                                              : "invalid",
              id, event != nullptr ? EpollEventsName(event->events) : "none");
    Core::Net::EpollOp guest_op;
    switch (op) {
    case ORBIS_NET_EPOLL_CTL_ADD:
        guest_op = Core::Net::EpollOp::Add;
        break;
    case ORBIS_NET_EPOLL_CTL_MOD:
        guest_op = Core::Net::EpollOp::Modify;
        break;
    case ORBIS_NET_EPOLL_CTL_DEL:
        guest_op = Core::Net::EpollOp::Delete;
        break;
    default:
        return SetErrno(ORBIS_NET_EINVAL);
    }
    if ((guest_op == Core::Net::EpollOp::Delete) != (event == nullptr)) {
        return SetErrno(ORBIS_NET_EINVAL);
    }
    // Epolls can't be added (EPERM). Unknown ids are EBADF.
    const auto kind = Core::Net::GetObjectKind(id);
    if (!IsEpoll(eid) || !kind) {
        return SetErrno(ORBIS_NET_EBADF);
    }
    if (*kind == Core::Net::NetObjectKind::Epoll) {
        return SetErrno(ORBIS_NET_EPERM);
    }
    if (event != nullptr && event->events == 0) {
        return SetErrno(ORBIS_NET_EINVAL);
    }
    const u32 events =
        event != nullptr
            ? ToHostEpollEvents(event->events & (ORBIS_NET_EPOLLIN | ORBIS_NET_EPOLLOUT))
            : 0;
    const u64 data = event != nullptr ? event->data.data_u64 : 0;
    auto r = Core::Net::EpollControl(eid, guest_op, id, events, 0, data);
    if (r.error == Error::NoEnt && guest_op == Core::Net::EpollOp::Modify) {
        r = Core::Net::EpollControl(eid, Core::Net::EpollOp::Add, id, events, 0, data);
    }
    if (r.error == Error::NoEnt) {
        // DEL of an unregistered id: EBADF, not ENOENT.
        return SetErrno(ORBIS_NET_EBADF);
    }
    return Return(r);
}

OrbisNetId PS4_SYSV_ABI sceNetEpollCreate(const char* name, s32 flags) {
    LOG_DEBUG(Lib_Net, "name = {}, flags = {:#x}", name != nullptr ? name : "", flags);
    if (flags != 0) {
        return SetErrno(ORBIS_NET_EINVAL);
    }
    if (name != nullptr &&
        strnlen(name, ORBIS_NET_DEBUG_NAME_LEN_MAX + 1) > ORBIS_NET_DEBUG_NAME_LEN_MAX) {
        return SetErrno(ORBIS_NET_ENAMETOOLONG);
    }
    return Return(Core::Net::EpollCreate());
}

s32 PS4_SYSV_ABI sceNetEpollDestroy(OrbisNetId eid) {
    LOG_DEBUG(Lib_Net, "eid = {}", eid);
    const auto kind = Core::Net::GetObjectKind(eid);
    if (kind && *kind != Core::Net::NetObjectKind::Epoll) {
        return SetErrno(ORBIS_NET_EPERM);
    }
    return Return(Core::Net::EpollDestroy(eid));
}

static s32 sceNetEpollWaitImpl(OrbisNetId eid, OrbisNetEpollEvent* events, s32 maxevents,
                               s32 timeout_us) {
    if (!IsEpoll(eid)) {
        return SetErrno(ORBIS_NET_EBADF);
    }
    if (events == nullptr || maxevents <= 0) {
        return SetErrno(ORBIS_NET_EINVAL);
    }
    std::vector<Core::Net::GuestEpollEvent> ready(std::min(maxevents, 256));
    const auto r = Core::Net::EpollWait(eid, ready, timeout_us < 0 ? -1 : timeout_us);
    if (r.error != Error::Ok) {
        return Return(r);
    }
    for (s64 i = 0; i < r.value; ++i) {
        events[i] = {};
        events[i].events = ToOrbisEpollEvents(ready[i].events);
        events[i].ident = static_cast<u64>(ready[i].ident);
        events[i].data.data_u64 = ready[i].data;
    }
    return static_cast<s32>(r.value);
}

s32 PS4_SYSV_ABI sceNetEpollWait(OrbisNetId eid, OrbisNetEpollEvent* events, s32 maxevents,
                                 s32 timeout_us) {
    const s32 r = sceNetEpollWaitImpl(eid, events, maxevents, timeout_us);
    if (r > 0) {
        LOG_TRACE(Lib_Net, "eid = {}, timeout = {} us -> {} (first: id {} {})", eid, timeout_us, r,
                  events[0].ident, EpollEventsName(events[0].events));
    } else {
        LOG_TRACE(Lib_Net, "eid = {}, timeout = {} us -> {}", eid, timeout_us,
                  r == 0 ? "timed out" : ErrorCodeName(r));
    }
    return r;
}

s32* PS4_SYSV_ABI sceNetErrnoLoc() {
    return &g_net_errno;
}

namespace {} // namespace

u16 PS4_SYSV_ABI sceNetHtons(u16 host16) {
    return ToBigEndian(host16);
}

s32 PS4_SYSV_ABI sceNetInetPton(s32 af, const char* src, void* dst) {
    if (src == nullptr || dst == nullptr) {
        return SetErrno(ORBIS_NET_EFAULT);
    }
    const auto family = ToHostFamily(af);
    if (!family || (*family != AF_INET && *family != AF_INET6)) {
        return SetErrno(ORBIS_NET_EAFNOSUPPORT);
    }
    return inet_pton(*family, src, dst); // 1 on success, 0 for malformed text
}

s32 PS4_SYSV_ABI sceNetInit() {
    LOG_INFO(Lib_Net, "called");
    static const bool host_ready = Host::Initialize();
    if (!host_ready) {
        LOG_ERROR(Lib_Net, "host networking could not be initialized");
    }
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceNetListen(OrbisNetId s, s32 backlog) {
    LOG_INFO(Lib_Net, "s = {}, backlog = {}", s, backlog);
    Core::Net::SocketInfo info{};
    if (const auto r = Core::Net::SocketGetInfo(s, &info); r.error != Error::Ok) {
        return Return(r);
    }
    if (info.p2p && !IsP2PBound(s)) {
        return SetErrno(ORBIS_NET_EINVAL); // P2P listeners must be bound
    }
    return Return(Core::Net::SocketListen(s, backlog));
}

u32 PS4_SYSV_ABI sceNetNtohl(u32 net32) {
    return ToBigEndian(net32);
}

u16 PS4_SYSV_ABI sceNetNtohs(u16 net16) {
    return ToBigEndian(net16);
}

s32 PS4_SYSV_ABI sceNetPoolCreate(const char* name, s32 size, s32 flags) {
    LOG_INFO(Lib_Net, "name = {}, size = {}, flags = {:#x}", name != nullptr ? name : "", size,
             flags);
    if (name != nullptr &&
        strnlen(name, ORBIS_NET_DEBUG_NAME_LEN_MAX + 1) > ORBIS_NET_DEBUG_NAME_LEN_MAX) {
        return ORBIS_NET_ERROR_ENAMETOOLONG;
    }
    if (flags != 0 || size < MinPoolSize) {
        return ORBIS_NET_ERROR_EINVAL;
    }
    std::scoped_lock lock{g_pools_mutex};
    for (size_t i = 0; i < g_pools.size(); ++i) {
        if (!g_pools[i].in_use) {
            g_pools[i] = {true, size, 0};
            return FirstPoolId + static_cast<s32>(i);
        }
    }
    return ORBIS_NET_ERROR_ENFILE;
}

s32 PS4_SYSV_ABI sceNetPoolDestroy(s32 pool_id) {
    LOG_INFO(Lib_Net, "pool_id = {}", pool_id);
    std::scoped_lock lock{g_pools_mutex};
    Pool* pool = FindPool(pool_id);
    if (pool == nullptr) {
        return ORBIS_NET_ERROR_EBADF;
    }
    if (pool->users > 0) {
        return ORBIS_NET_ERROR_ENOTEMPTY;
    }
    *pool = {};
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceNetRecv(OrbisNetId s, void* buf, u64 len, s32 flags) {
    return sceNetRecvfrom(s, buf, len, flags, nullptr, nullptr);
}

static s32 sceNetRecvfromImpl(OrbisNetId s, void* buf, u64 len, s32 flags, OrbisNetSockaddr* addr,
                              u32* paddrlen) {
    const auto msg = ToHostMsgFlags(flags);
    if (msg.peeklen && buf == nullptr) {
        // MSG_PEEKLEN with no buffer: peek into our own and return the size waiting.
        std::vector<u8> scratch(static_cast<size_t>(std::min<u64>(len, MaxPeekLen)));
        return sceNetRecvfrom(s, scratch.data(), scratch.size(),
                              (flags & ~ORBIS_NET_MSG_PEEKLEN) | ORBIS_NET_MSG_PEEK, addr,
                              paddrlen);
    }
    if (buf == nullptr && len != 0) {
        return SetErrno(ORBIS_NET_EFAULT);
    }
    if (paddrlen == nullptr) {
        addr = nullptr; // FreeBSD: no length, no address, not an error
    }
    if (msg.unsupported != 0) {
        LOG_WARNING(Lib_Net, "ignoring flags {:#x}", msg.unsupported);
    }
    Core::Net::SocketInfo info{};
    if (const auto r = Core::Net::SocketGetInfo(s, &info); r.error != Error::Ok) {
        return Return(r);
    }
    if (info.p2p) {
        P2P::Endpoint from;
        u16 from_vport = 0;
        const auto r = Core::Net::P2PSocketRecvFrom(s, buf, static_cast<size_t>(len), msg.peek,
                                                    msg.dontwait, addr ? &from : nullptr,
                                                    addr ? &from_vport : nullptr, msg.waitall);
        if (r.error == Error::Ok && addr != nullptr) {
            ToOrbisP2PAddress(from, from_vport, KindOf(info), addr, paddrlen);
        }
        return Return(r);
    }
    sockaddr_storage host{};
    socklen_t host_len = sizeof(host);
    const auto r = Core::Net::SocketRecvFrom(
        s, buf, static_cast<size_t>(len), msg.host, msg.dontwait,
        addr ? reinterpret_cast<sockaddr*>(&host) : nullptr, addr ? &host_len : nullptr);
    if (r.error == Error::Ok && addr != nullptr) {
        ToOrbisSockaddr(reinterpret_cast<sockaddr*>(&host), host_len, addr, paddrlen);
    }
    return Return(r);
}

s32 PS4_SYSV_ABI sceNetRecvfrom(OrbisNetId s, void* buf, u64 len, s32 flags, OrbisNetSockaddr* addr,
                                u32* paddrlen) {
    const s32 r = sceNetRecvfromImpl(s, buf, len, flags, addr, paddrlen);
    if (r > 0) {
        CountTraffic(s, false, r);
        if (addr != nullptr && paddrlen != nullptr) {
            NoteP2PPeer(s, false, addr, *paddrlen);
        }
    }
    LOG_TRACE(Lib_Net, "s = {}, len = {}, flags = {:#x} -> {}{}", s, len, flags,
              r >= 0 ? std::to_string(r) : ErrorCodeName(r),
              r >= 0 && addr != nullptr && paddrlen != nullptr
                  ? " from " + FormatSockaddr(addr, *paddrlen)
                  : std::string{});
    return r;
}

void ReleaseResolverPool(OrbisNetId rid) {
    std::scoped_lock lock{g_pools_mutex};
    if (const auto it = g_resolver_pools.find(rid); it != g_resolver_pools.end()) {
        if (Pool* pool = FindPool(it->second)) {
            --pool->users;
        }
        g_resolver_pools.erase(it);
    }
}

s32 PS4_SYSV_ABI sceNetSend(OrbisNetId s, const void* buf, u64 len, s32 flags) {
    return sceNetSendto(s, buf, len, flags, nullptr, 0);
}

static s32 sceNetSendtoImpl(OrbisNetId s, const void* buf, u64 len, s32 flags,
                            const OrbisNetSockaddr* addr, u32 addrlen) {
    if (buf == nullptr && len != 0) {
        return SetErrno(ORBIS_NET_EFAULT);
    }
    const auto msg = ToHostMsgFlags(flags);
    if (msg.unsupported != 0) {
        LOG_WARNING(Lib_Net, "ignoring flags {:#x}", msg.unsupported);
    }
    Core::Net::SocketInfo info{};
    if (const auto r = Core::Net::SocketGetInfo(s, &info); r.error != Error::Ok) {
        return Return(r);
    }
    if (info.type != SOCK_STREAM) {
        Core::Net::SocketAttributes attributes;
        Core::Net::SocketGetAttributes(s, &attributes);
        const s32 limit = info.type == SOCK_RAW     ? MaxRawSend
                          : attributes.snd_buf != 0 ? attributes.snd_buf
                                                    : DefaultSendBuffer(info.type);
        if (len > static_cast<u64>(limit)) {
            return SetErrno(ORBIS_NET_EMSGSIZE);
        }
    }
    if (addr != nullptr && info.connected) {
        if (info.type != SOCK_STREAM) {
            return SetErrno(ORBIS_NET_EISCONN);
        }
        addr = nullptr;
        addrlen = 0;
    }
    if (info.p2p) {
        P2P::Endpoint to;
        u16 to_vport = 0;
        if (addr != nullptr) {
            if (const int e = ToP2PAddress(addr, addrlen, KindOf(info), &to, &to_vport); e != 0) {
                return SetErrno(e);
            }
            if (info.type == SOCK_DGRAM && !IsCompleteP2PAddress(*addr, P2PKind::Datagram)) {
                return SetErrno(ORBIS_NET_EADDRNOTAVAIL);
            }
        }
        if ((msg.crypto || msg.signature) && info.type == SOCK_STREAM) {
            LOG_WARNING(Lib_Net,
                        "per-message protection ignored on a stream (fixed per connection)");
        }
        return Return(Core::Net::P2PSocketSendTo(s, buf, static_cast<size_t>(len), msg.dontwait,
                                                 addr ? &to : nullptr, to_vport,
                                                 {msg.crypto, msg.signature}));
    }
    sockaddr_storage host{};
    socklen_t host_len = 0;
    if (addr != nullptr) {
        if (const int e = ToHostSockaddr(addr, addrlen, &host, &host_len); e != 0) {
            return SetErrno(e);
        }
    }
    return Return(Core::Net::SocketSendTo(s, buf, static_cast<size_t>(len), msg.host, msg.dontwait,
                                          addr ? reinterpret_cast<sockaddr*>(&host) : nullptr,
                                          host_len));
}

s32 PS4_SYSV_ABI sceNetSendto(OrbisNetId s, const void* buf, u64 len, s32 flags,
                              const OrbisNetSockaddr* addr, u32 addrlen) {
    const s32 r = sceNetSendtoImpl(s, buf, len, flags, addr, addrlen);
    if (r > 0) {
        CountTraffic(s, true, r);
        NoteP2PPeer(s, true, addr, addrlen);
    }
    LOG_TRACE(Lib_Net, "s = {}, len = {}, flags = {:#x}, to = {} -> {}", s, len, flags,
              addr != nullptr ? FormatSockaddr(addr, addrlen) : "connected peer",
              r >= 0 ? std::to_string(r) : ErrorCodeName(r));
    return r;
}

s32 PS4_SYSV_ABI sceNetSetsockopt(OrbisNetId s, s32 level, s32 optname, const void* optval,
                                  u32 optlen) {
    if (optval != nullptr && optlen >= sizeof(s32)) {
        s32 logged;
        std::memcpy(&logged, optval, sizeof(logged));
        LOG_DEBUG(Lib_Net, "s = {}, {} = {} (optlen {})", s, OptionName(level, optname), logged,
                  optlen);
    } else {
        LOG_DEBUG(Lib_Net, "s = {}, {} (optlen {})", s, OptionName(level, optname), optlen);
    }
    if (optval == nullptr && optlen != 0) {
        return SetErrno(ORBIS_NET_EFAULT);
    }
    Core::Net::SocketInfo info{};
    if (const auto r = Core::Net::SocketGetInfo(s, &info); r.error != Error::Ok) {
        return Return(r);
    }

    const OptionRule* rule = FindOptionRule(level, optname);
    if (rule == nullptr || !rule->set) {
        return SetErrno(ORBIS_NET_ENOPROTOOPT);
    }

    // Multicast TTL/loop also accept a single byte.
    s32 value = 0;
    bool has_int = false;
    if (optval != nullptr && optlen >= sizeof(s32)) {
        std::memcpy(&value, optval, sizeof(value));
        has_int = true;
    } else if (optval != nullptr && optlen == 1 && rule->byte_or_int) {
        value = *static_cast<const u8*>(optval);
        has_int = true;
    }
    const auto store = [&](s32 v) {
        return Return(Core::Net::SocketUpdateAttributes(
            s, [&](Core::Net::SocketAttributes& a) { a.stored_options[{level, optname}] = v; }));
    };

    if (!(rule->valid_for & KindBit(info))) {
        if (!rule->others_ignored) {
            return SetErrno(ORBIS_NET_EPROCUNAVAIL);
        }
        return has_int ? store(value) : ORBIS_OK;
    }

    if (level == ORBIS_NET_SOL_SOCKET) {
        switch (optname) {
        case ORBIS_NET_SO_NBIO:
            return has_int ? Return(Core::Net::SocketSetNonBlocking(s, value != 0))
                           : SetErrno(ORBIS_NET_EINVAL);
        case ORBIS_NET_SO_RCVTIMEO:
        case ORBIS_NET_SO_SNDTIMEO:
        case ORBIS_NET_SO_CONNECTTIMEO:
        case ORBIS_NET_SO_ACCEPTTIMEO: {
            if (!has_int) {
                return SetErrno(ORBIS_NET_EINVAL);
            }
            // Microseconds, <= 0 means no timeout.
            const std::chrono::microseconds timeout{std::max(value, 0)};
            switch (optname) {
            case ORBIS_NET_SO_RCVTIMEO:
                return Return(Core::Net::SocketSetRecvTimeout(s, timeout));
            case ORBIS_NET_SO_SNDTIMEO:
                return Return(Core::Net::SocketSetSendTimeout(s, timeout));
            case ORBIS_NET_SO_CONNECTTIMEO:
                return Return(Core::Net::SocketSetConnectTimeout(s, timeout));
            default:
                return Return(Core::Net::SocketSetAcceptTimeout(s, timeout));
            }
        }
        case BsdRcvTimeo:
        case BsdSndTimeo: {
            const auto timeout = ReadTimeval(optval, optlen);
            if (!timeout) {
                return SetErrno(ORBIS_NET_EINVAL);
            }
            return Return(optname == BsdRcvTimeo ? Core::Net::SocketSetRecvTimeout(s, *timeout)
                                                 : Core::Net::SocketSetSendTimeout(s, *timeout));
        }
        case ORBIS_NET_SO_REUSEADDR:
            return has_int ? Return(Core::Net::SocketSetReuseAddr(s, value != 0))
                           : SetErrno(ORBIS_NET_EINVAL);
        case ORBIS_NET_SO_REUSEPORT:
            if (!has_int) {
                return SetErrno(ORBIS_NET_EINVAL);
            }
            if (!info.p2p) {
                Core::Net::SocketSetReusePort(s, value != 0);
            }
            return store(value);
        case ORBIS_NET_SO_USECRYPTO:
        case ORBIS_NET_SO_USESIGNATURE: {
            if (!has_int) {
                return SetErrno(ORBIS_NET_EINVAL);
            }
            bool crypto = false;
            bool signature = false;
            Core::Net::P2PSocketGetProtection(s, &crypto, &signature);
            (optname == ORBIS_NET_SO_USECRYPTO ? crypto : signature) = value != 0;
            return Return(Core::Net::P2PSocketSetProtection(s, crypto, signature));
        }
        case ORBIS_NET_SO_SNDBUF:
        case ORBIS_NET_SO_RCVBUF: {
            if (!has_int || value <= 0) {
                return SetErrno(ORBIS_NET_EINVAL);
            }
            value = std::min(value, MaxSocketBuffer);
            Core::Net::SocketUpdateAttributes(s, [&](Core::Net::SocketAttributes& a) {
                (optname == ORBIS_NET_SO_SNDBUF ? a.snd_buf : a.rcv_buf) = value;
            });
            if (info.p2p || KindBit(info) == KindRaw) {
                return ORBIS_OK; // meaningless for RAW
            }
            break;
        }
        case ORBIS_NET_SO_POLICY:
            if (!has_int ||
                (value != ORBIS_NET_SOCK_POLICY_NA && (value < ORBIS_NET_SOCK_POLICY_NUM_MIN ||
                                                       value > ORBIS_NET_SOCK_POLICY_NUM_MAX))) {
                return SetErrno(ORBIS_NET_EINVAL);
            }
            return Return(Core::Net::SocketUpdateAttributes(
                s, [&](Core::Net::SocketAttributes& a) { a.policy = value; }));
        case ORBIS_NET_SO_PRIORITY:
            if (!has_int || value < ORBIS_NET_SOCK_PRIORITY_NUM_USER_MIN ||
                value > ORBIS_NET_SOCK_PRIORITY_NUM_USER_MAX) {
                return SetErrno(ORBIS_NET_EINVAL);
            }
            return Return(Core::Net::SocketUpdateAttributes(
                s, [&](Core::Net::SocketAttributes& a) { a.priority = value; }));
        case ORBIS_NET_SO_NAME: {
            const auto* text = static_cast<const char*>(optval);
            const size_t length = text ? strnlen(text, optlen) : 0;
            if (length > static_cast<size_t>(ORBIS_NET_DEBUG_NAME_LEN_MAX)) {
                return SetErrno(ORBIS_NET_ENAMETOOLONG);
            }
            return Return(Core::Net::SocketUpdateAttributes(s, [&](Core::Net::SocketAttributes& a) {
                a.name = {};
                std::memcpy(a.name.data(), text, length);
            }));
        }
        case ORBIS_NET_SO_ONESBCAST:
            // TODO: 255.255.255.255 isn't converted to the interface broadcast address. Hosts
            // deliver it on the LAN anyway.
            return has_int ? store(value) : SetErrno(ORBIS_NET_EINVAL);
        default:
            break;
        }
    }
    if (level == ORBIS_NET_IPPROTO_UDP && optname == ORBIS_NET_UDP_SND_ON_SUSPEND) {
        return SetSendOnSuspend(s, info, optval, optlen);
    }
    if (level == ORBIS_NET_IPPROTO_TCP && optname == ORBIS_NET_TCP_MSS_TO_ADVERTISE) {
        // 0 means the interface MSS.
        if (!has_int || (value != 0 && value < 216)) {
            return SetErrno(ORBIS_NET_EINVAL);
        }
    }

    const auto option = ToHostOption(level, optname);
    if (level == ORBIS_NET_SOL_SOCKET && optname == ORBIS_NET_SO_LINGER && info.p2p) {
        // Stored whole so getsockopt can return it.
        // TODO: not applied on P2P TCP close.
        if (optlen < sizeof(OrbisNetLinger)) {
            return SetErrno(ORBIS_NET_EINVAL);
        }
        OrbisNetLinger guest;
        std::memcpy(&guest, optval, sizeof(guest));
        return Return(Core::Net::SocketUpdateAttributes(s, [&](Core::Net::SocketAttributes& a) {
            a.stored_options[{level, optname}] = guest.l_onoff;
            a.stored_options[{level, LingerSecondsKey}] = guest.l_linger;
        }));
    }
#ifdef _WIN32
    if (level == ORBIS_NET_IPPROTO_TCP && optname == ORBIS_NET_TCP_MAXSEG && !info.p2p) {
        // Windows can read TCP_MAXSEG but not set it, so just store it.
        if (!has_int) {
            return SetErrno(ORBIS_NET_EINVAL);
        }
        return store(value);
    }
#endif
    if (info.p2p || !option || rule->stored) {
        if (!has_int) {
            return SetErrno(ORBIS_NET_EINVAL);
        }
        if (!info.p2p && level == ORBIS_NET_IPPROTO_IP && optname == IpDontFrag) {
            if (const int e = SetHostDontFragment(s, value != 0); e != 0) {
                return SetErrno(e);
            }
        }
        return store(value);
    }
    switch (option->value) {
    case OptionValue::Int: {
        if (!has_int) {
            return SetErrno(ORBIS_NET_EINVAL);
        }
        const int host_value = value;
        return Return(Core::Net::SocketSetHostOption(s, option->level, option->name, &host_value,
                                                     sizeof(host_value)));
    }
    case OptionValue::Linger: {
        if (optlen < sizeof(OrbisNetLinger)) {
            return SetErrno(ORBIS_NET_EINVAL);
        }
        OrbisNetLinger guest;
        std::memcpy(&guest, optval, sizeof(guest));
        linger host{};
        host.l_onoff = static_cast<decltype(host.l_onoff)>(guest.l_onoff);
        host.l_linger = static_cast<decltype(host.l_linger)>(guest.l_linger);
        return Return(
            Core::Net::SocketSetHostOption(s, option->level, option->name, &host, sizeof(host)));
    }
    case OptionValue::Raw:
        if (level == ORBIS_NET_IPPROTO_IP &&
            (optname == ORBIS_NET_IP_ADD_MEMBERSHIP || optname == ORBIS_NET_IP_DROP_MEMBERSHIP)) {
            return SetMembership(s, optname == ORBIS_NET_IP_ADD_MEMBERSHIP, *option, optval,
                                 optlen);
        }
        return Return(Core::Net::SocketSetHostOption(s, option->level, option->name, optval,
                                                     static_cast<socklen_t>(optlen)));
    }
    return SetErrno(ORBIS_NET_ENOPROTOOPT);
}

static OrbisNetId sceNetSocketImpl(const char* name, s32 family, s32 type, s32 protocol) {
    int error = 0;
    const auto kind = ToHostSocketKind(family, type, protocol, &error);
    if (!kind) {
        return SetErrno(error);
    }
    // Names over 31 chars are ENAMETOOLONG, not truncated.
    if (name != nullptr &&
        strnlen(name, ORBIS_NET_DEBUG_NAME_LEN_MAX + 1) > ORBIS_NET_DEBUG_NAME_LEN_MAX) {
        return SetErrno(ORBIS_NET_ENAMETOOLONG);
    }
    if (kind->p2p && !EnsureP2PTransport()) {
        return SetErrno(ORBIS_NET_EADDRINUSE); // P2P port taken
    }
    const auto r = kind->p2p ? Core::Net::P2PSocketCreate(kind->family, kind->type == SOCK_STREAM)
                             : Core::Net::SocketCreate(kind->family, kind->type, kind->protocol);
    if (r.error == Error::Ok && name != nullptr) {
        Core::Net::SocketUpdateAttributes(static_cast<s32>(r.value),
                                          [&](Core::Net::SocketAttributes& a) {
                                              std::strncpy(a.name.data(), name, a.name.size() - 1);
                                          });
    }
    return Return(r);
}

OrbisNetId PS4_SYSV_ABI sceNetSocket(const char* name, s32 family, s32 type, s32 protocol) {
    const OrbisNetId r = sceNetSocketImpl(name, family, type, protocol);
    LOG_INFO(Lib_Net, "'{}' family {} {} protocol {} -> {}", name != nullptr ? name : "", family,
             SocketTypeName(type), protocol, r >= 0 ? std::to_string(r) : ErrorCodeName(r));
    return r;
}

s32 PS4_SYSV_ABI sceNetSocketClose(OrbisNetId s) {
    const auto r = Core::Net::SocketClose(s);
    if (r.error == Error::Ok) {
        LogSocketClosed(s);
    }
    return Return(r);
}

s32 PS4_SYSV_ABI sceNetTerm() {
    LOG_INFO(Lib_Net, "called");
    return ORBIS_OK;
}

namespace {} // namespace

void SetKernelErrnoHook(void (*hook)(int orbis_errno)) {
    g_kernel_errno_hook.store(hook);
}

SystemHooks GetSystemHooks() {
    std::scoped_lock lock{g_hooks_mutex};
    return g_hooks;
}

void SetSystemHooks(SystemHooks hooks) {
    SetResolverOnlineCheck(hooks.is_online);
    std::scoped_lock lock{g_hooks_mutex};
    g_hooks = std::move(hooks);
}

void RegisterLib(Core::Loader::SymbolsResolver* sym) {
    LIB_FUNCTION("PIWqhn9oSxc", "libSceNet", 1, "libSceNet", sceNetAccept);
    LIB_FUNCTION("bErx49PgxyY", "libSceNet", 1, "libSceNet", sceNetBind);
    LIB_FUNCTION("OXXX4mUk3uk", "libSceNet", 1, "libSceNet", sceNetConnect);
    LIB_FUNCTION("ZVw46bsasAk", "libSceNet", 1, "libSceNet", sceNetEpollControl);
    LIB_FUNCTION("SF47kB2MNTo", "libSceNet", 1, "libSceNet", sceNetEpollCreate);
    LIB_FUNCTION("Inp1lfL+Jdw", "libSceNet", 1, "libSceNet", sceNetEpollDestroy);
    LIB_FUNCTION("drjIbDbA7UQ", "libSceNet", 1, "libSceNet", sceNetEpollWait);
    LIB_FUNCTION("HQOwnfMGipQ", "libSceNet", 1, "libSceNet", sceNetErrnoLoc);
    LIB_FUNCTION("iWQWrwiSt8A", "libSceNet", 1, "libSceNet", sceNetHtons);
    LIB_FUNCTION("8Kcp5d-q1Uo", "libSceNet", 1, "libSceNet", sceNetInetPton);
    LIB_FUNCTION("Nlev7Lg8k3A", "libSceNet", 1, "libSceNet", sceNetInit);
    LIB_FUNCTION("kOj1HiAGE54", "libSceNet", 1, "libSceNet", sceNetListen);
    LIB_FUNCTION("Rbvt+5Y2iEw", "libSceNet", 1, "libSceNet", sceNetNtohs);
    LIB_FUNCTION("dgJBaeJnGpo", "libSceNet", 1, "libSceNet", sceNetPoolCreate);
    LIB_FUNCTION("K7RlrTkI-mw", "libSceNet", 1, "libSceNet", sceNetPoolDestroy);
    LIB_FUNCTION("9wO9XrMsNhc", "libSceNet", 1, "libSceNet", sceNetRecv);
    LIB_FUNCTION("beRjXBn-z+o", "libSceNet", 1, "libSceNet", sceNetSend);
    LIB_FUNCTION("2mKX2Spso7I", "libSceNet", 1, "libSceNet", sceNetSetsockopt);
    LIB_FUNCTION("Q4qBuN-c0ZM", "libSceNet", 1, "libSceNet", sceNetSocket);
    LIB_FUNCTION("45ggEzakPJQ", "libSceNet", 1, "libSceNet", sceNetSocketClose);
    LIB_FUNCTION("cTGkc6-TBlI", "libSceNet", 1, "libSceNet", sceNetTerm);
};

} // namespace Libraries::Net
