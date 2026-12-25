// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <functional>
#include <memory>

#include "common/types.h"
#include "core/libraries/net/net_types.h"

namespace Core::Loader {
class SymbolsResolver;
}

namespace Libraries::Net {

OrbisNetId PS4_SYSV_ABI sceNetAccept(OrbisNetId s, OrbisNetSockaddr* addr, u32* paddrlen);
s32 PS4_SYSV_ABI sceNetBind(OrbisNetId s, const OrbisNetSockaddr* addr, u32 addrlen);
s32 PS4_SYSV_ABI sceNetConnect(OrbisNetId s, const OrbisNetSockaddr* addr, u32 addrlen);
s32 PS4_SYSV_ABI sceNetEpollControl(OrbisNetId eid, s32 op, OrbisNetId id,
                                    OrbisNetEpollEvent* event);
OrbisNetId PS4_SYSV_ABI sceNetEpollCreate(const char* name, s32 flags);
s32 PS4_SYSV_ABI sceNetEpollDestroy(OrbisNetId eid);
s32 PS4_SYSV_ABI sceNetEpollWait(OrbisNetId eid, OrbisNetEpollEvent* events, s32 maxevents,
                                 s32 timeout_us);
s32* PS4_SYSV_ABI sceNetErrnoLoc();
u16 PS4_SYSV_ABI sceNetHtons(u16 host16);
s32 PS4_SYSV_ABI sceNetInetPton(s32 af, const char* src, void* dst);
s32 PS4_SYSV_ABI sceNetInit();
s32 PS4_SYSV_ABI sceNetListen(OrbisNetId s, s32 backlog);
u32 PS4_SYSV_ABI sceNetNtohl(u32 net32);
u16 PS4_SYSV_ABI sceNetNtohs(u16 net16);
s32 PS4_SYSV_ABI sceNetPoolCreate(const char* name, s32 size, s32 flags);
s32 PS4_SYSV_ABI sceNetPoolDestroy(s32 pool_id);
s32 PS4_SYSV_ABI sceNetRecv(OrbisNetId s, void* buf, u64 len, s32 flags);
s32 PS4_SYSV_ABI sceNetRecvfrom(OrbisNetId s, void* buf, u64 len, s32 flags, OrbisNetSockaddr* addr,
                                u32* paddrlen);
s32 PS4_SYSV_ABI sceNetSend(OrbisNetId s, const void* buf, u64 len, s32 flags);
s32 PS4_SYSV_ABI sceNetSendto(OrbisNetId s, const void* buf, u64 len, s32 flags,
                              const OrbisNetSockaddr* addr, u32 addrlen);
s32 PS4_SYSV_ABI sceNetSetsockopt(OrbisNetId s, s32 level, s32 optname, const void* optval,
                                  u32 optlen);
OrbisNetId PS4_SYSV_ABI sceNetSocket(const char* name, s32 family, s32 type, s32 protocol);
s32 PS4_SYSV_ABI sceNetSocketClose(OrbisNetId s);
s32 PS4_SYSV_ABI sceNetTerm();

void RegisterLib(Core::Loader::SymbolsResolver* sym);

struct SystemHooks {
    std::function<bool()> is_online;
    std::function<bool(std::array<u8, 6>* mac)> mac_address;
    std::function<u16()> p2p_port;
    std::function<void(u16 bound_port)> p2p_started;
    std::function<void(u16 bound_port)> p2p_stopped;
    std::function<u32()> public_addr;
};
void SetSystemHooks(SystemHooks hooks);
SystemHooks GetSystemHooks();
void SetKernelErrnoHook(void (*hook)(int orbis_errno));
void ReleaseResolverPool(OrbisNetId rid);

} // namespace Libraries::Net