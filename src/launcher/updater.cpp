// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string_view>
#include <system_error>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>
#include <httplib.h>
#include <nlohmann/json.hpp>
// httplib brings zlib, whose names miniz would define again.
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include <miniz.h>
#ifdef __APPLE__
#include <sys/stat.h>
#endif

#include "common/arch.h"
#include "common/logging/log.h"
#include "common/path_util.h"
#include "common/scm_rev.h"
#include "launcher/updater.h"

namespace GrrPort::Launcher::Updater {

namespace {

constexpr const char* GitHub = "https://api.github.com";
constexpr std::string_view Repository = "/repos/junminlee2004/GRRport";
// A release holds a zip for each system, which its name's ending tells, and each zip holds the
// executable, files for the user folder in userdata, and files that go beside the executable. The
// one for macOS holds a folder with the app bundle and an empty userdata.
#ifdef _WIN32
constexpr std::string_view ZipEnding = "Windows.zip";
constexpr std::string_view ExecutableEnding = ".exe";
#elif defined(__APPLE__)
constexpr std::string_view ZipEnding = "macOS.zip";
constexpr std::string_view BundleEnding = ".app/";
#elif defined(__linux__) && defined(ARCH_ARM64)
constexpr std::string_view ZipEnding = "Linux.ARM64.zip";
constexpr std::string_view ExecutableEnding = ".AppImage";
#else
constexpr std::string_view ZipEnding = "Linux.zip";
constexpr std::string_view ExecutableEnding = ".AppImage";
#endif
#ifndef __APPLE__
constexpr std::string_view UserFolder = "userdata/";
#endif
// What a replaced file is called while it is still in use.
constexpr std::string_view ReplacedEnding = ".grrport-old";

// GitHub answers no request without a User-Agent.
const httplib::Headers Headers{{"User-Agent", "GRRport"}};

// GitHub's limit for a release's file. The zip comes through a receiver of our own: a response that
// httplib keeps itself stops at 100 MB after a redirect.
constexpr size_t LargestZip = size_t{2} << 30;

#ifndef _WIN32
// The system's certificate authorities. The TLS library looks in a folder that no system has.
constexpr std::array AuthorityFiles{
    "/etc/ssl/certs/ca-certificates.crt",                // Debian, Ubuntu, Arch
    "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem", // Fedora
    "/etc/ssl/ca-bundle.pem",                            // openSUSE
    "/etc/ssl/cert.pem",                                 // Alpine, macOS
};
#endif

// Sets the timeouts and, except on Windows, the certificate authorities that vouch for GitHub.
void Prepare(httplib::Client& client) {
    client.set_connection_timeout(5, 0);
    client.set_read_timeout(10, 0);
#ifndef _WIN32
    const auto authorities = std::ranges::find_if(
        AuthorityFiles, [](const char* file) { return std::filesystem::exists(file); });
    if (authorities != AuthorityFiles.end()) {
        client.set_ca_cert_path(*authorities);
    }
#endif
}

// GitHub's answer to a request of its API, or nothing.
std::optional<nlohmann::json> Ask(const std::string& path) {
    httplib::Client client{GitHub};
    Prepare(client);
    const httplib::Result result = client.Get(path, Headers);
    if (!result || result->status != 200) {
        LOG_INFO(Loader, "GRRport: no answer from GitHub to {}: {}", path,
                 result ? std::to_string(result->status) : httplib::to_string(result.error()));
        return std::nullopt;
    }
    nlohmann::json answer = nlohmann::json::parse(result->body, nullptr, false);
    return answer.is_object() ? std::optional{std::move(answer)} : std::nullopt;
}

// The text of a field; empty for a field that is missing or holds none.
std::string Text(const nlohmann::json& object, const char* field) {
    const auto found = object.find(field);
    return found != object.end() && found->is_string() ? found->get<std::string>() : std::string{};
}

std::filesystem::path Beside(const std::filesystem::path& file, std::string_view ending) {
    std::filesystem::path beside = file;
    beside += ending;
    return beside;
}

std::optional<Release> FindRelease() {
    const std::string_view build{Common::g_scm_rev};
    if (build.empty()) {
        return std::nullopt;
    }
#ifdef _WIN32
    // An update leaves the files it replaced that were in use: the executable and its libraries.
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator{
             Common::FS::GetExecutableFile().parent_path(), error}) {
        if (entry.path().native().ends_with(L".grrport-old")) {
            std::filesystem::remove(entry.path(), error);
        }
    }
#elif defined(__APPLE__)
    // An update is an app bundle, which can replace only another.
    if (Common::FS::GetAppBundle().empty()) {
        return std::nullopt;
    }
#else
    // An update is an AppImage, which can replace only another.
    if (std::getenv("APPIMAGE") == nullptr) {
        return std::nullopt;
    }
#endif
    // RecompLauncher updates the games it starts itself, and keeps account of their files.
    if (std::getenv("RECOMPLAUNCHER") != nullptr) {
        return std::nullopt;
    }
    // GitHub's latest release is the newest that is neither a pre-release nor a draft.
    const std::optional<nlohmann::json> latest = Ask(std::string{Repository} + "/releases/latest");
    if (!latest) {
        return std::nullopt;
    }
    Release release{Text(*latest, "name"), Text(*latest, "body"), {}};
    const auto assets = latest->find("assets");
    if (assets != latest->end()) {
        for (const nlohmann::json& asset : *assets) {
            const std::string name = Text(asset, "name");
            if (!name.ends_with(ZipEnding)) {
                continue;
            }
            // The workflow names a zip after its build's commit: this build's zip is this build.
            if (name.find(build.substr(0, 8)) != std::string::npos) {
                return std::nullopt;
            }
            release.zip = Text(asset, "browser_download_url");
        }
    }
    if (release.zip.empty()) {
        return std::nullopt;
    }
    // The release is ahead when its tag's commit descends from this build's.
    const std::string tag = Text(*latest, "tag_name");
    const std::optional<nlohmann::json> compared =
        Ask(std::string{Repository} + "/compare/" + std::string{build} + "..." + tag);
    if (!compared || Text(*compared, "status") != "ahead") {
        return std::nullopt;
    }
    LOG_INFO(Loader, "GRRport: release {} is ahead of this build", tag);
    return release;
}

size_t Write(void* file, mz_uint64, const void* bytes, size_t size) {
    static_cast<std::ofstream*>(file)->write(static_cast<const char*>(bytes),
                                             static_cast<std::streamsize>(size));
    return size;
}

// Gives a written file its place. Windows lets a file in use take another name, not other contents.
bool Place(const std::filesystem::path& fresh, const std::filesystem::path& target) {
    const std::filesystem::path replaced = Beside(target, ReplacedEnding);
    std::error_code error;
    std::error_code ignored;
    std::filesystem::rename(target, replaced, ignored);
    std::filesystem::rename(fresh, target, error);
    if (error) {
        std::filesystem::rename(replaced, target, ignored);
        return false;
    }
    std::filesystem::remove_all(replaced, ignored);
    return true;
}

#ifdef __APPLE__
// Unpacks the zip's app beside this one, then puts it in this one's place. The app that runs keeps
// its replaced files until it ends.
bool Extract(const std::string& zip) {
    mz_zip_archive archive{};
    if (!mz_zip_reader_init_mem(&archive, zip.data(), zip.size(), 0)) {
        return false;
    }
    const std::filesystem::path app = Common::FS::GetAppBundle();
    const std::filesystem::path fresh = Beside(app, ".new");
    std::error_code error;
    // An update that was cut short leaves these.
    std::filesystem::remove_all(fresh, error);
    std::filesystem::remove_all(Beside(app, ReplacedEnding), error);
    bool written = true;
    for (mz_uint i = 0; written && i < mz_zip_reader_get_num_files(&archive); ++i) {
        mz_zip_archive_file_stat entry;
        if (!mz_zip_reader_file_stat(&archive, i, &entry) || entry.m_is_directory) {
            continue;
        }
        const std::string_view name{entry.m_filename};
        const size_t bundle = name.find(BundleEnding);
        if (bundle == std::string_view::npos) {
            continue;
        }
        // No file may leave the app.
        if (name.find("..") != std::string_view::npos) {
            written = false;
            break;
        }
        const std::filesystem::path target = fresh / name.substr(bundle + BundleEnding.size());
        std::filesystem::create_directories(target.parent_path(), error);
        // The upper half of the attributes is the file's mode. A link's contents are its target.
        const mode_t mode = entry.m_external_attr >> 16;
        if (S_ISLNK(mode)) {
            std::string link(entry.m_uncomp_size, '\0');
            written = mz_zip_reader_extract_to_mem(&archive, i, link.data(), link.size(), 0);
            std::filesystem::create_symlink(link, target, error);
        } else {
            std::ofstream file{target, std::ios::binary};
            written = mz_zip_reader_extract_to_callback(&archive, i, Write, &file, 0) &&
                      !file.flush().fail();
            std::filesystem::permissions(target, std::filesystem::perms{mode & 0777u}, error);
        }
        written = written && !error;
    }
    mz_zip_reader_end(&archive);
    const bool placed = written && Place(fresh, app);
    std::filesystem::remove_all(fresh, error);
    return placed;
}
#else
// Writes the zip's files beside their places, then puts them there, the new executable last.
bool Extract(const std::string& zip) {
    mz_zip_archive archive{};
    if (!mz_zip_reader_init_mem(&archive, zip.data(), zip.size(), 0)) {
        return false;
    }
    const std::filesystem::path executable = Common::FS::GetExecutableFile();
    const std::filesystem::path& user = Common::FS::GetUserPath(Common::FS::PathType::UserDir);
    const auto fresh = [](const std::filesystem::path& target) { return Beside(target, ".new"); };
    std::error_code error;
    std::vector<std::filesystem::path> targets;
    bool written = true;
    bool has_executable = false;
    for (mz_uint i = 0; written && i < mz_zip_reader_get_num_files(&archive); ++i) {
        mz_zip_archive_file_stat entry;
        if (!mz_zip_reader_file_stat(&archive, i, &entry) || entry.m_is_directory) {
            continue;
        }
        const std::string_view name{entry.m_filename};
        // No file may leave the two folders.
        if (name.starts_with('/') || name.find("..") != std::string_view::npos ||
            name.find_first_of(":\\") != std::string_view::npos) {
            written = false;
            break;
        }
        const auto path = [](std::string_view text) {
            return std::filesystem::path{std::u8string{text.begin(), text.end()}};
        };
        std::filesystem::path target;
        if (name.ends_with(ExecutableEnding) && name.find('/') == std::string_view::npos) {
            target = executable;
            has_executable = true;
        } else if (name.starts_with(UserFolder)) {
            target = targets.emplace_back(user / path(name.substr(UserFolder.size())));
        } else {
            target = targets.emplace_back(executable.parent_path() / path(name));
        }
        std::filesystem::create_directories(target.parent_path(), error);
        std::ofstream file{fresh(target), std::ios::binary};
        written =
            mz_zip_reader_extract_to_callback(&archive, i, Write, &file, 0) && !file.flush().fail();
    }
    mz_zip_reader_end(&archive);
    using std::filesystem::perms;
    std::filesystem::permissions(fresh(executable),
                                 perms::owner_all | perms::group_read | perms::group_exec |
                                     perms::others_read | perms::others_exec,
                                 error);
    targets.push_back(executable);
    const bool placed =
        written && has_executable && std::ranges::all_of(targets, [&](const auto& target) {
            return Place(fresh(target), target);
        });
    for (const std::filesystem::path& target : targets) {
        std::filesystem::remove(fresh(target), error);
    }
    return placed;
}
#endif

bool InstallNow(const Release& release, Download& download) {
    // The zip's address is https://, the host and the path.
    const size_t path = release.zip.find('/', release.zip.find("//") + 2);
    httplib::Client client{release.zip.substr(0, path)};
    Prepare(client);
    // GitHub sends the download on to the server that holds the file.
    client.set_follow_location(true);
    std::string zip;
    const httplib::Result result = client.Get(
        release.zip.substr(path), Headers,
        [&zip](const char* bytes, size_t size) {
            if (size > LargestZip - zip.size()) {
                return false;
            }
            zip.append(bytes, size);
            return true;
        },
        [&download](size_t received, size_t size) {
            download.received = received;
            download.size = size;
            return !download.stopped;
        });
    if (!result || result->status != 200) {
        LOG_ERROR(Loader, "GRRport: the update's download ended: {}",
                  result ? std::to_string(result->status) : httplib::to_string(result.error()));
        return false;
    }
    if (download.stopped || !Extract(zip)) {
        LOG_ERROR(Loader, "GRRport: the update's files are not in place");
        return false;
    }
    return true;
}

// Runs work on a thread of its own. The future does not wait for it when it goes.
template <typename Work>
auto OnThread(Work work) {
    std::packaged_task<std::invoke_result_t<Work>()> task{std::move(work)};
    auto answer = task.get_future();
    std::thread{std::move(task)}.detach();
    return answer;
}

} // namespace

std::future<std::optional<Release>> Check() {
    return OnThread(FindRelease);
}

std::future<bool> Install(Release release, std::shared_ptr<Download> download) {
    return OnThread([release = std::move(release), download = std::move(download)] {
        return InstallNow(release, *download);
    });
}

} // namespace GrrPort::Launcher::Updater
