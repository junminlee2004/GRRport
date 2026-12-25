// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <future>
#include <optional>
#include <string>

// The launcher's update check. When the launcher opens it asks GitHub for GRRport's latest stable
// release and offers one that is ahead of this build. It downloads and installs nothing: when the
// player agrees, the release's page opens in the browser.
namespace GrrPort::Launcher::Updater {

/// A stable release whose build is ahead of this one.
struct Release {
    /// The release's title and its notes, as written on GitHub.
    std::string name;
    std::string notes;
    /// The address of its page on GitHub.
    std::string page;
};

/// Asks GitHub for the latest stable release on a thread of its own; pre-releases do not count.
/// The answer holds the release when its build is ahead of this one, and nothing otherwise or
/// when GitHub does not answer.
std::future<std::optional<Release>> Check();

} // namespace GrrPort::Launcher::Updater
