// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <filesystem>
#include <mutex>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "common/types.h"

namespace Core::FileSys {
class IBackend;
}

namespace GrrPort::GameCheck {

/// Logs the size and the table of contents' hash of the game's archives, the update's over the
/// game's, and compares them with those of a good dump. Returns the archives that differ; none for
/// a release or a version without a reference.
std::vector<std::string> CompareDump(std::string_view title_id, std::string_view version,
                                     Core::FileSys::IBackend& game,
                                     Core::FileSys::IBackend* update);

/// Whether the dump holds none of the game's archives but the folders in them, extracted over it.
bool IsExtracted(Core::FileSys::IBackend& game, Core::FileSys::IBackend* update);

/// Logs the lines of CompareDump and of every WholeRead once more: the game's log replaces the one
/// they went to first.
void LogDumpAgain();

/// One of the game's archives in a read of them whole.
struct WholeArchive {
    enum class State {
        Waiting,
        Reading,
        Good,
        Differs,
        NoReference,
        Unread,
    };

    std::string name;
    u64 size = 0;
    /// The bytes read so far.
    u64 read = 0;
    State state = State::Waiting;
};

/// The share of the bytes of all the archives a whole read has read, from 0 to 1.
double ReadShare(const std::vector<WholeArchive>& archives);

/// Whether every archive has its answer.
bool Answered(const std::vector<WholeArchive>& archives);

/// Reads the game's archives whole on a thread of its own and compares their SHA-256 with that of
/// a good dump, which shows damage that size and table of contents hide. Destroying the object
/// ends the reads.
class WholeRead {
public:
    /// roots are the dump's folders or .zar archives, the update's before the game's.
    WholeRead(std::string title_id, std::string version, std::vector<std::filesystem::path> roots);

    /// The archives as they stand.
    std::vector<WholeArchive> Read() const;

private:
    void Run(const std::stop_token& stop, bool reference,
             const std::vector<std::filesystem::path>& roots);

    mutable std::mutex mutex;
    std::vector<WholeArchive> archives;
    // The last member: it ends and joins before the others go.
    std::jthread thread;
};

} // namespace GrrPort::GameCheck
