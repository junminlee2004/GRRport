// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <memory>
#include <mutex>
#include <span>
#include <stop_token>
#include <utility>
#include <fmt/format.h>
#include <fmt/ranges.h>
#include <openssl/evp.h>

#include "common/logging/log.h"
#include "common/types.h"
#include "core/file_sys/ifile.h"
#include "core/game_check/dump_check.h"

namespace GrrPort::GameCheck {

namespace {

using Core::FileSys::IBackend;
using Core::FileSys::IFile;

// The dumps the reference comes from: the US, Asian and mainland Chinese releases.
constexpr std::array<std::string_view, 3> ReferenceTitles{"CUSA01130", "CUSA01112", "CUSA02443"};
constexpr std::string_view ReferenceVersion = "01.00";

struct Form {
    /// The SHA-256 of the header and the table of contents, which holds each file's name digest,
    /// size and place.
    std::string_view contents;
    /// The SHA-256 of the whole file.
    std::string_view whole;
};

struct Archive {
    const char* path;
    u64 size;
    Form form;
    /// Mainland China's own form of the first archive: another title screen, in the same size.
    Form chinese{};
};

constexpr std::array Archives{
    Archive{"arc/arc_0_ep_0_0.psarc",
            804174127,
            {"0051138f90f8edc8e0301797295155ff58a6b324c7f1e2e4fd6b28faa3d3027e",
             "be6708f6e44487dc82532182748c872c035099205d88c8aa5536d94919781070"},
            {"93b351371cef75c0c92bfa228d9726479e459fe1f87454f5525c7aabbf21992d",
             "a73ef47ccaaf48cbf3c450113fbf5a5409310168a7471d74a3e3e158cd452cc2"}},
    Archive{"arc/arc_0_ep_1_7.psarc",
            1575361608,
            {"0ac15f69544e810a6ff13d7bc7c296c9cae68111897a295aba698323de108aa6",
             "fef900c1004b04d11a1224ff433472f5b2faf0dcfb76edb62b4d46b10d6517eb"}},
    Archive{"arc/arc_1_ep_8_11.psarc",
            1200485037,
            {"8f3ab3f111ce25a8f5b9dcadcc4ae6e578230df3beb0ec34322f19cb21b0a961",
             "c79be0cd3d14e27b6f65b6c4d0b6ea288f4918228f6467a3db9ab476c3359ed3"}},
    Archive{"arc/arc_2_ep_12_30.psarc",
            2758017112,
            {"f038088520829c35aac3a0a157f3f5d7f784dcf54cd02fe9b26a544ba096a5a7",
             "0c12eb9ea50619729d29352e4136fcbd0aa17c44a653265d5b79a014e0e4dea3"}},
    Archive{"arc/arc_3_ep_31_31.psarc",
            3471450325,
            {"5bb7c2cf7e4b6409d20b056088f4f1767e67db5f14a68bcf1fa359e6b80a22ac",
             "a23a19ff0b2ef3bb3d283c333b8cbabe7dc03ce25d7c1b0826476b4ace9c4573"}},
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
// The bytes a whole read of an archive takes at a time.
constexpr u64 WholeReadBytes = 4_MB;
constexpr std::string_view ArchiveFolder = "arc/";

std::vector<std::string> g_lines;

void Write(const std::string& line) {
    LOG_INFO(Loader, "GRRport: dump: {}", line);
}

// Logs a line and keeps it for LogDumpAgain.
void Log(std::string line) {
    Write(line);
    g_lines.push_back(std::move(line));
}

bool ReadStart(IFile& file, std::span<u8> bytes) {
    return file.Seek(0, Common::FS::SeekOrigin::SetOrigin) &&
           file.Read(bytes.data(), bytes.size()) == static_cast<s64>(bytes.size());
}

class Hash {
public:
    Hash() {
        EVP_DigestInit_ex(context.get(), EVP_sha256(), nullptr);
    }

    void Add(std::span<const u8> bytes) {
        EVP_DigestUpdate(context.get(), bytes.data(), bytes.size());
    }

    std::string Finish() {
        std::array<u8, EVP_MAX_MD_SIZE> digest{};
        unsigned int size = 0;
        EVP_DigestFinal_ex(context.get(), digest.data(), &size);
        return fmt::format("{:02x}", fmt::join(std::span{digest}.first(size), ""));
    }

private:
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context{EVP_MD_CTX_new(),
                                                                    &EVP_MD_CTX_free};
};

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
    Hash hash;
    hash.Add(toc);
    return hash.Finish();
}

bool HasReference(std::string_view title_id, std::string_view version) {
    return std::ranges::contains(ReferenceTitles, title_id) && version == ReferenceVersion;
}

const char* Answer(bool good, bool reference) {
    return good        ? "as in a good dump"
           : reference ? "NOT as in a good dump"
                       : "no reference for this release";
}

} // namespace

std::vector<std::string> CompareDump(std::string_view title_id, std::string_view version,
                                     IBackend& game, IBackend* update) {
    const bool reference = HasReference(title_id, version);
    std::vector<std::string> differing;
    for (const Archive& archive : Archives) {
        IBackend& root = update != nullptr && update->Exists(archive.path) ? *update : game;
        const std::unique_ptr<IFile> file =
            root.Exists(archive.path) ? root.Open(archive.path, Common::FS::FileAccessMode::Read)
                                      : nullptr;
        const u64 size = file != nullptr ? file->Size() : 0;
        const std::string hash = file != nullptr ? TocHash(*file) : "missing";
        const bool good = size == archive.size &&
                          (hash == archive.form.contents || hash == archive.chinese.contents);
        Log(fmt::format("{}, {} bytes, contents {}: {}", archive.path, size, hash,
                        Answer(good, reference)));
        if (!good && reference) {
            differing.emplace_back(archive.path);
        }
    }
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

WholeRead::WholeRead(std::string title_id, std::string version,
                     std::vector<std::filesystem::path> roots) {
    for (const Archive& archive : Archives) {
        archives.push_back({.name = std::string{archive.path}.substr(ArchiveFolder.size())});
    }
    thread =
        std::jthread{[this, reference = HasReference(title_id, version), roots = std::move(roots)](
                         const std::stop_token& stop) { Run(stop, reference, roots); }};
}

std::vector<WholeArchive> WholeRead::Read() const {
    std::scoped_lock lock{mutex};
    return archives;
}

double ReadShare(const std::vector<WholeArchive>& archives) {
    u64 size = 0;
    u64 read = 0;
    for (const WholeArchive& archive : archives) {
        using State = WholeArchive::State;
        size += archive.size;
        // An archive with its answer counts whole.
        read += archive.state == State::Waiting || archive.state == State::Reading ? archive.read
                                                                                   : archive.size;
    }
    return size == 0 ? 0.0 : static_cast<double>(read) / static_cast<double>(size);
}

bool Answered(const std::vector<WholeArchive>& archives) {
    return std::ranges::none_of(archives, [](const WholeArchive& archive) {
        return archive.state == WholeArchive::State::Waiting ||
               archive.state == WholeArchive::State::Reading;
    });
}

void WholeRead::Run(const std::stop_token& stop, bool reference,
                    const std::vector<std::filesystem::path>& roots) {
    using State = WholeArchive::State;
    std::vector<std::unique_ptr<IBackend>> opened;
    for (const std::filesystem::path& root : roots) {
        if (std::unique_ptr<IBackend> files = Core::FileSys::OpenGameBackend(root)) {
            opened.push_back(std::move(files));
        }
    }
    // The first root that holds an archive has the one the game reads. Every archive is opened
    // before the reads, so that the bytes of all of them count from the start.
    std::array<std::unique_ptr<IFile>, Archives.size()> found;
    for (size_t index = 0; index < Archives.size(); ++index) {
        const auto holder = std::ranges::find_if(
            opened, [&](const auto& files) { return files->Exists(Archives[index].path); });
        if (holder != opened.end()) {
            found[index] = (*holder)->Open(Archives[index].path, Common::FS::FileAccessMode::Read);
        }
        if (found[index] != nullptr) {
            const u64 size = found[index]->Size();
            std::scoped_lock lock{mutex};
            archives[index].size = size;
        }
    }
    std::vector<u8> bytes(WholeReadBytes);
    for (size_t index = 0; index < Archives.size(); ++index) {
        const Archive& archive = Archives[index];
        const auto set = [&](u64 read, State state) {
            std::scoped_lock lock{mutex};
            archives[index].read = read;
            archives[index].state = state;
        };
        // Only this thread writes the size.
        const u64 size = archives[index].size;
        Hash hash;
        u64 read = 0;
        while (read < size) {
            set(read, State::Reading);
            if (stop.stop_requested()) {
                return;
            }
            const s64 got =
                found[index]->Read(bytes.data(), std::min<u64>(bytes.size(), size - read));
            if (got <= 0) {
                break;
            }
            hash.Add(std::span{bytes}.first(static_cast<size_t>(got)));
            read += static_cast<u64>(got);
        }
        if (size == 0 || read != size) {
            Log(fmt::format("{}, {} bytes, cannot be read after byte {}", archive.path, size,
                            read));
            set(read, State::Unread);
            continue;
        }
        const std::string whole = hash.Finish();
        const bool good = whole == archive.form.whole || whole == archive.chinese.whole;
        Log(fmt::format("{}, {} bytes, whole file {}: {}", archive.path, size, whole,
                        Answer(good, reference)));
        set(read, good ? State::Good : reference ? State::Differs : State::NoReference);
    }
}

void LogDumpAgain() {
    std::ranges::for_each(g_lines, Write);
}

} // namespace GrrPort::GameCheck
