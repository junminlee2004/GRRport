// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <memory>
#include <span>
#include <fmt/format.h>
#include <openssl/evp.h>

#include "common/logging/log.h"
#include "common/types.h"
#include "core/file_sys/ifile.h"
#include "core/game_check/dump_check.h"

namespace GrrPort::GameCheck {

namespace {

using Core::FileSys::IBackend;
using Core::FileSys::IFile;

// The dump the reference comes from.
constexpr std::string_view ReferenceTitle = "CUSA01130";
constexpr std::string_view ReferenceVersion = "01.00";

struct Archive {
    const char* path;
    u64 size;
    /// The SHA-256 of the header and the table of contents, which holds each file's name digest,
    /// size and place.
    std::string_view hash;
};

constexpr std::array Archives{
    Archive{"arc/arc_0_ep_0_0.psarc", 804174127,
            "0051138f90f8edc8e0301797295155ff58a6b324c7f1e2e4fd6b28faa3d3027e"},
    Archive{"arc/arc_0_ep_1_7.psarc", 1575361608,
            "0ac15f69544e810a6ff13d7bc7c296c9cae68111897a295aba698323de108aa6"},
    Archive{"arc/arc_1_ep_8_11.psarc", 1200485037,
            "8f3ab3f111ce25a8f5b9dcadcc4ae6e578230df3beb0ec34322f19cb21b0a961"},
    Archive{"arc/arc_2_ep_12_30.psarc", 2758017112,
            "f038088520829c35aac3a0a157f3f5d7f784dcf54cd02fe9b26a544ba096a5a7"},
    Archive{"arc/arc_3_ep_31_31.psarc", 3471450325,
            "5bb7c2cf7e4b6409d20b056088f4f1767e67db5f14a68bcf1fa359e6b80a22ac"},
};

// The folders the five archives hold between them.
constexpr std::array ExtractedFolders{"bp",   "eaf",  "font", "gcd",  "gfx", "gfx1",
                                      "gfx2", "hkx",  "lua",  "mp4",  "sxd", "sys",
                                      "tex",  "tex1", "tex2", "tex3", "txb", "xml"};

// The table of contents' length, header included, is a big-endian word of a PSARC file's header.
constexpr u64 HeaderBytes = 32;
constexpr u64 HeaderTocLength = 12;
// A table of contents larger than this is not one of the game's.
constexpr u64 MaxTocBytes = 16_MB;

std::vector<std::string> g_lines;

bool ReadStart(IFile& file, std::span<u8> bytes) {
    return file.Seek(0, Common::FS::SeekOrigin::SetOrigin) &&
           file.Read(bytes.data(), bytes.size()) == static_cast<s64>(bytes.size());
}

// The hash of the archive's header and table of contents, or why there is none.
std::string TocHash(IFile& file) {
    std::array<u8, HeaderBytes> header{};
    if (!ReadStart(file, header) ||
        !std::ranges::equal(std::span{header}.first(4), std::string_view{"PSAR"}, {}, {},
                            [](char c) { return static_cast<u8>(c); })) {
        return "no archive header";
    }
    u64 length = 0;
    for (const u8 byte : std::span{header}.subspan(HeaderTocLength, 4)) {
        length = length << 8 | byte;
    }
    if (length > std::min(file.Size(), MaxTocBytes)) {
        return "no table of contents";
    }
    std::vector<u8> toc(length);
    if (!ReadStart(file, toc)) {
        return "an unreadable table of contents";
    }
    std::array<u8, EVP_MAX_MD_SIZE> digest{};
    unsigned int digest_bytes = 0;
    EVP_Digest(toc.data(), toc.size(), digest.data(), &digest_bytes, EVP_sha256(), nullptr);
    std::string hash;
    for (const u8 byte : std::span{digest}.first(digest_bytes)) {
        hash += fmt::format("{:02x}", byte);
    }
    return hash;
}

} // namespace

std::vector<std::string> CompareDump(std::string_view title_id, std::string_view version,
                                     IBackend& game, IBackend* update) {
    const bool reference = title_id == ReferenceTitle && version == ReferenceVersion;
    std::vector<std::string> differing;
    for (const Archive& archive : Archives) {
        IBackend& root = update != nullptr && update->Exists(archive.path) ? *update : game;
        const std::unique_ptr<IFile> file =
            root.Exists(archive.path) ? root.Open(archive.path, Common::FS::FileAccessMode::Read)
                                      : nullptr;
        const u64 size = file != nullptr ? file->Size() : 0;
        const std::string hash = file != nullptr ? TocHash(*file) : "missing";
        const bool good = size == archive.size && hash == archive.hash;
        g_lines.push_back(fmt::format("{}, {} bytes, contents {}: {}", archive.path, size, hash,
                                      good        ? "as in a good dump"
                                      : reference ? "NOT as in a good dump"
                                                  : "no reference for this release"));
        if (!good && reference) {
            differing.emplace_back(archive.path);
        }
    }
    LogDumpAgain();
    return differing;
}

bool IsExtracted(IBackend& game, IBackend* update) {
    const auto any = [&](auto&& holds) {
        return holds(game) || (update != nullptr && holds(*update));
    };
    if (std::ranges::any_of(Archives, [&](const Archive& archive) {
            return any([&](IBackend& files) {
                return files.Exists(archive.path) && !files.IsDirectory(archive.path);
            });
        })) {
        return false;
    }
    return std::ranges::all_of(ExtractedFolders, [&](const char* folder) {
        return any([&](IBackend& files) { return files.IsDirectory(folder); });
    });
}

void LogDumpAgain() {
    for (const std::string& line : g_lines) {
        LOG_INFO(Loader, "GRRport: dump: {}", line);
    }
}

} // namespace GrrPort::GameCheck
