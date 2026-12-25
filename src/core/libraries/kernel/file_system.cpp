// SPDX-FileCopyrightText: Copyright 2025-2026 shadPS4 Emulator Project
// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <chrono>
#include <climits>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <mutex>
#include <unordered_map>

#ifdef _WIN32
#include <sys/utime.h>
#else
#include <sys/time.h>
#endif
#include <ranges>
#include <thread>
#include <vector>
#include <magic_enum/magic_enum.hpp>

#include "common/assert.h"
#include "common/error.h"
#include "common/logging/log.h"
#include "common/scope_exit.h"
#include "common/singleton.h"
#include "core/file_sys/devices/console_device.h"
#include "core/file_sys/devices/deci_tty_device.h"
#include "core/file_sys/devices/logger.h"
#include "core/file_sys/devices/nop_device.h"
#include "core/file_sys/devices/random_device.h"
#include "core/file_sys/devices/rng_device.h"
#include "core/file_sys/devices/srandom_device.h"
#include "core/file_sys/devices/urandom_device.h"
#include "core/file_sys/devices/zero_device.h"
#include "core/file_sys/directories/normal_directory.h"
#include "core/file_sys/directories/pfs_directory.h"
#include "core/file_sys/fs.h"
#include "core/libraries/kernel/file_system.h"
#include "core/libraries/kernel/orbis_error.h"
#include "core/libraries/kernel/posix_error.h"
#include "core/libraries/libs.h"
#include "core/libraries/net/net_kernel.h"
#include "core/memory.h"
#include "kernel.h"

#ifdef _WIN32
#include <io.h>
#include <winsock2.h>
#else
#include <sys/select.h>
#include <sys/stat.h>
#endif

namespace D = Core::Devices;
namespace fs = std::filesystem;
using FactoryDevice = std::function<std::shared_ptr<D::BaseDevice>(u32, const char*, int, u16)>;

#define GET_DEVICE_FD(fd)                                                                          \
    [](u32, const char*, int, u16) {                                                               \
        return Common::Singleton<Core::FileSys::HandleTable>::Instance()->GetFile(fd)->device;     \
    }

// prefix path, only dev devices
static std::map<std::string, FactoryDevice> available_device = {
    // clang-format off
    {"/dev/stdin", GET_DEVICE_FD(0)},
    {"/dev/stdout", GET_DEVICE_FD(1)},
    {"/dev/stderr", GET_DEVICE_FD(2)},

    {"/dev/fd/0", GET_DEVICE_FD(0)},
    {"/dev/fd/1", GET_DEVICE_FD(1)},
    {"/dev/fd/2", GET_DEVICE_FD(2)},

    {"/dev/deci_stdin", GET_DEVICE_FD(0)},
    {"/dev/deci_stdout", GET_DEVICE_FD(1)},
    {"/dev/deci_stderr", GET_DEVICE_FD(2)},

    {"/dev/null", &D::NopDevice::Create},

    {"/dev/urandom",  &D::URandomDevice::Create },
    {"/dev/random",   &D::RandomDevice::Create },
    {"/dev/srandom",  &D::SRandomDevice::Create },
    {"/dev/console",  &D::ConsoleDevice::Create },
    {"/dev/deci_tty6",&D::DeciTtyDevice::Create },
    {"/dev/deci_tty7",&D::DeciTtyDevice::Create },
    {"/dev/rng",      &D::RngDevice::Create },
    {"/dev/zero",  &D::ZeroDevice::Create },
    // clang-format on
};

namespace Libraries::Kernel {

namespace {

struct FlockState {
    std::mutex mtx;
    std::condition_variable cv;
    bool is_exclusive = false;
    Core::FileSys::File* exclusive_owner = nullptr;
    std::unordered_map<Core::FileSys::File*, u32> shared_holders;
    u32 total_waiters = 0;
};

std::mutex g_flock_map_mtx;
std::unordered_map<std::string, std::shared_ptr<FlockState>> g_flock_states;

std::string GetFileLockKey(Core::FileSys::File* file) {
    if (!file->m_host_name.empty()) {
        return file->m_host_name.string();
    }
    return file->m_guest_name;
}

void ReleaseFlockState(Core::FileSys::File* file) {
    const std::string key = GetFileLockKey(file);
    std::shared_ptr<FlockState> state;
    {
        std::scoped_lock lock{g_flock_map_mtx};
        auto it = g_flock_states.find(key);
        if (it != g_flock_states.end()) {
            state = it->second;
        }
    }
    if (state) {
        std::scoped_lock lock{state->mtx};
        bool changed = false;
        if (state->is_exclusive && state->exclusive_owner == file) {
            state->is_exclusive = false;
            state->exclusive_owner = nullptr;
            changed = true;
        }
        if (state->shared_holders.erase(file) > 0) {
            changed = true;
        }
        if (changed) {
            state->cv.notify_all();
        }
        if (!state->is_exclusive && state->shared_holders.empty() && state->total_waiters == 0) {
            std::scoped_lock map_lock{g_flock_map_mtx};
            if (!state->is_exclusive && state->shared_holders.empty() &&
                state->total_waiters == 0) {
                g_flock_states.erase(key);
            }
        }
    }
}

} // anonymous namespace

s32 PS4_SYSV_ABI open(const char* raw_path, s32 flags, u16 mode) {
    if (raw_path == nullptr) {
        *__Error() = POSIX_EFAULT;
        return -1;
    }

    LOG_INFO(Kernel_Fs, "path = {} flags = {:#x} mode = {:#o}", raw_path, flags, mode);

    if (raw_path[0] == '\0') {
        *__Error() = POSIX_ENOENT;
        return -1;
    }

    auto* h = Common::Singleton<Core::FileSys::HandleTable>::Instance();
    auto* mnt = Common::Singleton<Core::FileSys::MntPoints>::Instance();

    bool read = (flags & 0x3) == ORBIS_KERNEL_O_RDONLY;
    bool write = (flags & 0x3) == ORBIS_KERNEL_O_WRONLY;
    bool rdwr = (flags & 0x3) == ORBIS_KERNEL_O_RDWR;

    if (!read && !write && !rdwr) {
        // Start by checking for invalid flags.
        *__Error() = POSIX_EINVAL;
        LOG_ERROR(Kernel_Fs, "Opening path {} failed, invalid flags {:#x}", raw_path, flags);
        return -1;
    }

    if (strlen(raw_path) > 255) {
        *__Error() = POSIX_ENAMETOOLONG;
        LOG_ERROR(Kernel_Fs, "Opening path {} failed, path is too long", raw_path);
        return -1;
    }

    bool nonblock = (flags & ORBIS_KERNEL_O_NONBLOCK) != 0;
    bool append = (flags & ORBIS_KERNEL_O_APPEND) != 0;
    // Flags fsync and sync behave the same
    bool sync = (flags & ORBIS_KERNEL_O_SYNC) != 0 || (flags & ORBIS_KERNEL_O_FSYNC) != 0;
    bool create = (flags & ORBIS_KERNEL_O_CREAT) != 0;
    bool truncate = (flags & ORBIS_KERNEL_O_TRUNC) != 0;
    bool excl = (flags & ORBIS_KERNEL_O_EXCL) != 0;
    bool dsync = (flags & ORBIS_KERNEL_O_DSYNC) != 0;
    bool direct = (flags & ORBIS_KERNEL_O_DIRECT) != 0;
    bool directory = (flags & ORBIS_KERNEL_O_DIRECTORY) != 0;

    if (truncate && !write && !rdwr) {
        *__Error() = POSIX_EINVAL;
        LOG_ERROR(Kernel_Fs, "Opening path {} failed, O_TRUNC specified without write access",
                  raw_path);
        return -1;
    }

    if (sync || direct || dsync || nonblock) {
        LOG_WARNING(Kernel_Fs, "flags {:#x} not fully handled", flags);
    }

    const auto sanitized_path = Core::FileSys::MntPoints::SanitizeGuestPath(raw_path);
    if (!sanitized_path) {
        *__Error() = POSIX_EINVAL;
        LOG_ERROR(Kernel_Fs, "Opening path {} failed, invalid path", raw_path);
        return -1;
    }
    const std::string& path = *sanitized_path;
    u32 handle = h->CreateHandle();
    auto* file = h->GetFile(handle);

    if (path.starts_with("/dev/")) {
        for (const auto& [prefix, factory] : available_device) {
            if (path == prefix) {
                file->is_opened = true;
                file->type = Core::FileSys::FileType::Device;
                file->m_guest_name = path;
                file->device = factory(handle, path.data(), flags, mode);
                return handle;
            }
        }
    }

    bool read_only = false;
    file->m_guest_name = path;
    file->m_host_name = mnt->GetHostPath(file->m_guest_name, &read_only);
    bool exists = mnt->Exists(file->m_guest_name);

    if (create) {
        if (excl && exists) {
            // Error if file exists
            h->DeleteHandle(handle);
            *__Error() = POSIX_EEXIST;
            LOG_ERROR(Kernel_Fs, "Creating {} failed, file already exists", raw_path);
            return -1;
        }

        if (!exists) {
            if (read_only) {
                // Can't create files in a read only directory
                h->DeleteHandle(handle);
                *__Error() = POSIX_EROFS;
                LOG_ERROR(Kernel_Fs, "Creating {} failed, path is read-only", raw_path);
                return -1;
            }
            const auto parent = fs::path(file->m_guest_name).parent_path().generic_string();
            if (!mnt->IsDirectory(parent)) {
                h->DeleteHandle(handle);
                *__Error() = mnt->Exists(parent) ? POSIX_ENOTDIR : POSIX_ENOENT;
                LOG_ERROR(Kernel_Fs, "Creating {} failed, parent is not a directory", raw_path);
                return -1;
            }
            // Create a file if it doesn't exist
            Common::FS::IOFile out(file->m_host_name, Common::FS::FileAccessMode::Create);
        }
    } else if (!exists) {
        // If we're not creating a file, and it doesn't exist, return ENOENT
        h->DeleteHandle(handle);
        *__Error() = POSIX_ENOENT;
        LOG_ERROR(Kernel_Fs, "Opening path {} failed, file does not exist", raw_path);
        return -1;
    }

    if (mnt->IsDirectory(file->m_guest_name) || directory) {
        // Directories can be opened even if the directory flag isn't set.
        // In these cases, error behavior is identical to the directory code path.
        directory = true;
    }

    if (directory) {
        if (!mnt->IsDirectory(file->m_guest_name)) {
            // If the opened file is not a directory, return ENOTDIR.
            // This will trigger when create & directory is specified, this is expected.
            h->DeleteHandle(handle);
            *__Error() = POSIX_ENOTDIR;
            LOG_ERROR(Kernel_Fs, "Opening directory {} failed, file is not a directory", raw_path);
            return -1;
        }

        if (write || rdwr) {
            // Cannot open directories with any type of write access
            h->DeleteHandle(handle);
            *__Error() = POSIX_EISDIR;
            LOG_ERROR(Kernel_Fs, "Opening directory {} failed, cannot open directories for writing",
                      raw_path);
            return -1;
        }

        if (truncate) {
            // Cannot open directories with truncate
            h->DeleteHandle(handle);
            *__Error() = POSIX_EISDIR;
            LOG_ERROR(Kernel_Fs, "Opening directory {} failed, cannot truncate directories",
                      raw_path);
            return -1;
        }

        file->type = Core::FileSys::FileType::Directory;
        file->is_opened = true;
        if (file->m_guest_name.starts_with("/app0") || file->m_guest_name.starts_with("/addcont")) {
            // TODO: Properly identify type for paths like "/app0/.."
            file->directory = Core::Directories::PfsDirectory::Create(file->m_guest_name);
        } else {
            file->directory = Core::Directories::NormalDirectory::Create(file->m_guest_name);
        }
    } else {
        file->type = Core::FileSys::FileType::Regular;

        // Reject writes to read-only mounts up front, so we can report
        // the right errno instead of a generic open failure.
        if ((write || rdwr || truncate) && read_only) {
            h->DeleteHandle(handle);
            *__Error() = POSIX_EROFS;
            LOG_ERROR(Kernel_Fs, "Opening {} for writing failed, path is read-only", raw_path);
            return -1;
        }

        // Map the guest open flags onto a single host access mode.
        Common::FS::FileAccessMode access_mode;
        if (truncate) {
            access_mode = Common::FS::FileAccessMode::ReadWrite;
        } else if (read) {
            access_mode = Common::FS::FileAccessMode::Read;
        } else if (write) {
            access_mode =
                append ? Common::FS::FileAccessMode::Append : Common::FS::FileAccessMode::Write;
        } else if (rdwr) {
            access_mode = append ? Common::FS::FileAccessMode::ReadAppend
                                 : Common::FS::FileAccessMode::ReadWrite;
        } else {
            access_mode = Common::FS::FileAccessMode::Read;
        }

        file->handle = mnt->Open(file->m_guest_name, access_mode);
        if (!file->handle || !file->handle->IsOpen()) {
            h->DeleteHandle(handle);
            auto mount = mnt->GetMount(raw_path);
            *__Error() =
                mount ? (write || rdwr || truncate) && mount->read_only ? POSIX_EROFS : POSIX_EIO
                      : POSIX_EINVAL;
            LOG_ERROR(Kernel_Fs, "Opening {} failed, backend did not serve the file", raw_path);
            return -1;
        }

        if (truncate) {
            if (auto* host = file->handle->GetHostFile()) {
                host->SetSize(0);
            }
        }
    }

    file->is_opened = true;
    return handle;
}

s32 PS4_SYSV_ABI sceKernelOpen(const char* path, s32 flags, /* SceKernelMode*/ u16 mode) {
    s32 result = open(path, flags, mode);
    if (result < 0) {
        return ErrnoToSceKernelError(*__Error());
    }
    return result;
}

s32 PS4_SYSV_ABI close(s32 fd) {
    auto* h = Common::Singleton<Core::FileSys::HandleTable>::Instance();
    auto* file = h->GetFile(fd);
    if (file == nullptr) {
        *__Error() = POSIX_EBADF;
        return -1;
    }
    if (fd < 3) {
        *__Error() = POSIX_EPERM;
        return -1;
    }
    if (file->type == Core::FileSys::FileType::Socket) {
        return Libraries::Net::KernelClose(fd);
    }
    ReleaseFlockState(file);
    if (file->type == Core::FileSys::FileType::Regular) {
        if (file->handle != nullptr) {
            file->handle->Flush(); // a save is on the disk once the game closed it
        }
        file->handle.reset();
    }
    file->is_opened = false;
    LOG_INFO(Kernel_Fs, "Closing {}", file->m_guest_name);
    // FIXME: Lock file mutex before deleting it?
    h->DeleteHandle(fd);
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceKernelClose(s32 fd) {
    s32 result = close(fd);
    if (result < 0) {
        LOG_ERROR(Kernel_Fs, "error = {}", *__Error());
        return ErrnoToSceKernelError(*__Error());
    }
    return result;
}

s64 PS4_SYSV_ABI write(s32 fd, const void* buf, u64 nbytes) {
    if (nbytes > 0 && buf == nullptr) {
        *__Error() = POSIX_EFAULT;
        return -1;
    }

    auto* h = Common::Singleton<Core::FileSys::HandleTable>::Instance();
    auto* file = h->GetFile(fd);
    if (file == nullptr) {
        *__Error() = POSIX_EBADF;
        return -1;
    }

    if (file->type == Core::FileSys::FileType::Socket) {
        return Libraries::Net::KernelWrite(fd, buf, nbytes);
    }
    std::scoped_lock lk{file->m_mutex};
    if (file->type == Core::FileSys::FileType::Device) {
        s64 result = file->device->write(buf, nbytes);
        if (result < 0) {
            ErrSceToPosix(result);
            return -1;
        }
        return result;
    } else if (file->type == Core::FileSys::FileType::Directory) {
        *__Error() = POSIX_EBADF;
        return -1;
    }

    if (file->IsReadOnly()) {
        *__Error() = POSIX_EBADF;
        return -1;
    }

    return file->Write(buf, nbytes);
}

s64 PS4_SYSV_ABI sceKernelWrite(s32 fd, const void* buf, u64 nbytes) {
    s64 result = write(fd, buf, nbytes);
    if (result < 0) {
        LOG_ERROR(Kernel_Fs, "error = {}", *__Error());
        return ErrnoToSceKernelError(*__Error());
    }
    return result;
}

s64 ReadFile(Core::FileSys::File* file, void* buf, u64 nbytes) {
    if (nbytes == 0) {
        return 0;
    }

    return file->Read(buf, nbytes);
}

s64 PS4_SYSV_ABI readv(s32 fd, const OrbisKernelIovec* iov, s32 iovcnt) {
    if (iovcnt <= 0 || iovcnt > 1024) {
        *__Error() = POSIX_EINVAL;
        return -1;
    }
    if (iov == nullptr) {
        *__Error() = POSIX_EFAULT;
        return -1;
    }

    auto* h = Common::Singleton<Core::FileSys::HandleTable>::Instance();
    auto* file = h->GetFile(fd);
    if (file == nullptr) {
        *__Error() = POSIX_EBADF;
        return -1;
    }

    std::scoped_lock lk{file->m_mutex};
    if (file->type == Core::FileSys::FileType::Device) {
        s64 result = file->device->readv(iov, iovcnt);
        if (result < 0) {
            ErrSceToPosix(result);
            return -1;
        }
        return result;
    } else if (file->type == Core::FileSys::FileType::Directory) {
        s64 result = file->directory->readv(iov, iovcnt);
        if (result < 0) {
            ErrSceToPosix(result);
            return -1;
        }
        return result;
    }

    if (file->IsWriteOnly()) {
        *__Error() = POSIX_EBADF;
        return -1;
    }

    s64 total_read = 0;
    for (s32 i = 0; i < iovcnt; i++) {
        if (iov[i].iov_len == 0) {
            continue;
        }
        if (iov[i].iov_base == nullptr) {
            *__Error() = POSIX_EFAULT;
            return -1;
        }
        s64 bytes = ReadFile(file, iov[i].iov_base, iov[i].iov_len);
        if (bytes < 0) {
            return total_read > 0 ? total_read : -1;
        }
        total_read += bytes;
        if (static_cast<u64>(bytes) < iov[i].iov_len) {
            break;
        }
    }
    return total_read;
}

s64 PS4_SYSV_ABI writev(s32 fd, const OrbisKernelIovec* iov, s32 iovcnt) {
    if (iovcnt <= 0 || iovcnt > 1024) {
        *__Error() = POSIX_EINVAL;
        return -1;
    }
    if (iov == nullptr) {
        *__Error() = POSIX_EFAULT;
        return -1;
    }

    auto* h = Common::Singleton<Core::FileSys::HandleTable>::Instance();
    auto* file = h->GetFile(fd);
    if (file == nullptr) {
        *__Error() = POSIX_EBADF;
        return -1;
    }

    std::scoped_lock lk{file->m_mutex};

    if (file->type == Core::FileSys::FileType::Device) {
        s64 result = file->device->writev(iov, iovcnt);
        if (result < 0) {
            ErrSceToPosix(result);
            return -1;
        }
        return result;
    } else if (file->type == Core::FileSys::FileType::Directory) {
        *__Error() = POSIX_EBADF;
        return -1;
    }

    if (file->IsReadOnly()) {
        *__Error() = POSIX_EBADF;
        return -1;
    }

    s64 total_written = 0;
    for (s32 i = 0; i < iovcnt; i++) {
        if (iov[i].iov_len == 0) {
            continue;
        }
        if (iov[i].iov_base == nullptr) {
            *__Error() = POSIX_EFAULT;
            return -1;
        }
        s64 bytes = file->Write(iov[i].iov_base, iov[i].iov_len);
        if (bytes < 0) {
            return total_written > 0 ? total_written : -1;
        }
        total_written += bytes;
        if (static_cast<u64>(bytes) < iov[i].iov_len) {
            break;
        }
    }
    return total_written;
}

s64 PS4_SYSV_ABI posix_lseek(s32 fd, s64 offset, s32 whence) {
    auto* h = Common::Singleton<Core::FileSys::HandleTable>::Instance();
    auto* file = h->GetFile(fd);
    if (file == nullptr) {
        *__Error() = POSIX_EBADF;
        return -1;
    }

    std::scoped_lock lk{file->m_mutex};
    if (file->type == Core::FileSys::FileType::Device) {
        s64 result = file->device->lseek(offset, whence);
        if (result < 0) {
            ErrSceToPosix(result);
            return -1;
        }
        return result;
    } else if (file->type == Core::FileSys::FileType::Directory) {
        s64 result = file->directory->lseek(offset, whence);
        if (result < 0) {
            ErrSceToPosix(result);
            return -1;
        }
        return result;
    }

    Common::FS::SeekOrigin origin{};
    if (whence == 0) {
        origin = Common::FS::SeekOrigin::SetOrigin;
    } else if (whence == 1) {
        origin = Common::FS::SeekOrigin::CurrentPosition;
    } else if (whence == 2) {
        origin = Common::FS::SeekOrigin::End;
    } else if (whence == 3 || whence == 4) {
        // whence parameter belongs to an unsupported POSIX extension
        *__Error() = POSIX_ENOTTY;
        return -1;
    } else {
        // whence parameter is invalid
        *__Error() = POSIX_EINVAL;
        return -1;
    }

    if (!file->Seek(offset, origin)) {
        if (errno != 0) {
            // Seek failed in platform-specific code, errno needs to be converted.
            SetPosixErrno(errno);
            return -1;
        }
        // Shouldn't be possible, but just in case.
        return -1;
    }

    s64 result = file->Tell();
    if (result < 0) {
        // Tell failed in platform-specific code, errno needs to be converted.
        SetPosixErrno(errno);
        return -1;
    }
    return result;
}

s64 PS4_SYSV_ABI sceKernelLseek(s32 fd, s64 offset, s32 whence) {
    s64 result = posix_lseek(fd, offset, whence);
    if (result < 0) {
        LOG_ERROR(Kernel_Fs, "error = {}", *__Error());
        return ErrnoToSceKernelError(*__Error());
    }
    return result;
}

s64 PS4_SYSV_ABI read(s32 fd, void* buf, u64 nbytes) {
    if (nbytes > 0 && buf == nullptr) {
        *__Error() = POSIX_EFAULT;
        return -1;
    }

    auto* h = Common::Singleton<Core::FileSys::HandleTable>::Instance();
    auto* file = h->GetFile(fd);
    if (file == nullptr) {
        *__Error() = POSIX_EBADF;
        return -1;
    }

    if (file->type == Core::FileSys::FileType::Socket) {
        return Libraries::Net::KernelRead(fd, buf, nbytes);
    }
    std::scoped_lock lk{file->m_mutex};
    if (file->type == Core::FileSys::FileType::Device) {
        s64 result = file->device->read(buf, nbytes);
        if (result < 0) {
            ErrSceToPosix(result);
            return -1;
        }
        return result;
    } else if (file->type == Core::FileSys::FileType::Directory) {
        s64 result = file->directory->read(buf, nbytes);
        if (result < 0) {
            ErrSceToPosix(result);
            return -1;
        }
        return result;
    }

    if (file->IsWriteOnly()) {
        *__Error() = POSIX_EBADF;
        return -1;
    }

    return ReadFile(file, buf, nbytes);
}

s64 PS4_SYSV_ABI sceKernelRead(s32 fd, void* buf, u64 nbytes) {
    s64 result = read(fd, buf, nbytes);
    if (result < 0) {
        LOG_ERROR(Kernel_Fs, "error = {}", *__Error());
        return ErrnoToSceKernelError(*__Error());
    }
    return result;
}

s32 PS4_SYSV_ABI posix_mkdir(const char* path, u16 mode) {
    if (path == nullptr) {
        *__Error() = POSIX_EFAULT;
        return -1;
    }
    LOG_INFO(Kernel_Fs, "path = {} mode = {:#o}", path, mode);
    if (strlen(path) > 255) {
        *__Error() = POSIX_ENAMETOOLONG;
        return -1;
    }
    std::string sanitized_path(path);
    while (sanitized_path.length() > 1 && sanitized_path.back() == '/') {
        sanitized_path.pop_back();
    }

    auto* mnt = Common::Singleton<Core::FileSys::MntPoints>::Instance();
    bool ro = false;
    const auto dir_name = mnt->GetHostPath(sanitized_path, &ro);
    LOG_INFO(Kernel_Fs, "path = {} -> host = {}", path, dir_name.string());

    if (mnt->Exists(sanitized_path)) {
        *__Error() = POSIX_EEXIST;
        return -1;
    }

    if (ro) {
        *__Error() = POSIX_EROFS;
        return -1;
    }

    const auto parent = fs::path(sanitized_path).parent_path().generic_string();
    if (!mnt->IsDirectory(parent)) {
        *__Error() = mnt->Exists(parent) ? POSIX_ENOTDIR : POSIX_ENOENT;
        return -1;
    }

    std::error_code ec;
    if (dir_name.empty() || !fs::create_directory(dir_name, ec)) {
        if (ec == std::errc::no_such_file_or_directory) {
            *__Error() = POSIX_ENOENT;
            return -1;
        }
        *__Error() = (ec.value() == EACCES || ec.value() == EPERM) ? POSIX_EACCES : POSIX_EIO;
        return -1;
    }

    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceKernelMkdir(const char* path, u16 mode) {
    s32 result = posix_mkdir(path, mode);
    if (result < 0) {
        LOG_ERROR(Kernel_Fs, "error = {}", *__Error());
        return ErrnoToSceKernelError(*__Error());
    }
    return result;
}

s32 PS4_SYSV_ABI posix_rmdir(const char* path) {
    if (path == nullptr) {
        *__Error() = POSIX_EFAULT;
        return -1;
    }
    if (strlen(path) > 255) {
        *__Error() = POSIX_ENAMETOOLONG;
        return -1;
    }
    auto* mnt = Common::Singleton<Core::FileSys::MntPoints>::Instance();
    bool ro = false;

    std::string sanitized_path(path);
    while (sanitized_path.length() > 1 && sanitized_path.back() == '/') {
        sanitized_path.pop_back();
    }

    const auto* mount = mnt->GetMount(sanitized_path);
    if (sanitized_path == "/" || (mount && sanitized_path == mount->mount)) {
        LOG_WARNING(Kernel_Fs, "Cannot remove mount point '{}'", sanitized_path);
        *__Error() = POSIX_EBUSY;
        return -1;
    }

    const fs::path dir_name = mnt->GetHostPath(sanitized_path, &ro);
    LOG_INFO(Kernel_Fs, "path = {} -> host = {}", path, dir_name.string());

    if (ro) {
        *__Error() = POSIX_EROFS;
        return -1;
    }

    std::error_code ec;
    if (dir_name.empty() || !fs::exists(dir_name, ec)) {
        *__Error() = POSIX_ENOENT;
        return -1;
    }

    if (!fs::is_directory(dir_name, ec)) {
        *__Error() = POSIX_ENOTDIR;
        return -1;
    }

    fs::remove(dir_name, ec);

    if (ec == std::errc::directory_not_empty) {
        *__Error() = POSIX_ENOTEMPTY;
        return -1;
    }
    if (ec) {
        LOG_ERROR(Kernel_Fs, "remove failed: {}", ec.message());
        *__Error() = (ec.value() == EACCES || ec.value() == EPERM) ? POSIX_EACCES : POSIX_EIO;
        return -1;
    }
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceKernelRmdir(const char* path) {
    s32 result = posix_rmdir(path);
    if (result < 0) {
        LOG_ERROR(Kernel_Fs, "error = {}", *__Error());
        return ErrnoToSceKernelError(*__Error());
    }
    return result;
}

s32 PS4_SYSV_ABI posix_stat(const char* path, OrbisKernelStat* sb) {
    if (path == nullptr || sb == nullptr) {
        *__Error() = POSIX_EFAULT;
        return -1;
    }
    if (path[0] == '\0') {
        *__Error() = POSIX_ENOENT;
        return -1;
    }
    LOG_DEBUG(Kernel_Fs, "(PARTIAL) path = {}", path);
    if (strlen(path) > 255) {
        *__Error() = POSIX_ENAMETOOLONG;
        return -1;
    }
    auto* mnt = Common::Singleton<Core::FileSys::MntPoints>::Instance();
    const auto path_name = mnt->GetHostPath(path);
    std::memset(sb, 0, sizeof(OrbisKernelStat));

    const bool is_dir = mnt->IsDirectory(path);
    const bool is_file = !is_dir && mnt->Exists(path);
    const bool is_root = strncmp(path, "/", 2) == 0;
    if (!is_dir && !is_file && !is_root) {
        *__Error() = POSIX_ENOENT;
        return -1;
    }
    if (is_root) {
        LOG_WARNING(Kernel_Fs, "Attempting to access filesystem root");
        sb->st_mode = 0000777u | 0040000u;
        sb->st_nlink = 2;
        sb->st_size = 65536;
        sb->st_blksize = 65536;
        sb->st_blocks = 128;
        return ORBIS_OK;
    }

    // get the difference between file clock and system clock
    const auto now_sys = std::chrono::system_clock::now();
    const auto now_file = fs::file_time_type::clock::now();
    // calculate the file modified time
    std::error_code ec;
    const auto mtime =
        fs::exists(path_name, ec) ? fs::last_write_time(path_name, ec) : fs::file_time_type{};
    const auto mtimestamp = now_sys + (mtime - now_file);

    if (is_dir) {
        sb->st_mode = 0000777u | 0040000u;
        sb->st_nlink = 2;
        sb->st_size = 65536;
        sb->st_blksize = 65536;
        sb->st_blocks = 128;
        sb->st_mtim.tv_sec =
            std::chrono::duration_cast<std::chrono::seconds>(mtimestamp.time_since_epoch()).count();
        // TODO incomplete
    } else {
        sb->st_mode = 0000777u | 0100000u;
        sb->st_nlink = 1;
        Core::FileSys::FileStat fst{};
        if (!mnt->Stat(path, fst)) {
            LOG_ERROR(Kernel_Fs, "Could not get metadata for {}", path);
            *__Error() = POSIX_EIO;
            return -1;
        }
        if (fst.inode == 0) {
            *__Error() = POSIX_EIO;
            return -1;
        }
        sb->st_ino = fst.inode;
        sb->st_size = static_cast<s64>(fst.size);
        if (fst.mtime_sec != 0 || fst.mtime_nsec != 0) {
            sb->st_mtim.tv_sec = fst.mtime_sec;
            sb->st_mtim.tv_nsec = fst.mtime_nsec;
            sb->st_atim.tv_sec = fst.atime_sec;
            sb->st_atim.tv_nsec = fst.atime_nsec;
            sb->st_ctim.tv_sec = fst.ctime_sec;
            sb->st_ctim.tv_nsec = fst.ctime_nsec;
        } else {
            sb->st_mtim.tv_sec =
                std::chrono::duration_cast<std::chrono::seconds>(mtimestamp.time_since_epoch())
                    .count();
        }
        sb->st_blksize = 512;
        sb->st_blocks = (sb->st_size + 511) / 512;
        // TODO incomplete
    }

    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceKernelStat(const char* path, OrbisKernelStat* sb) {
    s32 result = posix_stat(path, sb);
    if (result < 0) {
        LOG_ERROR(Kernel_Fs, "error = {}", *__Error());
        return ErrnoToSceKernelError(*__Error());
    }
    return result;
}

s32 PS4_SYSV_ABI fstat(s32 fd, OrbisKernelStat* sb) {
    LOG_DEBUG(Kernel_Fs, "(PARTIAL) fd = {}", fd);
    if (sb == nullptr) {
        *__Error() = POSIX_EFAULT;
        return -1;
    }
    auto* h = Common::Singleton<Core::FileSys::HandleTable>::Instance();
    auto* file = h->GetFile(fd);
    if (file == nullptr) {
        *__Error() = POSIX_EBADF;
        return -1;
    }
    std::memset(sb, 0, sizeof(OrbisKernelStat));

    switch (file->type) {
    case Core::FileSys::FileType::Device: {
        s32 result = file->device->fstat(sb);
        if (result < 0) {
            ErrSceToPosix(result);
            return -1;
        }
        return result;
    }
    case Core::FileSys::FileType::Regular: {
        sb->st_mode = 0000777u | 0100000u;
        sb->st_nlink = 1;
        sb->st_blksize = 512;
        Core::FileSys::FileStat fst{};
        if (file->handle) {
            file->handle->Stat(fst);
        }
        if (fst.inode == 0) {
            *__Error() = POSIX_EIO;
            return -1;
        }
        sb->st_ino = fst.inode;
        sb->st_size = static_cast<s64>(fst.size);
        sb->st_blocks = (sb->st_size + 511) / 512;
        sb->st_mtim.tv_sec = fst.mtime_sec;
        sb->st_mtim.tv_nsec = fst.mtime_nsec;
        sb->st_atim.tv_sec = fst.atime_sec;
        sb->st_atim.tv_nsec = fst.atime_nsec;
        sb->st_ctim.tv_sec = fst.ctime_sec;
        sb->st_ctim.tv_nsec = fst.ctime_nsec;
        // TODO incomplete
        break;
    }
    case Core::FileSys::FileType::Directory: {
        s32 result = file->directory->fstat(sb);
        if (result < 0) {
            ErrSceToPosix(result);
            return -1;
        }
        sb->st_nlink = 2;
        return result;
    }
    case Core::FileSys::FileType::Socket: {
        return Libraries::Net::KernelFstat(fd, sb);
    }
    case Core::FileSys::FileType::Equeue: {
        LOG_ERROR(Kernel_Fs, "(STUBBED) file type {}", magic_enum::enum_name(file->type.load()));
        break;
    }
    default:
        UNREACHABLE_MSG("{}", u32(file->type.load()));
    }
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI posix_fstat(s32 fd, OrbisKernelStat* sb) {
    return fstat(fd, sb);
}

s32 PS4_SYSV_ABI sceKernelFstat(s32 fd, OrbisKernelStat* sb) {
    s32 result = fstat(fd, sb);
    if (result < 0) {
        LOG_ERROR(Kernel_Fs, "error = {}", *__Error());
        return ErrnoToSceKernelError(*__Error());
    }
    return result;
}

s32 PS4_SYSV_ABI posix_ftruncate(s32 fd, s64 length) {
    if (length < 0) {
        *__Error() = POSIX_EINVAL;
        return -1;
    }

    auto* h = Common::Singleton<Core::FileSys::HandleTable>::Instance();
    auto* file = h->GetFile(fd);

    if (file == nullptr) {
        *__Error() = POSIX_EBADF;
        return -1;
    }

    if (file->type == Core::FileSys::FileType::Device) {
        s32 result = file->device->ftruncate(length);
        if (result < 0) {
            ErrSceToPosix(result);
            return -1;
        }
        return result;
    }

    if (file->type == Core::FileSys::FileType::Directory ||
        (file->handle && file->handle->IsReadOnly())) {
        *__Error() = POSIX_EINVAL;
        return -1;
    }

    if (file->m_host_name.empty()) {
        *__Error() = POSIX_EACCES;
        return -1;
    }
    auto* host = file->GetHostFile();
    if (host == nullptr) {
        *__Error() = POSIX_EROFS;
        return -1;
    }
    if (!host->SetSize(length)) {
        *__Error() = POSIX_EIO;
        return -1;
    }
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceKernelFtruncate(s32 fd, s64 length) {
    s32 result = posix_ftruncate(fd, length);
    if (result < 0) {
        LOG_ERROR(Kernel_Fs, "error = {}", *__Error());
        return ErrnoToSceKernelError(*__Error());
    }
    return result;
}

s32 PS4_SYSV_ABI posix_truncate(const char* path, s64 length) {
    if (!path) {
        *__Error() = POSIX_EFAULT;
        return -1;
    }
    if (strlen(path) > 255) {
        *__Error() = POSIX_ENAMETOOLONG;
        return -1;
    }
    if (length < 0) {
        *__Error() = POSIX_EINVAL;
        return -1;
    }

    auto* mnt = Common::Singleton<Core::FileSys::MntPoints>::Instance();
    if (!mnt->Exists(path)) {
        *__Error() = POSIX_ENOENT;
        return -1;
    }
    if (mnt->IsDirectory(path)) {
        *__Error() = POSIX_EISDIR;
        return -1;
    }

    bool ro = false;
    const auto host_path = mnt->GetHostPath(path, &ro);
    if (ro) {
        *__Error() = POSIX_EROFS;
        return -1;
    }
    if (host_path.empty()) {
        *__Error() = POSIX_ENOENT;
        return -1;
    }

    std::error_code ec;
    fs::resize_file(host_path, static_cast<u64>(length), ec);
    if (ec) {
        *__Error() = NativeToPosixErrno(ec.value());
        return -1;
    }
    return 0;
}

s32 PS4_SYSV_ABI sceKernelTruncate(const char* path, s64 length) {
    s32 result = posix_truncate(path, length);
    if (result < 0) {
        LOG_ERROR(Kernel_Fs, "path = {}, length = {}, error = {}", path ? path : "(null)", length,
                  *__Error());
        return ErrnoToSceKernelError(*__Error());
    }
    return result;
}

s32 PS4_SYSV_ABI posix_rename(const char* from, const char* to) {
    if (from == nullptr || to == nullptr) {
        *__Error() = POSIX_EFAULT;
        return -1;
    }
    if (from[0] == '\0' || to[0] == '\0') {
        *__Error() = POSIX_ENOENT;
        return -1;
    }
    if (strlen(from) > 255 || strlen(to) > 255) {
        *__Error() = POSIX_ENAMETOOLONG;
        return -1;
    }
    auto* mnt = Common::Singleton<Core::FileSys::MntPoints>::Instance();
    bool ro = false;
    const auto src_path = mnt->GetHostPath(from, &ro);
    if (ro) {
        *__Error() = POSIX_EROFS;
        return -1;
    }
    std::error_code ec;
    if (!fs::exists(src_path, ec)) {
        *__Error() = POSIX_ENOENT;
        return -1;
    }
    const auto dst_path = mnt->GetHostPath(to, &ro);
    if (ro) {
        *__Error() = POSIX_EROFS;
        return -1;
    }
    if (src_path == dst_path ||
        (fs::exists(dst_path, ec) && fs::equivalent(src_path, dst_path, ec))) {
        return ORBIS_OK;
    }
    const bool src_is_dir = fs::is_directory(src_path, ec);
    const bool dst_is_dir = fs::is_directory(dst_path, ec);

    if (fs::exists(dst_path, ec)) {
        if (src_is_dir && !dst_is_dir) {
            *__Error() = POSIX_ENOTDIR;
            return -1;
        }
        if (!src_is_dir && dst_is_dir) {
            *__Error() = POSIX_EISDIR;
            return -1;
        }
        if (dst_is_dir && !fs::is_empty(dst_path, ec)) {
            *__Error() = POSIX_ENOTEMPTY;
            return -1;
        }
    }

    // On Windows, fs::rename will error if the file has been opened before.
    fs::copy(src_path, dst_path, fs::copy_options::overwrite_existing | fs::copy_options::recursive,
             ec);
    if (ec) {
        *__Error() = POSIX_EIO;
        return -1;
    }
    auto* h = Common::Singleton<Core::FileSys::HandleTable>::Instance();
    auto file = h->GetFile(src_path);
    if (file) {
        Common::FS::FileAccessMode access_mode = Common::FS::FileAccessMode::ReadWrite;
        if (auto* host = file->GetHostFile()) {
            access_mode = host->GetAccessMode();
        }
        file->handle.reset();
        fs::remove(src_path, ec);
        // Reopen through the mount stack at the destination guest path.
        file->handle = mnt->Open(std::string_view(to), access_mode);
        file->m_host_name = dst_path;
        file->m_guest_name = to;
    } else {
        fs::remove_all(src_path, ec);
    }

    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceKernelRename(const char* from, const char* to) {
    s32 result = posix_rename(from, to);
    if (result < 0) {
        LOG_ERROR(Kernel_Fs, "error = {}", *__Error());
        return ErrnoToSceKernelError(*__Error());
    }
    return result;
}

s64 PS4_SYSV_ABI posix_preadv(s32 fd, const OrbisKernelIovec* iov, s32 iovcnt, s64 offset) {
    if (offset < 0 || iovcnt <= 0 || iovcnt > 1024) {
        *__Error() = POSIX_EINVAL;
        return -1;
    }
    if (iov == nullptr) {
        *__Error() = POSIX_EFAULT;
        return -1;
    }

    auto* h = Common::Singleton<Core::FileSys::HandleTable>::Instance();
    auto* file = h->GetFile(fd);
    if (file == nullptr) {
        *__Error() = POSIX_EBADF;
        return -1;
    }

    std::scoped_lock lk{file->m_mutex};
    if (file->type == Core::FileSys::FileType::Device) {
        s64 result = file->device->preadv(iov, iovcnt, offset);
        if (result < 0) {
            ErrSceToPosix(result);
            return -1;
        }
        return result;
    } else if (file->type == Core::FileSys::FileType::Directory) {
        s64 result = file->directory->preadv(iov, iovcnt, offset);
        if (result < 0) {
            ErrSceToPosix(result);
            return -1;
        }
        return result;
    }

    if (file->IsWriteOnly()) {
        *__Error() = POSIX_EBADF;
        return -1;
    }

    const s64 pos = file->Tell();
    SCOPE_EXIT {
        file->Seek(pos);
    };
    if (!file->Seek(offset)) {
        *__Error() = POSIX_EIO;
        return -1;
    }
    s64 total_read = 0;
    for (s32 i = 0; i < iovcnt; i++) {
        if (iov[i].iov_len == 0) {
            continue;
        }
        if (iov[i].iov_base == nullptr) {
            *__Error() = POSIX_EFAULT;
            return -1;
        }
        s64 bytes = ReadFile(file, iov[i].iov_base, iov[i].iov_len);
        if (bytes < 0) {
            return total_read > 0 ? total_read : -1;
        }
        total_read += bytes;
        if (static_cast<u64>(bytes) < iov[i].iov_len) {
            break;
        }
    }
    return total_read;
}

s64 PS4_SYSV_ABI sceKernelPreadv(s32 fd, const OrbisKernelIovec* iov, s32 iovcnt, s64 offset) {
    s64 result = posix_preadv(fd, iov, iovcnt, offset);
    if (result < 0) {
        LOG_ERROR(Kernel_Fs, "error = {}", *__Error());
        return ErrnoToSceKernelError(*__Error());
    }
    return result;
}

s64 PS4_SYSV_ABI sceKernelPread(s32 fd, void* buf, u64 nbytes, s64 offset) {
    OrbisKernelIovec iovec{buf, nbytes};
    return sceKernelPreadv(fd, &iovec, 1, offset);
}

s32 PS4_SYSV_ABI posix_fsync(s32 fd) {
    auto* h = Common::Singleton<Core::FileSys::HandleTable>::Instance();
    auto* file = h->GetFile(fd);
    if (file == nullptr) {
        *__Error() = POSIX_EBADF;
        return -1;
    }

    std::scoped_lock lk{file->m_mutex};
    if (file->type == Core::FileSys::FileType::Device) {
        s32 result = file->device->fsync();
        if (result < 0) {
            ErrSceToPosix(result);
            return -1;
        }
        return result;
    }
    file->Flush();
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceKernelFsync(s32 fd) {
    s32 result = posix_fsync(fd);
    if (result < 0) {
        LOG_ERROR(Kernel_Fs, "error = {}", *__Error());
        return ErrnoToSceKernelError(*__Error());
    }
    return result;
}

static s64 GetDents(s32 fd, char* buf, u64 nbytes, s64* basep) {
    if (buf == nullptr) {
        *__Error() = POSIX_EFAULT;
        return -1;
    }
    auto* h = Common::Singleton<Core::FileSys::HandleTable>::Instance();
    auto* file = h->GetFile(fd);
    if (file == nullptr) {
        *__Error() = POSIX_EBADF;
        return -1;
    }

    if (nbytes < 512) {
        *__Error() = POSIX_EINVAL;
        return -1;
    }

    switch (file->type) {
    case Core::FileSys::FileType::Directory: {
        s64 result = file->directory->getdents(buf, nbytes, basep);
        if (result < 0) {
            ErrSceToPosix(result);
            return -1;
        }
        return result;
    }
    case Core::FileSys::FileType::Device: {
        s64 result = file->device->getdents(buf, nbytes, basep);
        if (result < 0) {
            ErrSceToPosix(result);
            return -1;
        }
        return result;
    }
    default: {
        // Not directory or device
        *__Error() = POSIX_ENOTDIR;
        return -1;
    }
    }

    return ORBIS_OK;
}

s64 PS4_SYSV_ABI posix_getdents(s32 fd, char* buf, u64 nbytes) {
    return GetDents(fd, buf, nbytes, nullptr);
}

s64 PS4_SYSV_ABI sceKernelGetdents(s32 fd, char* buf, u64 nbytes) {
    s64 result = posix_getdents(fd, buf, nbytes);
    if (result < 0) {
        LOG_ERROR(Kernel_Fs, "error = {}", *__Error());
        return ErrnoToSceKernelError(*__Error());
    }
    return result;
}

s64 PS4_SYSV_ABI sceKernelGetdirentries(s32 fd, char* buf, u64 nbytes, s64* basep) {
    s64 result = GetDents(fd, buf, nbytes, basep);
    if (result < 0) {
        LOG_ERROR(Kernel_Fs, "error = {}", *__Error());
        return ErrnoToSceKernelError(*__Error());
    }
    return result;
}

s64 PS4_SYSV_ABI posix_pwritev(s32 fd, const OrbisKernelIovec* iov, s32 iovcnt, s64 offset) {
    if (offset < 0 || iovcnt <= 0 || iovcnt > 1024) {
        *__Error() = POSIX_EINVAL;
        return -1;
    }
    if (iov == nullptr) {
        *__Error() = POSIX_EFAULT;
        return -1;
    }

    auto* h = Common::Singleton<Core::FileSys::HandleTable>::Instance();
    auto* file = h->GetFile(fd);
    if (file == nullptr) {
        *__Error() = POSIX_EBADF;
        return -1;
    }

    std::scoped_lock lk{file->m_mutex};

    if (file->type == Core::FileSys::FileType::Device) {
        s64 result = file->device->pwritev(iov, iovcnt, offset);
        if (result < 0) {
            ErrSceToPosix(result);
            return -1;
        }
        return result;
    } else if (file->type == Core::FileSys::FileType::Directory) {
        *__Error() = POSIX_EBADF;
        return -1;
    }

    if (file->IsReadOnly()) {
        *__Error() = POSIX_EBADF;
        return -1;
    }

    const s64 pos = file->Tell();
    SCOPE_EXIT {
        file->Seek(pos);
    };
    if (!file->Seek(offset)) {
        *__Error() = POSIX_EIO;
        return -1;
    }
    s64 total_written = 0;
    for (s32 i = 0; i < iovcnt; i++) {
        if (iov[i].iov_len == 0) {
            continue;
        }
        if (iov[i].iov_base == nullptr) {
            *__Error() = POSIX_EFAULT;
            return -1;
        }
        s64 bytes = file->Write(iov[i].iov_base, iov[i].iov_len);
        if (bytes < 0) {
            return total_written > 0 ? total_written : -1;
        }
        total_written += bytes;
        if (static_cast<u64>(bytes) < iov[i].iov_len) {
            break;
        }
    }
    return total_written;
}

s64 PS4_SYSV_ABI posix_pwrite(s32 fd, void* buf, u64 nbytes, s64 offset) {
    OrbisKernelIovec iovec{buf, nbytes};
    return posix_pwritev(fd, &iovec, 1, offset);
}

s64 PS4_SYSV_ABI sceKernelPwrite(s32 fd, void* buf, u64 nbytes, s64 offset) {
    s64 result = posix_pwrite(fd, buf, nbytes, offset);
    if (result < 0) {
        LOG_ERROR(Kernel_Fs, "error = {}", *__Error());
        return ErrnoToSceKernelError(*__Error());
    }
    return result;
}

s32 PS4_SYSV_ABI posix_unlink(const char* path) {
    if (path == nullptr) {
        *__Error() = POSIX_EFAULT;
        return -1;
    }
    if (strlen(path) > 255) {
        *__Error() = POSIX_ENAMETOOLONG;
        return -1;
    }

    auto* h = Common::Singleton<Core::FileSys::HandleTable>::Instance();
    auto* mnt = Common::Singleton<Core::FileSys::MntPoints>::Instance();

    if (!mnt->Exists(path)) {
        *__Error() = POSIX_ENOENT;
        return -1;
    }

    bool ro = false;
    const auto host_path = mnt->GetHostPath(path, &ro);
    if (host_path.empty()) {
        *__Error() = POSIX_ENOENT;
        return -1;
    }

    if (ro) {
        *__Error() = POSIX_EROFS;
        return -1;
    }

    if (fs::is_directory(host_path)) {
        *__Error() = POSIX_EPERM;
        return -1;
    }

    auto* file = h->GetFile(host_path);
    if (file == nullptr) {
        // File to unlink hasn't been opened, manually open and unlink it.
        Common::FS::IOFile file(host_path, Common::FS::FileAccessMode::ReadWrite);
        file.Unlink();
    } else if (auto* host = file->GetHostFile()) {
        host->Unlink();
    }

    LOG_INFO(Kernel_Fs, "Unlinked {}", path);
    return ORBIS_OK;
}

s32 PS4_SYSV_ABI sceKernelUnlink(const char* path) {
    s32 result = posix_unlink(path);
    if (result < 0) {
        LOG_ERROR(Kernel_Fs, "error = {}", *__Error());
        return ErrnoToSceKernelError(*__Error());
    }
    return result;
}

namespace {} // namespace

void RegisterFileSystem(Core::Loader::SymbolsResolver* sym) {
    LIB_FUNCTION("1G3lF1Gg1k8", "libkernel", 1, "libkernel", sceKernelOpen);
    LIB_FUNCTION("UK2Tl2DWUns", "libkernel", 1, "libkernel", sceKernelClose);
    LIB_FUNCTION("FxVZqBAA7ks", "libkernel", 1, "libkernel", write);
    LIB_FUNCTION("4wSze92BhLI", "libkernel", 1, "libkernel", sceKernelWrite);
    LIB_FUNCTION("oib76F-12fk", "libkernel", 1, "libkernel", sceKernelLseek);
    LIB_FUNCTION("DRuBt2pvICk", "libkernel", 1, "libkernel", read);
    LIB_FUNCTION("Cg4srZ6TKbU", "libkernel", 1, "libkernel", sceKernelRead);
    LIB_FUNCTION("1-LFLmRFxxM", "libkernel", 1, "libkernel", sceKernelMkdir);
    LIB_FUNCTION("naInUjYt3so", "libkernel", 1, "libkernel", sceKernelRmdir);
    LIB_FUNCTION("eV9wAD2riIA", "libkernel", 1, "libkernel", sceKernelStat);
    LIB_FUNCTION("mqQMh1zPPT8", "libkernel", 1, "libkernel", posix_fstat);
    LIB_FUNCTION("kBwCPsYX-m4", "libkernel", 1, "libkernel", sceKernelFstat);
    LIB_FUNCTION("VW3TVZiM4-E", "libkernel", 1, "libkernel", sceKernelFtruncate);
    LIB_FUNCTION("WlyEA-sLDf0", "libkernel", 1, "libkernel", sceKernelTruncate);
    LIB_FUNCTION("NN01qLRhiqU", "libScePosix", 1, "libkernel", posix_rename);
    LIB_FUNCTION("52NcYU9+lEo", "libkernel", 1, "libkernel", sceKernelRename);
    LIB_FUNCTION("+r3rMFwItV4", "libkernel", 1, "libkernel", sceKernelPread);
    LIB_FUNCTION("fTx66l5iWIA", "libkernel", 1, "libkernel", sceKernelFsync);
    LIB_FUNCTION("j2AIqSqJP0w", "libkernel", 1, "libkernel", sceKernelGetdents);
    LIB_FUNCTION("taRWhTJFTgE", "libkernel", 1, "libkernel", sceKernelGetdirentries);
    LIB_FUNCTION("nKWi-N2HBV4", "libkernel", 1, "libkernel", sceKernelPwrite);
    LIB_FUNCTION("AUXVxWeJU-A", "libkernel", 1, "libkernel", sceKernelUnlink);
}

} // namespace Libraries::Kernel
