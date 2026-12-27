// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
#include "launcher/save_import.h"

namespace GrrPort::Launcher {

namespace fs = std::filesystem;

namespace {

using Names = std::vector<std::string>;

constexpr int SearchDepth = 5;
// The search runs in the launcher's own thread, so a whole drive must not hold it for long.
constexpr size_t SearchFolders = 20000;

// Whether a folder holds a folder or a file of the name that is not empty.
bool Holds(const fs::path& folder, const std::string& name) {
    std::error_code ec;
    return fs::exists(folder / name, ec) && !fs::is_empty(folder / name, ec) && !ec;
}

// The folder of the kind in a user folder, when it holds one of the names.
fs::path DataOf(const fs::path& user, std::string_view kind, const Names& names) {
    const fs::path data = user / "home" / "1000" / kind;
    for (const std::string& name : names) {
        if (Holds(data, name)) {
            return data;
        }
    }
    return {};
}

// The data of the user folder nearest to top, in it or up to SearchDepth folders below it.
fs::path FindBelow(const fs::path& top, std::string_view kind, const Names& names) {
    std::vector<fs::path> level{top};
    size_t searched = 0;
    for (int depth = 0; depth <= SearchDepth && !level.empty(); ++depth) {
        std::vector<fs::path> below;
        for (const fs::path& folder : level) {
            if (fs::path data = DataOf(folder / "user", kind, names); !data.empty()) {
                return data;
            }
            if (++searched == SearchFolders) {
                return {};
            }
            if (depth == SearchDepth) {
                continue;
            }
            std::error_code ec;
            fs::directory_iterator entry{folder, fs::directory_options::skip_permission_denied, ec};
            for (; !ec && entry != fs::directory_iterator{}; entry.increment(ec)) {
                std::error_code kind;
                if (entry->is_directory(kind) && !entry->is_symlink(kind)) {
                    below.push_back(entry->path());
                }
            }
        }
        level = std::move(below);
    }
    return {};
}

// Whether folder is above, or is inside it.
bool Within(fs::path folder, const fs::path& above) {
    std::error_code ec;
    for (;; folder = folder.parent_path()) {
        if (fs::equivalent(folder, above, ec)) {
            return true;
        }
        if (folder == folder.parent_path()) {
            return false;
        }
    }
}

} // namespace

fs::path FindUserData(const fs::path& picked, const fs::path& account, std::string_view kind,
                      const Names& names) {
    std::error_code ec;
    fs::path folder = fs::absolute(picked, ec).lexically_normal();
    if (!folder.has_filename()) {
        folder = folder.parent_path();
    }
    if (fs::path data = FindBelow(folder, kind, names); !data.empty()) {
        return data;
    }
    for (int depth = 0; depth < SearchDepth && folder != folder.parent_path(); ++depth) {
        folder = folder.parent_path();
        if (fs::path data = DataOf(folder / "user", kind, names); !data.empty()) {
            return data;
        }
    }
    return account.empty() ? fs::path{} : DataOf(account, kind, names);
}

std::optional<fs::path> ImportSaveData(const fs::path& found, const fs::path& saves,
                                       const Titles& titles) {
    std::error_code ec;
    // A copy into a folder of the copied one never ends.
    if (Within(fs::weakly_canonical(saves, ec), found)) {
        return std::nullopt;
    }
    // The copy is whole before the folders change names, so a copy that fails changes nothing.
    fs::path staged = saves;
    staged += ".importing";
    fs::remove_all(staged, ec);
    bool copied = false;
    fs::create_directories(staged, ec);
    for (const std::string& title : titles) {
        if (!ec && Holds(found, title)) {
            fs::copy(found / title, staged / title, fs::copy_options::recursive, ec);
            copied = true;
        }
    }
    if (ec || !copied) {
        fs::remove_all(staged, ec);
        return std::nullopt;
    }
    // A folder without saves is removed; one with saves takes the first free backup name.
    fs::path backup;
    fs::remove(saves, ec);
    if (fs::exists(saves, ec)) {
        backup = saves;
        backup += ".old";
        for (int number = 2; fs::exists(backup, ec); ++number) {
            backup = saves;
            backup += ".old." + std::to_string(number);
        }
        fs::rename(saves, backup, ec);
        if (ec) {
            fs::remove_all(staged, ec);
            return std::nullopt;
        }
    }
    fs::rename(staged, saves, ec);
    if (ec) {
        if (backup.empty()) {
            fs::create_directory(saves, ec);
        } else {
            fs::rename(backup, saves, ec);
        }
        fs::remove_all(staged, ec);
        return std::nullopt;
    }
    return backup;
}

} // namespace GrrPort::Launcher
