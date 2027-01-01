// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "common/assert.h"
#include "common/logging/log.h"
#include "core/recompiled/recompiled.h"
#include "graphics/grrport/grr/comics.h"
#include "graphics/grrport/grr/scripts.h"
#include "graphics/grrport/hooks.h"

namespace GrrPort::Grr::Comics {

namespace {

// void FUN_012b7330(comic, job): loads "gcd/<name>.gcd" of a comic with a name, in a job of its
// own that waits for each read.
constexpr Hooks::Entry LoadComic{0x12b7330, 6, Hooks::FramePrologue};
// void FUN_005fcfc0(job, file, to, size, 0, offset or -1 for the next bytes, -1, 1).
constexpr Hooks::Entry ReadFile{0x5fcfc0, 6, Hooks::FramePrologue};

// A comic's name, a std::string of the game's library, and its file.
constexpr u64 ComicName = 0x10;
constexpr u64 ComicNameCapacity = 0x28;
constexpr u64 InlineCapacity = 15;
constexpr u64 ComicFile = 0x34;

constexpr u32 NextBytes = 0xffffffff;
constexpr u32 HeaderSize = 16;
// {"gcdL", 0, ?, chunks}.
constexpr u32 ComicMagic = 0x4c646367;
constexpr u32 MaxChunks = 4096;

using LoadComicFunction = void PS4_SYSV_ABI (*)(u64 comic, u64 job);
using ReadFileFunction = void PS4_SYSV_ABI (*)(u64 job, u32 file, u8* to, u32 size, u32 flag,
                                               u32 offset, u32 priority, u32 wait);

LoadComicFunction g_load_comic = nullptr;
ReadFileFunction g_read_file = nullptr;

struct Entry {
    const char* name = nullptr;
    const char* script = nullptr;
    u32 added = 0;
    Build build = nullptr;

    // The comic while its job loads it, or 0. Only that job uses what follows.
    std::atomic<u64> loading{0};
    std::atomic<u64> job{0};
    std::atomic<bool> changed{false};
    u32 file_chunks = 0;
    TitleComic::Comic comic;
};
std::array<Entry, 2> g_entries;

template <typename T>
T Load(u64 address) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
    return value;
}

std::string_view NameOf(u64 comic) {
    return Load<u64>(comic + ComicNameCapacity) > InlineCapacity
               ? Load<const char*>(comic + ComicName)
               : reinterpret_cast<const char*>(comic + ComicName);
}

Entry* Find(std::string_view name) {
    const auto entry = std::ranges::find_if(g_entries, [&](const Entry& candidate) {
        return candidate.name != nullptr && candidate.name == name;
    });
    return entry != g_entries.end() ? &*entry : nullptr;
}

void PS4_SYSV_ABI OnLoadComic(u64 comic, u64 job) {
    Entry* const entry = Find(NameOf(comic));
    u64 none = 0;
    // What is added would do nothing without the script's part.
    if (entry == nullptr || !Scripts::Changed(entry->script) ||
        !entry->loading.compare_exchange_strong(none, comic)) {
        Core::Recompiled::Call(g_load_comic, comic, job);
        return;
    }
    entry->changed = false;
    entry->file_chunks = 0;
    entry->job = job;
    Core::Recompiled::Call(g_load_comic, comic, job);
    entry->comic = {};
    entry->loading = 0;
    if (!entry->changed) {
        LOG_WARNING(Loader, "GRRport: the comic {} is not the expected one and stays as it is",
                    entry->name);
    }
}

void PS4_SYSV_ABI OnReadFile(u64 job, u32 file, u8* to, u32 size, u32 flag, u32 offset,
                             u32 priority, u32 wait) {
    const auto found = std::ranges::find_if(g_entries, [&](const Entry& candidate) {
        const u64 comic = candidate.loading;
        return comic != 0 && job == candidate.job && file == Load<u32>(comic + ComicFile);
    });
    if (found == g_entries.end()) {
        Core::Recompiled::Call(g_read_file, job, file, to, size, flag, offset, priority, wait);
        return;
    }
    Entry& entry = *found;
    if (offset != NextBytes) {
        if (entry.changed && offset >= TitleComic::DataOffset) {
            std::memcpy(to, entry.comic.data.data() + (offset - TitleComic::DataOffset), size);
            return;
        }
        Core::Recompiled::Call(g_read_file, job, file, to, size, flag, offset, priority, wait);
        return;
    }
    // The header, then the table, for which the game makes room by the header's count.
    if (entry.file_chunks == 0) {
        Core::Recompiled::Call(g_read_file, job, file, to, size, flag, offset, priority, wait);
        std::array<u32, 4> header{};
        if (size == HeaderSize) {
            std::memcpy(header.data(), to, sizeof(header));
        }
        if (header[0] == ComicMagic && header[3] != 0 && header[3] <= MaxChunks) {
            entry.file_chunks = header[3];
            header[3] += entry.added;
            std::memcpy(to, header.data(), sizeof(header));
        }
        return;
    }
    std::vector<TitleComic::Chunk> table(entry.file_chunks);
    const u32 table_size = static_cast<u32>(table.size() * sizeof(TitleComic::Chunk));
    Core::Recompiled::Call(g_read_file, job, file, to, table_size, flag, offset, priority, wait);
    std::memcpy(table.data(), to, table_size);
    std::optional<TitleComic::Comic> built =
        entry.build(table, [&](u8* chunk, u32 chunk_offset, u32 chunk_size) {
            Core::Recompiled::Call(g_read_file, job, file, chunk, chunk_size, flag, chunk_offset,
                                   priority, wait);
        });
    if (built) {
        entry.comic = std::move(*built);
        table = entry.comic.table;
        entry.changed = true;
    } else {
        table.resize(table.size() + entry.added, {.type = TitleComic::UnusedType});
    }
    std::memcpy(to, table.data(), table.size() * sizeof(TitleComic::Chunk));
}

} // namespace

void Change(const char* name, const char* script, u32 added, Build build) {
    const auto entry = std::ranges::find(g_entries, nullptr, &Entry::name);
    ASSERT(entry != g_entries.end());
    entry->name = name;
    entry->script = script;
    entry->added = added;
    entry->build = build;
}

bool Changed(const char* name) {
    const Entry* const entry = Find(name);
    return entry != nullptr && entry->changed;
}

bool Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    const auto replace = [&](const Hooks::Entry& entry, auto target, auto& original) {
        const void* address = nullptr;
        if (Hooks::Replace(module_base, entry, c, capacity, reinterpret_cast<const void*>(target),
                           &address) != Hooks::Result::Hooked) {
            return false;
        }
        original = reinterpret_cast<std::remove_reference_t<decltype(original)>>(
            const_cast<void*>(address));
        return true;
    };
    if (!replace(ReadFile, &OnReadFile, g_read_file) ||
        !replace(LoadComic, &OnLoadComic, g_load_comic)) {
        LOG_ERROR(Loader, "GRRport: the comics are not loaded by the expected code");
        return false;
    }
    return true;
}

} // namespace GrrPort::Grr::Comics
