// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <string>
#include <string_view>
#include <vector>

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

/// Logs CompareDump's lines once more: the game's log replaces the one they went to first.
void LogDumpAgain();

} // namespace GrrPort::GameCheck
