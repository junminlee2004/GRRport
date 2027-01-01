// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <string>

#include "common/logging/log.h"
#include "common/singleton.h"
#include "core/file_sys/fs.h"
#include "core/recompiled/recompiled.h"
#include "graphics/grrport/grr/loose_files.h"
#include "graphics/grrport/hooks.h"

namespace GrrPort::Grr::LooseFiles {

namespace {

// FUN_004052c0(path, name, mode) writes where the file library finds a file and returns 0 or an
// error. It looks a name up in each mounted archive. Mode 2 is for writing, and a name after '#'
// is a path already.
constexpr Hooks::Entry FindFile{0x4052c0, 6, Hooks::FramePrologue};
constexpr s32 ToWrite = 2;
// All seven callers of FUN_004052c0 have room for this many bytes.
constexpr size_t PathBytes = 256;
// FUN_005ed860(path) mounts an archive and returns its slot, or -1. Both callers pass over the
// result. An archive that is not there could stop the game in FUN_00404940.
constexpr Hooks::Entry MountArchive{0x5ed860, 6, Hooks::FramePrologue};

using FindFileFunction = s32 PS4_SYSV_ABI (*)(char* path, const char* name, s32 mode);
FindFileFunction g_find_file = nullptr;

s32 PS4_SYSV_ABI OnFindFile(char* path, const char* name, s32 mode) {
    const s32 result = Core::Recompiled::Call(g_find_file, path, name, mode);
    if (result >= 0 || mode == ToWrite || *name == '#') {
        return result;
    }
    // As the game does, without a device before a colon and without a leading slash.
    std::string file{name};
    if (const size_t end = file.find_first_of("./\\:", 1);
        end != std::string::npos && file[end] == ':') {
        file.erase(0, end + 1);
    }
    std::ranges::replace(file, '\\', '/');
    file.erase(0, file.find_first_not_of('/'));
    file.insert(0, "/app0/");
    if (file.size() >= PathBytes ||
        !Common::Singleton<Core::FileSys::MntPoints>::Instance()->Exists(file)) {
        return result;
    }
    path[file.copy(path, file.size())] = '\0';
    return 0;
}

s32 PS4_SYSV_ABI OnMountArchive(const char*) {
    return -1;
}

} // namespace

void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    const void* original = nullptr;
    if (Hooks::Replace(module_base, FindFile, c, capacity,
                       reinterpret_cast<const void*>(&OnFindFile),
                       &original) != Hooks::Result::Hooked ||
        Hooks::Replace(module_base, MountArchive, c, capacity,
                       reinterpret_cast<const void*>(&OnMountArchive)) != Hooks::Result::Hooked) {
        LOG_ERROR(Loader, "GRRport: the game's files are not looked up by the expected code");
    }
    g_find_file = reinterpret_cast<FindFileFunction>(const_cast<void*>(original));
}

} // namespace GrrPort::Grr::LooseFiles
