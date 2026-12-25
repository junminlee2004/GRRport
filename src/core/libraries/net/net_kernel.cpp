// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <cstring>
#include <source_location>
#include <vector>

#include "common/logging/log.h"
#include "common/singleton.h"
#include "core/emulator_settings.h"
#include "core/file_sys/fs.h"
#include "core/libraries/kernel/file_system.h"
#include "core/libraries/kernel/kernel.h"
#include "core/libraries/net/net.h"
#include "core/libraries/net/net_error.h"
#include "core/libraries/net/net_kernel.h"
#include "core/libraries/net/net_log.h"
#include "core/libraries/net/net_resolver.h"
#include "core/libraries/net/net_translate.h"
#include "core/libraries/net/net_upnp.h"
#include "core/libraries/net/net_util.h"
#include "core/net/guest_net.h"

namespace Libraries::Net {

namespace {

using FDTable = Common::Singleton<Core::FileSys::HandleTable>;
using Core::Net::Host::Error;

s64 Posix(s64 result) {
    if (result < 0) {
        *Libraries::Kernel::__Error() = *sceNetErrnoLoc();
        return -1;
    }
    return result;
}

class KeepNetErrno {
public:
    KeepNetErrno() : saved_{*sceNetErrnoLoc()} {}
    ~KeepNetErrno() {
        *sceNetErrnoLoc() = saved_;
    }
    KeepNetErrno(const KeepNetErrno&) = delete;
    KeepNetErrno& operator=(const KeepNetErrno&) = delete;

private:
    s32 saved_;
};

s32 PosixError(int orbis_errno,
               const std::source_location where = std::source_location::current()) {
    *Libraries::Kernel::__Error() = orbis_errno;
    LogFailure(orbis_errno, where);
    return -1;
}

bool IsNetObject(s32 fd) {
    return Core::Net::GetObjectKind(fd).has_value();
}

} // namespace

void InstallKernelIntegration() {
    // Every net object is a Socket entry, Core::Net knows the real kind.
    Core::Net::SetIdAllocator({
        .allocate =
            [] {
                auto* table = FDTable::Instance();
                const int fd = table->CreateHandle();
                auto* file = table->GetFile(fd);
                file->type = Core::FileSys::FileType::Socket;
                file->m_guest_name = "net";
                file->is_opened = true;
                return fd;
            },
        .release = [](s32 fd) { FDTable::Instance()->DeleteHandle(fd); },
    });
    SetKernelErrnoHook([](int orbis_errno) { *Libraries::Kernel::__Error() = orbis_errno; });
    SetSystemHooks({
        .is_online = [] { return EmulatorSettings.IsConnectedToNetwork(); },
        .mac_address =
            [](std::array<u8, 6>* mac) {
                auto* netinfo = Common::Singleton<NetUtil::NetUtilInternal>::Instance();
                if (!netinfo->RetrieveEthernetAddr()) {
                    return false;
                }
                *mac = netinfo->GetEthernetAddr();
                return true;
            },
        .p2p_port =
            [] {
                const int port = EmulatorSettings.GetP2PPort();
                if (port < 0 || port > 0xffff) {
                    LOG_WARNING(Lib_Net, "p2p_port {} is not a UDP port, using 3658", port);
                    return u16{3658};
                }
                return static_cast<u16>(port);
            },
        .p2p_started =
            [](u16 port) {
                if (!EmulatorSettings.IsConnectedToNetwork() || !EmulatorSettings.IsUPnPEnabled()) {
                    LOG_INFO(Lib_Net, "P2P on UDP port {}: UPnP forwarding off", port);
                    return;
                }
                LOG_INFO(Lib_Net, "P2P on UDP port {}: asking the router to forward it (UPnP)",
                         port);
                auto& upnp = UPnPClient::Instance();
                upnp.Start(); // no-op if NP already started it
                upnp.MapPortAsync(port);
            },
        .p2p_stopped =
            [](u16 port) {
                LOG_DEBUG(Lib_Net, "P2P on UDP port {} stopped: removing any UPnP mapping", port);
                UPnPClient::Instance().UnmapPort(port);
            },
        .public_addr =
            [] {
                // Prefer the router's answer over the NP server's.
                if (const u32 upnp = UPnPClient::Instance().GetExternalIp(); upnp != 0) {
                    return upnp;
                }
                return Common::Singleton<NetUtil::NetUtilInternal>::Instance()->GetExternalIp();
            },
    });
}

s32 KernelClose(s32 fd) {
    const auto kind = Core::Net::GetObjectKind(fd);
    LOG_DEBUG(Lib_Net, "close({}): {}", fd,
              !kind                                       ? "not a net object"
              : *kind == Core::Net::NetObjectKind::Socket ? "socket"
              : *kind == Core::Net::NetObjectKind::Epoll  ? "epoll"
                                                          : "resolver");
    if (!kind) {
        return PosixError(ORBIS_NET_EBADF);
    }
    if (*kind == Core::Net::NetObjectKind::External) {
        const int e = DestroyResolver(fd);
        if (e != 0) {
            return PosixError(e);
        }
        ReleaseResolverPool(fd);
        return 0;
    }
    const auto r = Core::Net::CloseObject(fd);
    if (r.error == Error::Ok && *kind == Core::Net::NetObjectKind::Socket) {
        LogSocketClosed(fd);
    }
    return r.error == Error::Ok ? 0 : PosixError(ToOrbisErrno(r.error));
}

s64 KernelRead(s32 fd, void* buf, u64 nbytes) {
    const KeepNetErrno keep;
    if (Core::Net::GetObjectKind(fd) != Core::Net::NetObjectKind::Socket) {
        return PosixError(ORBIS_NET_EBADF);
    }
    return Posix(sceNetRecvfrom(fd, buf, nbytes, 0, nullptr, nullptr));
}

s64 KernelWrite(s32 fd, const void* buf, u64 nbytes) {
    const KeepNetErrno keep;
    if (Core::Net::GetObjectKind(fd) != Core::Net::NetObjectKind::Socket) {
        return PosixError(ORBIS_NET_EBADF);
    }
    return Posix(sceNetSendto(fd, buf, nbytes, 0, nullptr, 0));
}

s32 KernelFstat(s32 fd, Libraries::Kernel::OrbisKernelStat* sb) {
    if (!sb) {
        return PosixError(ORBIS_NET_EFAULT);
    }
    if (!IsNetObject(fd)) {
        return PosixError(ORBIS_NET_EBADF);
    }
    std::memset(sb, 0, sizeof(*sb));
    sb->st_mode = 0140000u | 0777u;
    sb->st_nlink = 1;
    sb->st_blksize = 4096;
    sb->st_size = 0;
    return 0;
}

// libkernel / libScePosix socket calls

} // namespace Libraries::Net
