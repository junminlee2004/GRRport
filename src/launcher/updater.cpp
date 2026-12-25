// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <string_view>
#include <thread>
#include <utility>
#include <httplib.h>
#include <nlohmann/json.hpp>

#include "common/scm_rev.h"
#include "launcher/updater.h"

namespace GrrPort::Launcher::Updater {

namespace {

constexpr const char* GitHub = "https://api.github.com";
constexpr std::string_view Repository = "/repos/junminlee2004/GRRport";
constexpr std::string_view Pages = "https://github.com/junminlee2004/GRRport/";

// GitHub's answer to a request of its API, or nothing.
std::optional<nlohmann::json> Ask(const std::string& path) {
    httplib::Client client{GitHub};
    client.set_connection_timeout(5, 0);
    client.set_read_timeout(10, 0);
    // GitHub answers no request without a User-Agent.
    const httplib::Result result = client.Get(path, {{"User-Agent", "GRRport"}});
    if (!result || result->status != 200) {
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

std::optional<Release> FindRelease() {
    const std::string_view build{Common::g_scm_rev};
    if (build.empty()) {
        return std::nullopt;
    }
    // GitHub's latest release is the newest that is neither a pre-release nor a draft.
    const std::optional<nlohmann::json> latest = Ask(std::string{Repository} + "/releases/latest");
    if (!latest) {
        return std::nullopt;
    }
    Release release{Text(*latest, "name"), Text(*latest, "body"), Text(*latest, "html_url")};
    if (!release.page.starts_with(Pages)) {
        return std::nullopt;
    }
    // The release is ahead when its tag's commit descends from this build's.
    const std::optional<nlohmann::json> compared =
        Ask(std::string{Repository} + "/compare/" + std::string{build} + "..." +
            Text(*latest, "tag_name"));
    if (!compared || Text(*compared, "status") != "ahead") {
        return std::nullopt;
    }
    return release;
}

} // namespace

std::future<std::optional<Release>> Check() {
    // The future does not wait for the thread when it goes.
    std::packaged_task<std::optional<Release>()> task{FindRelease};
    auto answer = task.get_future();
    std::thread{std::move(task)}.detach();
    return answer;
}

} // namespace GrrPort::Launcher::Updater
