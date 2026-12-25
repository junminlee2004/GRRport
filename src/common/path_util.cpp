// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <cstdlib>
#include <fstream>
#include <unordered_map>
#include "common/logging/log.h"
#include "common/path_util.h"
#include "common/scope_exit.h"
#include "common/types.h"
#include "core/file_sys/ifile.h"

#ifdef __APPLE__
#include <CoreFoundation/CFBundle.h>
#include <dlfcn.h>
#include <sys/param.h>
#endif

#ifdef _WIN32
#include <windows.h>
#endif

#ifndef MAX_PATH
// This is the maximum number of UTF-8 code units permissible in all other OSes' file paths
#define MAX_PATH 1024
#endif

namespace Common::FS {

namespace fs = std::filesystem;

#ifdef __APPLE__
using IsTranslocatedURLFunc = Boolean (*)(CFURLRef path, bool* isTranslocated,
                                          CFErrorRef* __nullable error);
using CreateOriginalPathForURLFunc = CFURLRef __nullable (*)(CFURLRef translocatedPath,
                                                             CFErrorRef* __nullable error);

static CFURLRef UntranslocateBundlePath(const CFURLRef bundle_path) {
    if (void* security_handle =
            dlopen("/System/Library/Frameworks/Security.framework/Security", RTLD_LAZY)) {
        SCOPE_EXIT {
            dlclose(security_handle);
        };

        const auto IsTranslocatedURL = reinterpret_cast<IsTranslocatedURLFunc>(
            dlsym(security_handle, "SecTranslocateIsTranslocatedURL"));
        const auto CreateOriginalPathForURL = reinterpret_cast<CreateOriginalPathForURLFunc>(
            dlsym(security_handle, "SecTranslocateCreateOriginalPathForURL"));

        bool is_translocated = false;
        if (IsTranslocatedURL && CreateOriginalPathForURL &&
            IsTranslocatedURL(bundle_path, &is_translocated, nullptr) && is_translocated) {
            return CreateOriginalPathForURL(bundle_path, nullptr);
        }
    }
    return nullptr;
}

// The app bundle that holds the executable, or the folder that does when there is none.
static std::optional<std::filesystem::path> GetBundleDirectory() {
    if (CFBundleRef bundle_ref = CFBundleGetMainBundle()) {
        if (CFURLRef bundle_url_ref = CFBundleCopyBundleURL(bundle_ref)) {
            SCOPE_EXIT {
                CFRelease(bundle_url_ref);
            };

            CFURLRef untranslocated_url_ref = UntranslocateBundlePath(bundle_url_ref);
            SCOPE_EXIT {
                if (untranslocated_url_ref) {
                    CFRelease(untranslocated_url_ref);
                }
            };

            char app_bundle_path[MAXPATHLEN];
            if (CFURLGetFileSystemRepresentation(
                    untranslocated_url_ref ? untranslocated_url_ref : bundle_url_ref, true,
                    reinterpret_cast<u8*>(app_bundle_path), sizeof(app_bundle_path))) {
                return std::filesystem::path{app_bundle_path};
            }
        }
    }
    return std::nullopt;
}
#endif

// The folder that holds the executable, on macOS the one that holds its app bundle, and on Linux
// the one that holds its AppImage.
static fs::path ExecutableDirectory() {
#ifdef _WIN32
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length =
            GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (length == 0) {
            return fs::current_path();
        }
        if (length < path.size()) {
            path.resize(length);
            return fs::path{path}.parent_path();
        }
        path.resize(path.size() * 2);
    }
#elif defined(__APPLE__)
    if (const auto bundle = GetBundleDirectory()) {
        return bundle->extension() == ".app" ? bundle->parent_path() : *bundle;
    }
    return fs::current_path();
#else
    // An AppImage runs from a read-only mount, so the folder that holds the AppImage counts.
    if (const char* const appimage = std::getenv("APPIMAGE")) {
        return fs::path{appimage}.parent_path();
    }
    std::error_code ec;
    const auto executable = fs::read_symlink("/proc/self/exe", ec);
    return ec ? fs::current_path() : executable.parent_path();
#endif
}

static auto UserPaths = [] {
    // GRRport keeps every file of its own in userdata beside the executable, made if missing.
    const auto user_dir = ExecutableDirectory() / PORTABLE_DIR;

    std::unordered_map<PathType, fs::path> paths;

    const auto create_path = [&](PathType shad_path, const fs::path& new_path) {
        std::error_code ec; // main tells the player when the folder cannot be used
        std::filesystem::create_directory(new_path, ec);
        paths.insert_or_assign(shad_path, new_path);
    };

    create_path(PathType::UserDir, user_dir);
    create_path(PathType::LogDir, user_dir / LOG_DIR);
    create_path(PathType::GameDataDir, user_dir / GAMEDATA_DIR);
    create_path(PathType::TrophyDir, user_dir / TROPHY_DIR);
    create_path(PathType::SaveDataDir, user_dir / SAVEDATA_DIR);
    create_path(PathType::ShaderDir, user_dir / SHADER_DIR);

    return paths;
}();

bool IsUserDirWritable() {
    const fs::path probe = GetUserPath(PathType::UserDir) / "write.test";
    const bool written = (std::ofstream{probe} << "ok").flush().good();
    std::error_code ec;
    fs::remove(probe, ec);
    return written && fs::is_directory(GetUserPath(PathType::LogDir), ec);
}

std::string PathToUTF8String(const std::filesystem::path& path) {
    const auto u8_string = path.u8string();
    return std::string{u8_string.begin(), u8_string.end()};
}

bool WriteWholeFile(const std::filesystem::path& path, std::string_view text) {
    fs::path written = path;
    written += ".new";
    {
        std::ofstream out{written, std::ios::binary | std::ios::trunc};
        out << text;
        out.flush();
        if (!out.good()) {
            LOG_ERROR(Config, "GRRport: could not write {}", PathToUTF8String(written));
            return false;
        }
    }
    std::error_code error;
    fs::rename(written, path, error);
    if (error) {
        LOG_ERROR(Config, "GRRport: could not replace {}: {}", PathToUTF8String(path),
                  error.message());
        return false;
    }
    return true;
}

const fs::path& GetUserPath(PathType shad_path) {
    return UserPaths.at(shad_path);
}

} // namespace Common::FS
