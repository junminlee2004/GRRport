// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <fstream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <fmt/format.h>
#include <nlohmann/json.hpp>
#include <zlib.h>
#include "common/elf_info.h"
#include "common/logging/log.h"
#include "common/path_util.h"
#include "core/emulator_settings.h"
#include "core/libraries/error_codes.h"
#include "core/libraries/kernel/kernel.h"
#include "core/libraries/kernel/orbis_error.h"
#include "core/libraries/kernel/process.h"
#include "core/libraries/libs.h"
#include "core/libraries/network/http.h"
#include "http_error.h"

#if __has_include(<httplib.h>)
#include <httplib.h>
#include "shadnet/proxy_client.h"
#define ORBIS_HTTP_WITH_HTTPLIB 1
#endif

namespace Libraries::Http {

enum class HttpRequestState {
    Created,
    Sending,
    Sent,
    Aborted,
};

struct HttpSettings {
    u32 connect_timeout_us = 0;
    u32 send_timeout_us = 0;
    u32 recv_timeout_us = 0;
    u32 resolve_timeout_us = 0;  // DNS resolution timeout (sceHttpSetResolveTimeOut)
    s32 resolve_retry = 0;       // DNS retry count (sceHttpSetResolveRetry)
    u64 recv_block_size = 0;     // Hint to streaming receiver; 0 = default
    u64 response_header_max = 0; // Max response-header bytes accepted; 0 = default
    bool auto_redirect = true;
    bool inflate_gzip = true;                     // Auto-decompress response body if gzipped
    bool accept_encoding_gzip = false;            // Send "Accept-Encoding: gzip" request header.
    bool cache_redirected_connection = true;      // sceHttpCacheRedirectedConnectionEnabled.
    u32 ssl_flags = ORBIS_HTTPS_FLAG_SDK_DEFAULT; // SSL flag mask. Bitmask of OrbisHttpsFlags.
    bool nonblock = false; // false = blocking (default), true = nonblock (EAGAIN)
    // (0 = no proxy, 1 = manual host:port, 2 = automatic/PAC).
    std::string proxy_host;
    u16 proxy_port = 0;
    int proxy_http_conf = 0;
    int proxy_wlan_conf = 0;
};

struct Epoll {
    int ctx_id = 0;
    std::deque<OrbisHttpNBEvent> events;
    std::condition_variable cv;
    bool destroyed = false;
    bool abort_requested = false;
};

struct HttpTemplate {
    int ctx_id = 0; // Owning libhttp context
    std::string user_agent;
    int http_version;
    int auto_proxy_conf;
    HttpSettings settings;
    int epoll_id = 0;
    void* epoll_user_arg = nullptr;
    std::vector<std::pair<std::string, std::string>> headers;
};

struct HttpConnection {
    int tmpl_id;             // Owning template (looked up to inherit user_agent etc.)
    std::string url;         // Reconstructed "scheme://host:port" or the raw URL the
                             // game gave us via sceHttpCreateConnectionWithURL.
    std::string scheme;      // "http" or "https".
    std::string hostname;    // Host portion only. Used for the Host: request header.
    u16 port = 0;            // Numeric port. 80 / 443 if scheme-default.
    bool keep_alive = false; // Game-controlled keep-alive intent.
    bool is_secure = false;  // True if scheme == "https".
    HttpSettings settings;
    int epoll_id = 0;
    void* epoll_user_arg = nullptr;
    std::vector<std::pair<std::string, std::string>> headers;
};

// redirect target
struct ResolvedRedirect {
    std::string scheme;
    std::string host;
    u16 port;
    std::string path;
};

struct HttpResponse {
    int status_code = 0;
    u64 content_length = 0;
    int content_length_result = ORBIS_HTTP_ERROR_NO_CONTENT_LENGTH;
    std::vector<u8> body;
    u64 read_cursor = 0;
    std::string all_headers_blob; // Pre-formatted "Name: Value\r\n..." string.
};

struct HttpRequest {
    int conn_id = 0;
    int method = 0;
    std::string method_str;
    std::string url;
    u64 content_length = 0;
    HttpRequestState state = HttpRequestState::Created;
    bool deleted = false;
    s32 last_errno = 0; // populated by SendRequest, read by GetLastErrno
    HttpSettings settings;
    HttpResponse res;
    std::condition_variable cv; // waiters in blocking getters block on this
                                // notified when state leaves Sending.
    int epoll_id = 0;
    void* epoll_user_arg = nullptr;
    std::vector<std::pair<std::string, std::string>> headers;
};

struct HttpState {
    std::mutex m_mutex;
    bool inited = false;
    int next_ctx_id = 0;
    int next_obj_id = 0;
    bool default_accept_encoding_gzip = false;
    std::unordered_set<int> active_contexts;
    // Contexts where sceHttpsLoadCert was called. We can't actually parse the
    // PS4 cert blobs, but we use this as a signal that
    // the game expects custom CA validation. Connections under these contexts
    // bypass cpp-httplib's default verification so endpoints aren't blocked
    std::unordered_set<int> contexts_with_loaded_certs;
    std::unordered_map<int, HttpTemplate> templates;
    std::unordered_map<int, HttpConnection> connections;
    std::unordered_map<int, std::shared_ptr<HttpRequest>> requests;
    std::unordered_map<int, std::shared_ptr<Epoll>> epolls;
    // 301-redirect cache
    std::unordered_map<int, std::unordered_map<std::string, ResolvedRedirect>> redirect_cache_301;
    std::atomic<bool> shutting_down{false};
};

static HttpState g_state;

//***********************************
// Helper functions
//***********************************

static bool HeaderNameMatches(std::string_view a, std::string_view b);
static std::string_view TrimHeaderValue(std::string_view value);
static bool IsCredentialHeader(std::string_view name);
static std::string HttpStatusLabel(int sc);

// JSON shape: flat object mapping endpoint -> replacement URL. Example:
//   {
//     "api.something.dev":                    "http://localhost:8080",
//     "discovery.something.com:5300":         "http://localhost:8080",
//     "https://api.example.com:443":          "http://localhost:8081",
//     "*":                                    "http://localhost:8080"
//   }
//
// Keys are tried in order of specificity, most-specific first:
//   1. "scheme://host:port" - matches that exact endpoint
//   2. "host:port"          - matches host+port on any scheme
//   3. "host"               - matches host on any scheme/port (most common)
//   4. "*"                  - catch-all fallback
//
// Replacement value is a URL with scheme + host + optional port. When port is
// omitted the default for the scheme is used (80 for http, 443 for https).
// When scheme is omitted the connection's original scheme is preserved.
struct HostOverrideTarget {
    std::string scheme; // "http", "https", or "" to mean "preserve original"
    std::string host;
    u16 port = 0; // 0 means "preserve original (or default-for-scheme if scheme changed)"
};

// Parse a JSON string into a hostname to target map
std::unordered_map<std::string, HostOverrideTarget> ParseHostOverridesJson(
    const std::string& json_text);

bool ApplyHostOverride(std::string& scheme, std::string& host, u16& port, bool& is_secure);

// Populate a response object with the shape a transport-level failure produces:
// no status line, no headers, no body. Used by the no-internet path.
static void SynthesizeTransportFailureResponse(HttpResponse& res) {
    res.status_code = 0;
    res.content_length = 0;
    res.content_length_result = ORBIS_HTTP_ERROR_NO_CONTENT_LENGTH;
    res.body.clear();
    res.read_cursor = 0;
    res.all_headers_blob.clear();
}

// Parse a single replacement value into a HostOverrideTarget. Accepts forms:
//   "host"                   preserve scheme, preserve port
//   "host:port"              preserve scheme, set port
//   "http://host"            set scheme to http, port defaults to 80
//   "https://host"           set scheme to https, port defaults to 443
//   "http://host:port"       set scheme + port explicitly
//   "https://host:port"      set scheme + port explicitly
// Bad ports fall back to port=0
static HostOverrideTarget ParseHostOverrideTarget(std::string_view value) {
    HostOverrideTarget out;

    // Pull off scheme prefix if present.
    if (const auto scheme_end = value.find("://"); scheme_end != std::string_view::npos) {
        std::string scheme(value.substr(0, scheme_end));
        std::transform(scheme.begin(), scheme.end(), scheme.begin(),
                       [](unsigned char c) { return std::tolower(c); });
        if (scheme == "http" || scheme == "https") {
            out.scheme = std::move(scheme);
        }
        // Unknown scheme,leave out.scheme empty
        value = value.substr(scheme_end + 3);
    }

    // Now value is "host" or "host:port".
    if (const auto colon = value.find(':'); colon != std::string_view::npos) {
        out.host.assign(value.substr(0, colon));
        try {
            const unsigned long p = std::stoul(std::string(value.substr(colon + 1)));
            if (p > 0 && p <= 65535) {
                out.port = static_cast<u16>(p);
            }
        } catch (...) {
            // ignore - port stays 0
        }
    } else {
        out.host.assign(value);
    }
    return out;
}

std::unordered_map<std::string, HostOverrideTarget> ParseHostOverridesJson(
    const std::string& json_text) {
    std::unordered_map<std::string, HostOverrideTarget> out;
    if (json_text.empty()) {
        return out;
    }
    nlohmann::json root;
    try {
        root = nlohmann::json::parse(json_text);
    } catch (const std::exception& e) {
        LOG_ERROR(Lib_Http, "host overrides JSON parse failed: {}", e.what());
        return out;
    }
    if (!root.is_object()) {
        LOG_ERROR(Lib_Http, "host overrides JSON root must be an object");
        return out;
    }
    for (auto it = root.begin(); it != root.end(); ++it) {
        if (!it.key().empty() && it.key().front() == '_') {
            continue;
        }
        if (!it.value().is_string()) {
            LOG_ERROR(Lib_Http, "host overrides JSON: value for '{}' is not a string; skipped",
                      it.key());
            continue;
        }
        const std::string value = it.value().get<std::string>();
        if (value.empty()) {
            LOG_ERROR(Lib_Http, "host overrides JSON: value for '{}' is empty; skipped", it.key());
            continue;
        }
        out.emplace(it.key(), ParseHostOverrideTarget(value));
    }
    return out;
}

struct HostOverrideState {
    bool loaded = false;
    std::unordered_map<std::string, HostOverrideTarget> entries;
};

static HostOverrideState LoadHostOverrideState() {
    HostOverrideState s;
    s.loaded = true;
    std::filesystem::path path;
    if (const char* path_env = std::getenv("GRRPORT_HTTP_HOST_OVERRIDES_JSON");
        path_env && path_env[0]) {
        // Explicit override path - useful for dev / testing.
        path = path_env;
    } else {
        path = Common::FS::GetUserPath(Common::FS::PathType::UserDir) / "host_overrides.json";
    }
    std::ifstream f(path);
    if (!f.is_open()) {
        return s;
    }
    std::stringstream buf;
    buf << f.rdbuf();
    s.entries = ParseHostOverridesJson(buf.str());
    LOG_INFO(Lib_Http, "loaded {} host override entries from {}", s.entries.size(), path.string());
    return s;
}

static const HostOverrideState& GetHostOverrideState() {
    static const HostOverrideState s = LoadHostOverrideState();
    return s;
}

bool ApplyHostOverride(std::string& scheme, std::string& host, u16& port, bool& is_secure) {
    const auto& state = GetHostOverrideState();
    if (state.entries.empty()) {
        return false;
    }
    // Look up most-specific match first. Keys can be:
    //   "scheme://host:port"  - matches that exact endpoint
    //   "host:port"           - matches host+port on any scheme
    //   "host"                - matches host on any scheme/port
    //   "*"                   - catch-all fallback
    const std::string full_key = scheme + "://" + host + ":" + std::to_string(port);
    const std::string host_port_key = host + ":" + std::to_string(port);

    auto it = state.entries.find(full_key);
    if (it == state.entries.end()) {
        it = state.entries.find(host_port_key);
    }
    if (it == state.entries.end()) {
        it = state.entries.find(host);
    }
    if (it == state.entries.end()) {
        it = state.entries.find("*");
    }
    if (it == state.entries.end()) {
        return false;
    }

    const std::string orig_scheme = scheme;
    const std::string orig_host = host;
    const u16 orig_port = port;
    const HostOverrideTarget& target = it->second;

    host = target.host;

    // Scheme handling: explicit scheme in JSON wins; otherwise preserve.
    if (!target.scheme.empty()) {
        scheme = target.scheme;
        is_secure = (target.scheme == "https");
    }

    if (target.port != 0) {
        port = target.port;
    } else if (!target.scheme.empty() && target.scheme != orig_scheme) {
        if (orig_scheme == "https" && port == 443) {
            port = 80;
        } else if (orig_scheme == "http" && port == 80) {
            port = 443;
        }
    }

    LOG_INFO(Lib_Http, "host override active: {}://{}:{} -> {}://{}:{} (matched key '{}')",
             orig_scheme, orig_host, orig_port, scheme, host, port, it->first);
    return true;
}

struct SendRequestPlan {
    std::string scheme;
    std::string host;
    u16 port = 0;
    std::string path; // Path + query, e.g. "/utility/time" or "/?x=1"
    s32 method = 0;
    std::string method_str; // Only used when method == ORBIS_HTTP_METHOD_CUSTOM
    std::string content_type;
    std::vector<u8> body;
    std::vector<std::pair<std::string, std::string>> headers; // Merged tmpl + conn + req
    HttpSettings settings;
    // True if the request's owning ctx had sceHttpsLoadCert called. In that
    // case we bypass TLS verification because we can't load the game's CAs.
    bool ctx_has_loaded_certs = false;
    int ctx_id = 0;
};

// Extract the path-and-query portion from a full URL
static std::string ExtractPathFromUrl(const std::string& url) {
    auto scheme_end = url.find("://");
    if (scheme_end == std::string::npos) {
        return "/";
    }
    auto authority_start = scheme_end + 3;
    auto path_start = url.find('/', authority_start);
    if (path_start == std::string::npos) {
        return "/";
    }
    return url.substr(path_start);
}

// Map common HTTP method codes to their name. Used for logging only.
static const char* HttpMethodName(s32 method) {
    switch (method) {
    case ORBIS_HTTP_METHOD_GET:
        return "GET";
    case ORBIS_HTTP_METHOD_POST:
        return "POST";
    case ORBIS_HTTP_METHOD_HEAD:
        return "HEAD";
    case ORBIS_HTTP_METHOD_OPTIONS:
        return "OPTIONS";
    case ORBIS_HTTP_METHOD_PUT:
        return "PUT";
    case ORBIS_HTTP_METHOD_DELETE:
        return "DELETE";
    case ORBIS_HTTP_METHOD_TRACE:
        return "TRACE";
    case ORBIS_HTTP_METHOD_CONNECT:
        return "CONNECT";
    case ORBIS_HTTP_METHOD_CUSTOM:
        return "CUSTOM";
    default:
        return "?";
    }
}

// Dump every effective setting and the merged header list when a request is
// about to be sent.
static void LogSendRequestSettings(const HttpRequest& req, int reqId, u64 body_size) {
    const HttpSettings& s = req.settings;
    LOG_INFO(Lib_Http, "--- SendRequest dump reqId={} ---", reqId);
    const char* method_name = "(unset)";
    if (!req.method_str.empty()) {
        method_name = req.method_str.c_str();
    } else {
        switch (req.method) {
        case ORBIS_HTTP_METHOD_GET:
            method_name = "GET";
            break;
        case ORBIS_HTTP_METHOD_POST:
            method_name = "POST";
            break;
        case ORBIS_HTTP_METHOD_HEAD:
            method_name = "HEAD";
            break;
        case ORBIS_HTTP_METHOD_OPTIONS:
            method_name = "OPTIONS";
            break;
        case ORBIS_HTTP_METHOD_PUT:
            method_name = "PUT";
            break;
        case ORBIS_HTTP_METHOD_DELETE:
            method_name = "DELETE";
            break;
        case ORBIS_HTTP_METHOD_TRACE:
            method_name = "TRACE";
            break;
        case ORBIS_HTTP_METHOD_CONNECT:
            method_name = "CONNECT";
            break;
        case ORBIS_HTTP_METHOD_CUSTOM:
            method_name = "CUSTOM";
            break;
        default:
            break;
        }
    }
    LOG_INFO(Lib_Http, "  method={} url={} body_size={}", method_name,
             req.url.empty() ? "(unset)" : req.url.c_str(), body_size);

    // Resolve the owning connection + template (for full URL context and
    // header inheritance dump).
    const HttpConnection* conn = nullptr;
    const HttpTemplate* tmpl = nullptr;
    if (auto it = g_state.connections.find(req.conn_id); it != g_state.connections.end()) {
        conn = &it->second;
        if (auto tit = g_state.templates.find(conn->tmpl_id); tit != g_state.templates.end()) {
            tmpl = &tit->second;
        }
    }
    if (conn) {
        LOG_INFO(Lib_Http, "  connection: {}://{}:{} keep_alive={} secure={}", conn->scheme,
                 conn->hostname, conn->port, conn->keep_alive, conn->is_secure);
    }
    if (tmpl) {
        LOG_INFO(Lib_Http, "  template: ua=\"{}\" http_ver={} auto_proxy_conf={}", tmpl->user_agent,
                 tmpl->http_version, tmpl->auto_proxy_conf);
    }

    // Timeouts and basic flags
    LOG_INFO(Lib_Http, "  timeouts: connect={}us send={}us recv={}us resolve={}us resolve_retry={}",
             s.connect_timeout_us, s.send_timeout_us, s.recv_timeout_us, s.resolve_timeout_us,
             s.resolve_retry);
    LOG_INFO(Lib_Http,
             "  flags: auto_redirect={} inflate_gzip={} accept_encoding_gzip={} nonblock={}",
             s.auto_redirect, s.inflate_gzip, s.accept_encoding_gzip, s.nonblock);
    LOG_INFO(Lib_Http, "  buffers: recv_block_size={} response_header_max={}", s.recv_block_size,
             s.response_header_max);
    LOG_INFO(Lib_Http, "  ssl_flags={:#x}", s.ssl_flags);
    if (!s.proxy_host.empty() || s.proxy_http_conf != 0 || s.proxy_wlan_conf != 0) {
        LOG_INFO(Lib_Http, "  proxy: {}:{} http_conf={} wlan_conf={}",
                 s.proxy_host.empty() ? "(empty)" : s.proxy_host.c_str(), s.proxy_port,
                 s.proxy_http_conf, s.proxy_wlan_conf);
    }
    if (req.epoll_id != 0) {
        LOG_INFO(Lib_Http, "  epoll: bound to epoll_id={} user_arg={}", req.epoll_id,
                 req.epoll_user_arg);
    }

    // Merged header view: dump tmpl + conn + req lists
    auto dump_headers = [&](const char* origin,
                            const std::vector<std::pair<std::string, std::string>>& h) {
        if (h.empty()) {
            return;
        }
        for (const auto& [name, value] : h) {
            if (IsCredentialHeader(name)) {
                continue;
            }
            LOG_INFO(Lib_Http, "  header[{}] {}: {}", origin, name, value);
        }
    };
    if (tmpl) {
        dump_headers("template", tmpl->headers);
    }
    if (conn) {
        dump_headers("connection", conn->headers);
    }
    dump_headers("request", req.headers);
    LOG_INFO(Lib_Http, "--- end dump reqId={} ---", reqId);
}

#ifdef CPPHTTPLIB_OPENSSL_SUPPORT
#define ORBIS_HTTP_HAS_HTTPS 1
#else
#define ORBIS_HTTP_HAS_HTTPS 0
#endif

#ifdef ORBIS_HTTP_WITH_HTTPLIB
static s32 TranslateHttplibError(httplib::Error err) {
    using E = httplib::Error;
    switch (err) {
    case E::Success:
        return ORBIS_OK;
    // TCP couldn't be established (DNS resolved but the host refused / no
    // route / unreachable). Closest firmware code is ResolverEnohost.
    case E::Connection:
        return ORBIS_HTTP_ERROR_RESOLVER_ENOHOST;
    // Timed out at connect time or during the request.
    case E::ConnectionTimeout:
    case E::Timeout:
        return ORBIS_HTTP_ERROR_TIMEOUT;
    // TCP set up but the stream broke mid-flight, or peer closed early.
    case E::Read:
    case E::Write:
    case E::ConnectionClosed:
        return ORBIS_HTTP_ERROR_BROKEN;
    // Anything TLS-related.
    case E::SSLConnection:
    case E::SSLLoadingCerts:
    case E::SSLServerVerification:
    case E::SSLServerHostnameVerification:
        return ORBIS_HTTP_ERROR_SSL;
    // CONNECT-method proxy handshake failed.
    case E::ProxyConnection:
        return ORBIS_HTTP_ERROR_PROXY;
    // User aborted or library cancelled.
    case E::Canceled:
        return ORBIS_HTTP_ERROR_ABORTED;
    // Exceeded our redirect-loop bound
    case E::ExceedRedirectCount:
        return ORBIS_HTTP_ERROR_NETWORK;
    // Internal-bug paths that exist across all cpp-httplib versions.
    case E::Unknown:
    case E::BindIPAddress:
    case E::UnsupportedMultipartBoundaryChars:
    case E::Compression:
        return ORBIS_HTTP_ERROR_UNKNOWN;
    default:
        return ORBIS_HTTP_ERROR_UNKNOWN;
    }
}
#endif // ORBIS_HTTP_WITH_HTTPLIB

constexpr int MaxRedirects = 5;

// Key for HttpState::redirect_cache_301, identifying a requested URL (not a redirect target).
static std::string Make301CacheKey(const std::string& scheme, const std::string& host, u16 port,
                                   const std::string& path) {
    return scheme + "://" + host + ":" + std::to_string(port) + path;
}

bool IsFollowableRedirect(int status, s32 method) {
    const bool status_in_set = (status >= 300 && status <= 303) || (status == 307);
    if (!status_in_set) {
        return false;
    }
    if (method == ORBIS_HTTP_METHOD_POST && status != 303) {
        return false;
    }
    return true;
}

// 303 changes the new method to GET unless original was HEAD
// Every other followable status preserves the original method.
s32 MethodAfterRedirect(int status, s32 original_method) {
    if (status == 303 && original_method != ORBIS_HTTP_METHOD_HEAD) {
        return ORBIS_HTTP_METHOD_GET;
    }
    return original_method;
}

// Resolve a Location value relative to the current request's authority.
// Handles absolute URLs and absolute-path-relative forms
std::optional<ResolvedRedirect> ResolveRedirectLocation(const std::string& current_scheme,
                                                        const std::string& current_host,
                                                        u16 current_port,
                                                        std::string_view location) {
    if (location.empty()) {
        return std::nullopt;
    }
    if (const auto scheme_end = location.find("://"); scheme_end != std::string_view::npos) {
        ResolvedRedirect out;
        out.scheme.assign(location.substr(0, scheme_end));
        std::transform(out.scheme.begin(), out.scheme.end(), out.scheme.begin(),
                       [](unsigned char c) { return std::tolower(c); });
        if (out.scheme != "http" && out.scheme != "https") {
            return std::nullopt;
        }
        const auto authority_start = scheme_end + 3;
        if (authority_start >= location.size()) {
            return std::nullopt;
        }
        const auto path_start = location.find('/', authority_start);
        const std::string_view authority =
            (path_start == std::string_view::npos)
                ? location.substr(authority_start)
                : location.substr(authority_start, path_start - authority_start);
        if (authority.empty()) {
            return std::nullopt;
        }
        if (const auto colon = authority.find(':'); colon != std::string_view::npos) {
            out.host.assign(authority.substr(0, colon));
            try {
                const unsigned long p = std::stoul(std::string(authority.substr(colon + 1)));
                if (p == 0 || p > 65535) {
                    return std::nullopt;
                }
                out.port = static_cast<u16>(p);
            } catch (...) {
                return std::nullopt;
            }
        } else {
            out.host.assign(authority);
            out.port = (out.scheme == "https") ? 443 : 80;
        }
        out.path =
            (path_start == std::string_view::npos) ? "/" : std::string(location.substr(path_start));
        return out;
    }
    if (location[0] == '/') {
        ResolvedRedirect out;
        out.scheme = current_scheme;
        out.host = current_host;
        out.port = current_port;
        out.path.assign(location);
        return out;
    }
    return std::nullopt;
}

// Inflate a strictly GZIP-formatted body (header + deflate stream + trailer).
static std::optional<std::vector<u8>> InflateGzipBody(const std::string& compressed) {
    if (compressed.empty()) {
        return std::vector<u8>{};
    }
    z_stream strm{};
    if (inflateInit2(&strm, 15 + 16) != Z_OK) {
        return std::nullopt;
    }
    strm.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(compressed.data()));
    strm.avail_in = static_cast<uInt>(compressed.size());

    std::vector<u8> out;
    out.resize(std::max<size_t>(compressed.size() * 3, 4096));
    size_t produced = 0;
    int ret = Z_OK;
    while (true) {
        if (produced == out.size()) {
            out.resize(out.size() * 2);
        }
        strm.next_out = reinterpret_cast<Bytef*>(out.data() + produced);
        strm.avail_out = static_cast<uInt>(out.size() - produced);
        const uInt avail_out_before = strm.avail_out;
        ret = inflate(&strm, Z_NO_FLUSH);
        produced += (avail_out_before - strm.avail_out);
        if (ret == Z_STREAM_END) {
            break;
        }
        if (ret != Z_OK) {
            inflateEnd(&strm);
            return std::nullopt;
        }
        if (strm.avail_in == 0 && strm.avail_out > 0) {
            inflateEnd(&strm);
            return std::nullopt;
        }
    }
    inflateEnd(&strm);
    out.resize(produced);
    return out;
}

static s32 RunRealHttpRequest(const SendRequestPlan& plan_in, HttpResponse& out_res,
                              u32& out_event_bits) {
    out_event_bits = 0;
#ifndef ORBIS_HTTP_WITH_HTTPLIB
    // Test or no-httplib build: behave like a transport failure.
    SynthesizeTransportFailureResponse(out_res);
    LOG_INFO(Lib_Http,
             "real I/O path requested but httplib not available; "
             "falling back to transport failure for {}://{}{}",
             plan_in.scheme, plan_in.host, plan_in.path);
    return ORBIS_HTTP_ERROR_RESOLVER_ENODNS;
#else
    // Mutable copy: PS4-faithful redirect loop rewrites scheme/host/port/path/method.
    SendRequestPlan plan = plan_in;

    auto pick_timeout_seconds = [](u32 us, u32 default_s) -> std::chrono::seconds {
        if (us == 0) {
            return std::chrono::seconds(default_s);
        }
        u64 secs = (static_cast<u64>(us) + 999999ull) / 1000000ull;
        if (secs == 0) {
            secs = 1;
        }
        return std::chrono::seconds(secs);
    };

    for (int depth = 0; depth <= MaxRedirects; ++depth) {
        // Replay a cached 301 target.
        if (depth < MaxRedirects && plan.settings.auto_redirect &&
            plan.settings.cache_redirected_connection) {
            std::optional<ResolvedRedirect> cached;
            {
                std::lock_guard<std::mutex> lock(g_state.m_mutex);
                if (auto ctx_it = g_state.redirect_cache_301.find(plan.ctx_id);
                    ctx_it != g_state.redirect_cache_301.end()) {
                    const std::string key =
                        Make301CacheKey(plan.scheme, plan.host, plan.port, plan.path);
                    if (auto it = ctx_it->second.find(key); it != ctx_it->second.end()) {
                        cached = it->second;
                    }
                }
            }
            if (cached) {
                const bool host_changed =
                    (cached->host != plan.host) || (cached->port != plan.port);
                LOG_INFO(Lib_Http, "redirect: depth={} cached 301 {}://{}:{}{} -> {}://{}:{}{}",
                         depth, plan.scheme, plan.host, plan.port, plan.path, cached->scheme,
                         cached->host, cached->port, cached->path);
                plan.scheme = std::move(cached->scheme);
                plan.host = std::move(cached->host);
                plan.port = cached->port;
                plan.path = std::move(cached->path);
                if (host_changed) {
                    std::string host_value = plan.host;
                    const bool default_port = (plan.scheme == "https" && plan.port == 443) ||
                                              (plan.scheme == "http" && plan.port == 80);
                    if (!default_port) {
                        host_value += ":" + std::to_string(plan.port);
                    }
                    for (auto& [k, v] : plan.headers) {
                        if (HeaderNameMatches(k, "Host")) {
                            v = host_value;
                        }
                    }
                }
                continue;
            }
        }

        if (plan.scheme == "https" && !ORBIS_HTTP_HAS_HTTPS) {
            LOG_ERROR(Lib_Http, "HTTPS request but cpp-httplib lacks OpenSSL support");
            SynthesizeTransportFailureResponse(out_res);
            return ORBIS_HTTP_ERROR_SSL;
        }

        std::string base_url = plan.scheme + "://" + plan.host;
        if ((plan.scheme == "https" && plan.port != 443) ||
            (plan.scheme == "http" && plan.port != 80)) {
            base_url += ":" + std::to_string(plan.port);
        }
        // GRRport: a proxy for online play carries plain HTTP only, which is all the game's web
        // requests use, and no request goes around it.
        std::unique_ptr<httplib::ClientImpl> client;
        if (plan.scheme != "https") {
            client = std::make_unique<ShadNet::Proxy::HttpClient>(plan.host, plan.port);
        } else if (!ShadNet::Proxy::On()) {
#ifdef CPPHTTPLIB_OPENSSL_SUPPORT
            client = std::make_unique<httplib::SSLClient>(plan.host, plan.port);
#endif
        }
        if (!client) {
            LOG_ERROR(Lib_Http, "HTTPS request to {} not sent around the proxy", plan.host);
            SynthesizeTransportFailureResponse(out_res);
            return ORBIS_HTTP_ERROR_SSL;
        }
        httplib::ClientImpl& cli = *client;
        cli.set_connection_timeout(pick_timeout_seconds(plan.settings.connect_timeout_us, 30));
        cli.set_read_timeout(pick_timeout_seconds(plan.settings.recv_timeout_us, 120));
        cli.set_write_timeout(pick_timeout_seconds(plan.settings.send_timeout_us, 120));

        // We always handle redirects manually per PS4 rules
        cli.set_follow_location(false);
        cli.set_decompress(false);

        bool game_set_accept_encoding = false;
        for (const auto& [k, v] : plan.headers) {
            if (HeaderNameMatches(k, "Accept-Encoding")) {
                game_set_accept_encoding = true;
                break;
            }
        }

#ifdef CPPHTTPLIB_OPENSSL_SUPPORT
        if (plan.scheme == "https") {
            const bool config_disabled_verify = EmulatorSettings.IsForcedHttpsDisabled();
            const bool game_disabled_verify =
                (plan.settings.ssl_flags & ORBIS_HTTPS_FLAG_SERVER_VERIFY) == 0;
            bool verify_server = !config_disabled_verify && !game_disabled_verify;
            if (verify_server && plan.ctx_has_loaded_certs) {
                verify_server = false;
                LOG_INFO(Lib_Http,
                         "{}://{}: ctx loaded custom CAs (libSceSsl integration absent) -> "
                         "bypassing cert verification",
                         plan.scheme, plan.host);
            }
            cli.enable_server_certificate_verification(verify_server);
            if (config_disabled_verify) {
                LOG_INFO(Lib_Http, "{}://{}: server cert verification disabled by configuration",
                         plan.scheme, plan.host);
            } else if (game_disabled_verify) {
                LOG_INFO(Lib_Http, "{}://{}: server cert verification disabled (ssl_flags={:#x})",
                         plan.scheme, plan.host, plan.settings.ssl_flags);
            }
        }
#endif

        httplib::Headers headers;
        for (const auto& [k, v] : plan.headers) {
            headers.emplace(k, std::string(TrimHeaderValue(v)));
        }
        if (plan.settings.accept_encoding_gzip && !game_set_accept_encoding) {
            headers.emplace("Accept-Encoding", "gzip");
        }

        const char* body_ptr =
            plan.body.empty() ? "" : reinterpret_cast<const char*>(plan.body.data());
        const size_t body_size = plan.body.size();

        auto result = [&]() {
            switch (plan.method) {
            case ORBIS_HTTP_METHOD_GET:
                return cli.Get(plan.path, headers);
            case ORBIS_HTTP_METHOD_POST:
                return cli.Post(plan.path, headers, body_ptr, body_size, plan.content_type);
            case ORBIS_HTTP_METHOD_HEAD:
                return cli.Head(plan.path, headers);
            case ORBIS_HTTP_METHOD_OPTIONS:
                return cli.Options(plan.path, headers);
            case ORBIS_HTTP_METHOD_PUT:
                return cli.Put(plan.path, headers, body_ptr, body_size, plan.content_type);
            case ORBIS_HTTP_METHOD_DELETE:
                return cli.Delete(plan.path, headers, body_ptr, body_size, plan.content_type);
            case ORBIS_HTTP_METHOD_CUSTOM: {
                httplib::Request creq;
                creq.method = plan.method_str.empty() ? "GET" : plan.method_str;
                creq.path = plan.path;
                creq.headers = headers;
                if (body_size > 0) {
                    creq.body.assign(body_ptr, body_size);
                }
                return cli.send(creq);
            }
            default:
                LOG_ERROR(Lib_Http, "Unsupported method {}; using GET", plan.method);
                return cli.Get(plan.path, headers);
            }
        }();

        if (!result) {
            const int err_val = static_cast<int>(result.error());
            LOG_ERROR(Lib_Http, "cpp-httplib failed for {} {}{}: error={} ({})",
                      HttpMethodName(plan.method), base_url, plan.path, err_val,
                      httplib::to_string(static_cast<httplib::Error>(err_val)));
            SynthesizeTransportFailureResponse(out_res);
            return TranslateHttplibError(result.error());
        }

        // Populate response (overwrites any prior-iteration 3xx).
        out_res.status_code = result->status;
        out_res.content_length_result = 0;
        out_res.read_cursor = 0;

        // Inflate only when the response is actually GZIP-encoded and the flag is enabled
        std::string content_encoding;
        for (const auto& [k, v] : result->headers) {
            if (HeaderNameMatches(k, "Content-Encoding")) {
                content_encoding = v;
                break;
            }
        }
        bool inflated = false;
        if (plan.settings.inflate_gzip && HeaderNameMatches(content_encoding, "gzip")) {
            if (auto inflated_body = InflateGzipBody(result->body)) {
                out_res.body = std::move(*inflated_body);
                inflated = true;
            } else {
                LOG_ERROR(Lib_Http,
                          "{}://{}{}: Content-Encoding: gzip but body failed to inflate; "
                          "returning raw bytes",
                          plan.scheme, plan.host, plan.path);
            }
        }
        if (!inflated) {
            out_res.body.assign(result->body.begin(), result->body.end());
        }
        out_res.content_length = out_res.body.size();
        std::string reason;
        {
            const std::string label = HttpStatusLabel(result->status);
            const auto space = label.find(' ');
            reason = (space == std::string::npos) ? label : label.substr(space + 1);
        }
        out_res.all_headers_blob =
            "HTTP/1.1 " + std::to_string(result->status) + " " + reason + "\r\n";
        for (const auto& [k, v] : result->headers) {
            out_res.all_headers_blob += k + ": " + v + "\r\n";
        }
        out_res.all_headers_blob += "\r\n";

        // -- PS4-faithful redirect decision --
        if (!plan.settings.auto_redirect) {
            break;
        }
        if (depth >= MaxRedirects) {
            LOG_INFO(Lib_Http,
                     "redirect depth limit ({}) reached; returning final response status={}",
                     MaxRedirects, out_res.status_code);
            break;
        }
        if (!IsFollowableRedirect(out_res.status_code, plan.method)) {
            break;
        }

        std::string location;
        for (const auto& [k, v] : result->headers) {
            if (HeaderNameMatches(k, "Location")) {
                location = v;
                break;
            }
        }
        if (location.empty()) {
            LOG_INFO(Lib_Http, "{} response without Location header; returning as-is",
                     out_res.status_code);
            break;
        }
        auto resolved = ResolveRedirectLocation(plan.scheme, plan.host, plan.port, location);
        if (!resolved) {
            LOG_INFO(Lib_Http,
                     "{} response Location='{}' unresolvable (relative or malformed); "
                     "returning as-is",
                     out_res.status_code, location);
            break;
        }

        const int prev_status = out_res.status_code;
        const s32 prev_method = plan.method;
        const s32 next_method = MethodAfterRedirect(prev_status, prev_method);
        const bool host_changed = (resolved->host != plan.host) || (resolved->port != plan.port);

        if (prev_status == 301 && plan.settings.cache_redirected_connection) {
            const std::string cache_key =
                Make301CacheKey(plan.scheme, plan.host, plan.port, plan.path);
            ResolvedRedirect cache_value{resolved->scheme, resolved->host, resolved->port,
                                         resolved->path};
            std::lock_guard<std::mutex> lock(g_state.m_mutex);
            g_state.redirect_cache_301[plan.ctx_id][cache_key] = std::move(cache_value);
        }

        plan.scheme = std::move(resolved->scheme);
        plan.host = std::move(resolved->host);
        plan.port = resolved->port;
        plan.path = std::move(resolved->path);
        plan.method = next_method;

        // 303 + non-HEAD downgrades the method to GET; drop the request body
        // and the headers that describe it.
        if (prev_status == 303 && prev_method != ORBIS_HTTP_METHOD_HEAD) {
            plan.body.clear();
            plan.content_type.clear();
            plan.headers.erase(
                std::remove_if(plan.headers.begin(), plan.headers.end(),
                               [](const auto& kv) {
                                   return HeaderNameMatches(kv.first, "Content-Type") ||
                                          HeaderNameMatches(kv.first, "Content-Length");
                               }),
                plan.headers.end());
        }

        // Cross-host: rewrite any game-supplied Host header
        // If the game didn't add one, cpp-httplib auto-generates the correct
        // value from the new base_url on the next iteration.
        if (host_changed) {
            std::string host_value = plan.host;
            const bool default_port = (plan.scheme == "https" && plan.port == 443) ||
                                      (plan.scheme == "http" && plan.port == 80);
            if (!default_port) {
                host_value += ":" + std::to_string(plan.port);
            }
            for (auto& [k, v] : plan.headers) {
                if (HeaderNameMatches(k, "Host")) {
                    v = host_value;
                }
            }
        }

        LOG_INFO(Lib_Http, "redirect: depth={} status={} {} -> {} {}://{}:{}{}", depth, prev_status,
                 HttpMethodName(prev_method), HttpMethodName(next_method), plan.scheme, plan.host,
                 plan.port, plan.path);
    }

    out_event_bits =
        ORBIS_HTTP_NB_EVENT_IN | ORBIS_HTTP_NB_EVENT_OUT | ORBIS_HTTP_NB_EVENT_RESOLVED;
    return 0;
#endif // ORBIS_HTTP_WITH_HTTPLIB
}

static std::string_view TrimHeaderValue(std::string_view value) {
    const auto first = value.find_first_not_of(" \t");
    if (first == std::string_view::npos) {
        return {};
    }
    const auto last = value.find_last_not_of(" \t");
    return value.substr(first, last - first + 1);
}

// Case-insensitive ASCII comparison of two HTTP header names.
static bool HeaderNameMatches(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

static bool IsCredentialHeader(std::string_view name) {
    return HeaderNameMatches(name, "Authorization") ||
           HeaderNameMatches(name, "Proxy-Authorization") || HeaderNameMatches(name, "Cookie");
}

static std::string GetLibhttpSystemVersionString() {
    constexpr u32 sw_hex = CURRENT_FIRMWARE_VERSION;
    const u32 major = ((sw_hex >> 0x18) & 0xf) + ((sw_hex >> 0x1c) * 10);
    const u32 minor = ((sw_hex >> 0x10) & 0xf) + (((sw_hex >> 0x14) & 0xf) * 10);
    return fmt::format("{}.{:02}", major, minor);
}

static std::string BuildLibhttpUserAgent(std::string_view app_user_agent) {
    const std::string libhttp_tag = fmt::format("libhttp/{}", GetLibhttpSystemVersionString());
    if (app_user_agent.empty()) {
        return fmt::format("{} (PlayStation 4)", libhttp_tag);
    }
    return fmt::format("{} {} (PlayStation 4)", app_user_agent, libhttp_tag);
}

// Resolve the headers vector for a template/connection/request id. Returns
// nullptr if id is invalid
static std::vector<std::pair<std::string, std::string>>* ResolveHeaders(int id,
                                                                        const char*& level) {
    if (auto it = g_state.templates.find(id); it != g_state.templates.end()) {
        level = "template";
        return &it->second.headers;
    }
    if (auto it = g_state.connections.find(id); it != g_state.connections.end()) {
        level = "connection";
        return &it->second.headers;
    }
    if (auto it = g_state.requests.find(id); it != g_state.requests.end()) {
        level = "request";
        return &it->second->headers;
    }
    return nullptr;
}

// Map common HTTP status codes to strings for logs.
static std::string HttpStatusLabel(int sc) {
    switch (sc) {
    case 0:
        return "0 (no status)";
    case 200:
        return "200 OK";
    case 204:
        return "204 No Content";
    case 301:
        return "301 Moved Permanently";
    case 302:
        return "302 Found";
    case 304:
        return "304 Not Modified";
    case 400:
        return "400 Bad Request";
    case 401:
        return "401 Unauthorized";
    case 403:
        return "403 Forbidden";
    case 404:
        return "404 Not Found";
    case 500:
        return "500 Internal Server Error";
    case 502:
        return "502 Bad Gateway";
    case 503:
        return "503 Service Unavailable";
    default:
        return std::to_string(sc);
    }
}

static int WaitForResponseReady(HttpRequest& req, std::unique_lock<std::mutex>& lock) {
    if (req.state == HttpRequestState::Aborted) {
        return ORBIS_HTTP_ERROR_ABORTED;
    }
    if (req.state == HttpRequestState::Created) {
        return ORBIS_HTTP_ERROR_BEFORE_SEND;
    }
    if (req.state == HttpRequestState::Sent) {
        return ORBIS_OK;
    }
    // state == Sending. Honor nonblock: return EAGAIN instead of blocking.
    if (req.settings.nonblock) {
        return ORBIS_HTTP_ERROR_EAGAIN;
    }
    req.cv.wait(lock, [&req]() {
        return req.state != HttpRequestState::Sending || g_state.shutting_down.load();
    });
    if (g_state.shutting_down.load() || req.state == HttpRequestState::Aborted) {
        return ORBIS_HTTP_ERROR_ABORTED;
    }
    return ORBIS_OK;
}

// Returns ORBIS_OK on success or one of {INVALID_VALUE, UNKNOWN_SCHEME}.
static int CheckScheme(const char* scheme, bool& is_secure) {
    if (!scheme) {
        return ORBIS_HTTP_ERROR_INVALID_VALUE;
    }
    auto match_ci = [](const char* s, const char* lit, size_t cap) -> bool {
        for (size_t i = 0; i < cap; ++i) {
            const char a = s[i];
            const char b = lit[i];
            if (a == '\0' && b == '\0')
                return true;
            if (a == '\0' || b == '\0')
                return false;
            const char fa = (a >= 'A' && a <= 'Z') ? char(a - 'A' + 'a') : a;
            const char fb = (b >= 'A' && b <= 'Z') ? char(b - 'A' + 'a') : b;
            if (fa != fb)
                return false;
        }
        return s[cap] == '\0' && lit[cap] == '\0';
    };
    if (match_ci(scheme, "HTTP", 0x20)) {
        is_secure = false;
        return ORBIS_OK;
    }
    if (match_ci(scheme, "HTTPS", 0x20)) {
        is_secure = true;
        return ORBIS_OK;
    }
    return ORBIS_HTTP_ERROR_UNKNOWN_SCHEME;
}

//***********************************
// TODO/WIP/Stubbed functions
//***********************************

int PS4_SYSV_ABI sceHttpCreateConnectionWithURL(int tmplId, const char* url, bool enableKeepalive) {
    LOG_INFO(Lib_Http, "called tmplId={}, url={}, enableKeepalive={}", tmplId, url ? url : "(null)",
             enableKeepalive);
    {
        std::lock_guard<std::mutex> lock(g_state.m_mutex);
        if (!g_state.inited) {
            LOG_ERROR(Lib_Http, "Not initialized");
            return ORBIS_HTTP_ERROR_BEFORE_INIT;
        }
        if (!g_state.templates.contains(tmplId)) {
            LOG_ERROR(Lib_Http, "Invalid tmplId={}", tmplId);
            return ORBIS_HTTP_ERROR_INVALID_ID;
        }
    }
    if (!url) {
        LOG_ERROR(Lib_Http, "url is null");
        return ORBIS_HTTP_ERROR_INVALID_URL;
    }

    u64 required = 0;
    int parse_ret = sceHttpUriParse(nullptr, url, nullptr, &required, 0);
    if (parse_ret < 0) {
        LOG_ERROR(Lib_Http, "URI pre-parse failed: {:#x}", parse_ret);
        return parse_ret; // already an ORBIS_HTTP_ERROR_*
    }
    std::vector<char> pool(required);
    OrbisHttpUriElement parsed{};
    parse_ret = sceHttpUriParse(&parsed, url, pool.data(), &required, required);
    if (parse_ret < 0) {
        LOG_ERROR(Lib_Http, "URI parse failed: {:#x}", parse_ret);
        return parse_ret;
    }

    std::string scheme_str = parsed.scheme ? parsed.scheme : "";
    bool is_secure = false;
    if (int sc = CheckScheme(parsed.scheme, is_secure); sc < 0) {
        LOG_ERROR(Lib_Http, "URL scheme rejected: '{}' -> {:#x}", scheme_str, sc);
        return sc;
    }
    if (!parsed.hostname || !parsed.hostname[0]) {
        LOG_ERROR(Lib_Http, "URL has no hostname");
        return ORBIS_HTTP_ERROR_INVALID_URL;
    }

    scheme_str = is_secure ? "https" : "http";
    u16 port = parsed.port;
    std::string host_str = parsed.hostname;
    ApplyHostOverride(scheme_str, host_str, port, is_secure);

    std::lock_guard<std::mutex> lock(g_state.m_mutex);
    if (!g_state.inited) {
        LOG_ERROR(Lib_Http, "Not initialized (raced with Term?)");
        return ORBIS_HTTP_ERROR_BEFORE_INIT;
    }
    if (!g_state.templates.contains(tmplId)) {
        LOG_ERROR(Lib_Http, "Invalid tmplId={} (raced with DeleteTemplate?)", tmplId);
        return ORBIS_HTTP_ERROR_INVALID_ID;
    }

    int conn_id = ++g_state.next_obj_id;
    HttpConnection conn;
    conn.tmpl_id = tmplId;
    conn.url = url;
    conn.scheme = scheme_str;
    conn.hostname = host_str;
    conn.port = port;
    conn.keep_alive = enableKeepalive;
    conn.is_secure = is_secure;
    if (auto tmpl_it = g_state.templates.find(tmplId); tmpl_it != g_state.templates.end()) {
        conn.settings = tmpl_it->second.settings;
        conn.epoll_id = tmpl_it->second.epoll_id;
        conn.epoll_user_arg = tmpl_it->second.epoll_user_arg;
    }
    g_state.connections.emplace(conn_id, std::move(conn));
    LOG_INFO(Lib_Http, "created connection connId={} host={} port={} scheme={}", conn_id,
             g_state.connections[conn_id].hostname, port, scheme_str);
    return conn_id;
}

int PS4_SYSV_ABI sceHttpCreateRequestWithURL(int connId, s32 method, const char* url,
                                             u64 contentLength) {
    LOG_INFO(Lib_Http, "called connId={}, method={}, url={}, contentLength={}", connId, method,
             url ? url : "(null)", contentLength);
    std::lock_guard<std::mutex> lock(g_state.m_mutex);
    if (!g_state.inited) {
        LOG_ERROR(Lib_Http, "Not initialized");
        return ORBIS_HTTP_ERROR_BEFORE_INIT;
    }
    auto conn_it = g_state.connections.find(connId);
    if (conn_it == g_state.connections.end()) {
        LOG_ERROR(Lib_Http, "Invalid connId={}", connId);
        return ORBIS_HTTP_ERROR_INVALID_ID;
    }
    if (!url) {
        LOG_ERROR(Lib_Http, "url is null");
        return ORBIS_HTTP_ERROR_INVALID_URL;
    }

    if (method > 8 || ((0x177u >> (static_cast<u32>(method) & 0x1f)) & 1u) == 0) {
        LOG_ERROR(Lib_Http, "method {} not accepted", method);
        return ORBIS_HTTP_ERROR_UNKNOWN_METHOD;
    }
    const int req_id = ++g_state.next_obj_id;
    auto req = std::make_shared<HttpRequest>();
    req->conn_id = connId;
    req->method = method;
    req->url = url;
    req->content_length = contentLength;
    req->settings = conn_it->second.settings;
    req->epoll_id = conn_it->second.epoll_id;
    req->epoll_user_arg = conn_it->second.epoll_user_arg;
    g_state.requests.emplace(req_id, std::move(req));
    LOG_INFO(Lib_Http, "created request reqId={}", req_id);
    return req_id;
}

int PS4_SYSV_ABI sceHttpCreateTemplate(int libhttpCtxId, const char* userAgent, int httpVer,
                                       int isAutoProxyConf) {
    LOG_INFO(Lib_Http, "called libhttpCtxId={}, userAgent={}, httpVer={}, isAutoProxyConf={}",
             libhttpCtxId, userAgent ? userAgent : "(null)", httpVer, isAutoProxyConf);
    std::lock_guard<std::mutex> lock(g_state.m_mutex);
    if (!g_state.inited) {
        LOG_ERROR(Lib_Http, "Not initialized");
        return ORBIS_HTTP_ERROR_BEFORE_INIT;
    }
    if (!g_state.active_contexts.contains(libhttpCtxId)) {
        LOG_ERROR(Lib_Http, "Invalid libhttpCtxId={}", libhttpCtxId);
        return ORBIS_HTTP_ERROR_INVALID_ID;
    }
    const int tmpl_id = ++g_state.next_obj_id;
    HttpTemplate tmpl;
    tmpl.ctx_id = libhttpCtxId;
    tmpl.user_agent = BuildLibhttpUserAgent(userAgent ? userAgent : "");
    tmpl.http_version = httpVer;
    tmpl.auto_proxy_conf = isAutoProxyConf;
    tmpl.settings.accept_encoding_gzip = g_state.default_accept_encoding_gzip;
    g_state.templates.emplace(tmpl_id, std::move(tmpl));
    LOG_INFO(Lib_Http, "created template tmplId={}", tmpl_id);
    return tmpl_id;
}

int PS4_SYSV_ABI sceHttpInit(int libnetMemId, int libsslCtxId, u64 poolSize) {
    LOG_INFO(Lib_Http, "called libnetMemId={}, libsslCtxId={}, poolSize={}", libnetMemId,
             libsslCtxId, poolSize);
    std::lock_guard<std::mutex> lock(g_state.m_mutex);
    if (poolSize == 0) {
        LOG_ERROR(Lib_Http, "poolSize is zero");
        return ORBIS_KERNEL_ERROR_EINVAL;
    }
    const int ctx_id = ++g_state.next_ctx_id;
    g_state.active_contexts.insert(ctx_id);
    g_state.inited = true; // true while at least one context is alive
    g_state.shutting_down.store(false);
    LOG_INFO(Lib_Http, "initialized -> ctxId={} (active contexts: {})", ctx_id,
             g_state.active_contexts.size());
    return ctx_id;
}

int PS4_SYSV_ABI sceHttpSendRequest(int reqId, const void* postData, u64 size) {
    LOG_INFO(Lib_Http, "called reqId={}, postData={}, size={}", reqId, fmt::ptr(postData), size);
    std::shared_ptr<HttpRequest> req_ptr;
    SendRequestPlan plan;
    {
        std::lock_guard<std::mutex> lock(g_state.m_mutex);
        if (!g_state.inited) {
            LOG_ERROR(Lib_Http, "Not initialized");
            return ORBIS_HTTP_ERROR_BEFORE_INIT;
        }
        auto it = g_state.requests.find(reqId);
        if (it == g_state.requests.end()) {
            LOG_ERROR(Lib_Http, "Invalid reqId={}", reqId);
            return ORBIS_HTTP_ERROR_INVALID_ID;
        }
        auto& req = *it->second;
        if (req.state == HttpRequestState::Sending || req.state == HttpRequestState::Sent) {
            LOG_ERROR(Lib_Http, "Request already sent (reqId={})", reqId);
            return ORBIS_HTTP_ERROR_AFTER_SEND;
        }
        if (req.state == HttpRequestState::Aborted) {
            LOG_ERROR(Lib_Http, "Request was aborted (reqId={})", reqId);
            return ORBIS_HTTP_ERROR_ABORTED;
        }
        // Created to Sending. Worker thread will move to Sent.
        req.state = HttpRequestState::Sending;
        req_ptr = it->second;
        LogSendRequestSettings(req, reqId, size);

        plan.method = req.method;
        plan.method_str = req.method_str;
        // np_web_api sends ORBIS_HTTP_METHOD_CUSTOM (8) with no method string as an
        // out-of-band PATCH marker
        if (plan.method == ORBIS_HTTP_METHOD_CUSTOM && plan.method_str.empty()) {
            plan.method_str = "PATCH";
        }
        plan.path = ExtractPathFromUrl(req.url);
        plan.settings = req.settings;
        std::string tmpl_user_agent;
        if (auto conn_it = g_state.connections.find(req.conn_id);
            conn_it != g_state.connections.end()) {
            plan.scheme = conn_it->second.scheme;
            plan.host = conn_it->second.hostname;
            plan.port = static_cast<u16>(conn_it->second.port);
            // Inherit headers in tmpl to conn to req order
            if (auto tmpl_it = g_state.templates.find(conn_it->second.tmpl_id);
                tmpl_it != g_state.templates.end()) {
                plan.headers = tmpl_it->second.headers;
                tmpl_user_agent = tmpl_it->second.user_agent;
                // Check if the owning context loaded custom CAs - if so the
                // worker will bypass TLS verification.
                plan.ctx_has_loaded_certs =
                    g_state.contexts_with_loaded_certs.contains(tmpl_it->second.ctx_id);
                plan.ctx_id = tmpl_it->second.ctx_id;
            }
            for (const auto& h : conn_it->second.headers) {
                plan.headers.push_back(h);
            }
        }
        for (const auto& h : req.headers) {
            plan.headers.push_back(h);
        }
        // The template's User-Agent is used unless a header explicitly overrides it
        if (std::none_of(plan.headers.begin(), plan.headers.end(),
                         [](const auto& h) { return HeaderNameMatches(h.first, "User-Agent"); })) {
            plan.headers.emplace_back("User-Agent", !tmpl_user_agent.empty()
                                                        ? tmpl_user_agent
                                                        : BuildLibhttpUserAgent(""));
        }
        // Pull Content-Type out of headers
        for (const auto& [k, v] : plan.headers) {
            if (HeaderNameMatches(k, "Content-Type")) {
                plan.content_type = v;
                break;
            }
        }
        if (postData && size > 0) {
            plan.body.assign(static_cast<const u8*>(postData),
                             static_cast<const u8*>(postData) + size);
        }
    }

    // The game's play statistics are not sent to Sony.
    const bool online =
        EmulatorSettings.IsConnectedToNetwork() && plan.host != "ss4.scej-network.jp";
    LOG_INFO(Lib_Http, "reqId={} dispatched to async worker [{} {} {}://{}:{}{}]", reqId,
             online ? "ONLINE" : "OFFLINE", HttpMethodName(plan.method), plan.scheme, plan.host,
             plan.port, plan.path);

    std::thread([req_ptr, reqId, plan = std::move(plan), online]() {
        HttpResponse local_res;
        s32 worker_errno = 0;
        u32 success_event_bits = 0; // 0 = no event (offline path uses failure bits)

        if (!online) {
            SynthesizeTransportFailureResponse(local_res);
            worker_errno = ORBIS_HTTP_ERROR_RESOLVER_ENODNS;
        } else {
            worker_errno = RunRealHttpRequest(plan, local_res, success_event_bits);
        }

        std::lock_guard<std::mutex> lock(g_state.m_mutex);
        if (g_state.shutting_down.load() || req_ptr->deleted ||
            req_ptr->state == HttpRequestState::Aborted) {
            const char* reason = g_state.shutting_down.load() ? "shutdown"
                                 : req_ptr->deleted           ? "deleted"
                                                              : "aborted";
            LOG_INFO(Lib_Http,
                     "reqId={} worker finished but request was {} before completion; "
                     "dropping result (would have been status={}, errno={:#x})",
                     reqId, reason, local_res.status_code, static_cast<u32>(worker_errno));
            req_ptr->cv.notify_all();
            return;
        }
        req_ptr->res = std::move(local_res);
        req_ptr->state = HttpRequestState::Sent;
        req_ptr->last_errno = worker_errno;
        if (worker_errno == 0) {
            LOG_INFO(Lib_Http, "(SUCCESS) reqId={} status={} body={} bytes", reqId,
                     req_ptr->res.status_code, req_ptr->res.body.size());
        } else {
            LOG_INFO(Lib_Http, "(TRANSPORT FAIL) reqId={} -> {} (body {} bytes, errno={:#x})",
                     reqId, req_ptr->res.status_code, req_ptr->res.body.size(),
                     static_cast<u32>(worker_errno));
        }
        req_ptr->cv.notify_all();

        // Push an epoll event so sceHttpWaitRequest callers see completion.
        if (req_ptr->epoll_id != 0) {
            auto epoll_it = g_state.epolls.find(req_ptr->epoll_id);
            if (epoll_it != g_state.epolls.end() && !epoll_it->second->destroyed) {
                u32 event_bits;
                if (worker_errno == 0) {
                    event_bits = success_event_bits;
                } else {
                    event_bits = ORBIS_HTTP_NB_EVENT_RESOLVER_ERR | ORBIS_HTTP_NB_EVENT_HUP;
                }
                OrbisHttpNBEvent ev{};
                ev.events = event_bits;
                ev.eventDetail = event_bits;
                ev.id = reqId;
                ev.userArg = req_ptr->epoll_user_arg;
                epoll_it->second->events.push_back(ev);
                epoll_it->second->cv.notify_all();
                LOG_DEBUG(Lib_Http, "pushed epoll event for reqId={} on epoll={} bits={:#x}", reqId,
                          req_ptr->epoll_id, event_bits);
            }
        }
    }).detach();

    return ORBIS_OK;
}

//***********************************
// Init/Terminate functions
//***********************************
int PS4_SYSV_ABI sceHttpTerm(int libhttpCtxId) {
    LOG_INFO(Lib_Http, "called libhttpCtxId={}", libhttpCtxId);
    std::lock_guard<std::mutex> lock(g_state.m_mutex);
    if (!g_state.inited) {
        LOG_ERROR(Lib_Http, "Not initialized");
        return ORBIS_HTTP_ERROR_BEFORE_INIT;
    }
    if (g_state.active_contexts.erase(libhttpCtxId) == 0) {
        LOG_ERROR(Lib_Http, "Invalid or already-terminated ctxId={}", libhttpCtxId);
        return ORBIS_HTTP_ERROR_INVALID_ID;
    }
    g_state.contexts_with_loaded_certs.erase(libhttpCtxId);
    g_state.redirect_cache_301.erase(libhttpCtxId);
    if (g_state.active_contexts.empty()) {
        // Last context torn down - wipe all dependent objects.
        LOG_INFO(Lib_Http, "last context terminated, clearing state");
        g_state.shutting_down.store(true);
        size_t in_flight = 0;
        for (auto& [id, req_ptr] : g_state.requests) {
            if (req_ptr->state == HttpRequestState::Sending) {
                ++in_flight;
            }
        }
        if (in_flight > 0) {
            LOG_INFO(Lib_Http, "Term: {} request(s) still in flight,results will be abandoned",
                     in_flight);
        }
        for (auto& [id, req_ptr] : g_state.requests) {
            req_ptr->deleted = true;
            req_ptr->state = HttpRequestState::Aborted;
            req_ptr->cv.notify_all(); // wake blocked waiters before wiping the map
        }
        for (auto& [id, epoll_ptr] : g_state.epolls) {
            epoll_ptr->destroyed = true;
            epoll_ptr->cv.notify_all(); // wake any sceHttpWaitRequest blocker
        }
        g_state.requests.clear();
        g_state.connections.clear();
        g_state.templates.clear();
        g_state.epolls.clear();
        g_state.contexts_with_loaded_certs.clear();
        g_state.redirect_cache_301.clear();
        g_state.inited = false;
    } else {
        LOG_INFO(Lib_Http, "ctxId={} terminated, {} contexts still active", libhttpCtxId,
                 g_state.active_contexts.size());
    }
    return ORBIS_OK;
}

//***********************************
// Http Communication functions
//***********************************
int PS4_SYSV_ABI sceHttpReadData(s32 reqId, void* data, u64 size) {
    LOG_INFO(Lib_Http, "called reqId={}, data={}, size={}", reqId, fmt::ptr(data), size);
    std::unique_lock<std::mutex> lock(g_state.m_mutex);
    if (!g_state.inited) {
        LOG_ERROR(Lib_Http, "Not initialized");
        return ORBIS_HTTP_ERROR_BEFORE_INIT;
    }
    if (!data) {
        LOG_ERROR(Lib_Http, "data output pointer is null");
        return ORBIS_HTTP_ERROR_INVALID_VALUE;
    }
    auto it = g_state.requests.find(reqId);
    if (it == g_state.requests.end()) {
        LOG_DEBUG(Lib_Http, "Invalid reqId={}", reqId);
        return ORBIS_HTTP_ERROR_INVALID_ID;
    }
    auto& req = *it->second;
    int wr = WaitForResponseReady(req, lock);
    if (wr != ORBIS_OK) {
        if (wr == ORBIS_HTTP_ERROR_EAGAIN) {
            LOG_DEBUG(Lib_Http, "reqId={}: EAGAIN (response not yet ready)", reqId);
        } else {
            LOG_ERROR(Lib_Http, "Wait failed for reqId={}: {:#x}", reqId, static_cast<u32>(wr));
        }
        return wr;
    }
    u64 remaining = req.res.body.size() - req.res.read_cursor;
    u64 to_copy = std::min(size, remaining);
    if (to_copy > 0) {
        std::memcpy(data, req.res.body.data() + req.res.read_cursor, to_copy);
        req.res.read_cursor += to_copy;
    }
    LOG_INFO(Lib_Http, "reqId={} copied {} bytes (cursor {}/{}) ", reqId, to_copy,
             req.res.read_cursor, req.res.body.size());
    return static_cast<int>(to_copy);
}

int PS4_SYSV_ABI sceHttpGetAllResponseHeaders(int reqId, char** header, u64* headerSize) {
    LOG_INFO(Lib_Http, "called reqId={}, header={}, headerSize={}", reqId, fmt::ptr(header),
             fmt::ptr(headerSize));
    std::unique_lock<std::mutex> lock(g_state.m_mutex);
    if (!g_state.inited) {
        LOG_ERROR(Lib_Http, "Not initialized");
        return ORBIS_HTTP_ERROR_BEFORE_INIT;
    }
    if (!header || !headerSize) {
        LOG_ERROR(Lib_Http, "header or headerSize output pointer is null");
        return ORBIS_HTTP_ERROR_INVALID_VALUE;
    }
    auto it = g_state.requests.find(reqId);
    if (it == g_state.requests.end()) {
        LOG_DEBUG(Lib_Http, "Invalid reqId={}", reqId);
        return ORBIS_HTTP_ERROR_INVALID_ID;
    }
    auto& req = *it->second;
    int wr = WaitForResponseReady(req, lock);
    if (wr != ORBIS_OK) {
        if (wr == ORBIS_HTTP_ERROR_EAGAIN) {
            LOG_DEBUG(Lib_Http, "reqId={}: EAGAIN (response not yet ready)", reqId);
        } else {
            LOG_ERROR(Lib_Http, "Wait failed for reqId={}: {:#x}", reqId, static_cast<u32>(wr));
        }
        return wr;
    }
    if (req.res.all_headers_blob.empty()) {
        *header = nullptr;
        *headerSize = 0;
        LOG_INFO(Lib_Http, "reqId={} returning empty headers blob", reqId);
    } else {
        *header = const_cast<char*>(req.res.all_headers_blob.c_str());
        *headerSize = req.res.all_headers_blob.size();
        LOG_INFO(Lib_Http, "reqId={} returning {} bytes of headers", reqId, *headerSize);
    }
    return ORBIS_OK;
}

int PS4_SYSV_ABI sceHttpGetResponseContentLength(int reqId, int* result, u64* contentLength) {
    LOG_INFO(Lib_Http, "called reqId={}, result={}, contentLength={}", reqId, fmt::ptr(result),
             fmt::ptr(contentLength));
    std::unique_lock<std::mutex> lock(g_state.m_mutex);
    if (!g_state.inited) {
        LOG_ERROR(Lib_Http, "Not initialized");
        return ORBIS_HTTP_ERROR_BEFORE_INIT;
    }
    if (!result || !contentLength) {
        LOG_ERROR(Lib_Http, "result or contentLength output pointer is null");
        return ORBIS_HTTP_ERROR_INVALID_VALUE;
    }
    auto it = g_state.requests.find(reqId);
    if (it == g_state.requests.end()) {
        LOG_DEBUG(Lib_Http, "Invalid reqId={}", reqId);
        return ORBIS_HTTP_ERROR_INVALID_ID;
    }
    auto& req = *it->second;
    int wr = WaitForResponseReady(req, lock);
    if (wr == ORBIS_HTTP_ERROR_EAGAIN) {
        LOG_DEBUG(Lib_Http, "reqId={}: response not yet ready, returning BEFORE_SEND", reqId);
        return ORBIS_HTTP_ERROR_BEFORE_SEND;
    }
    if (wr != ORBIS_OK) {
        LOG_ERROR(Lib_Http, "Wait failed for reqId={}: {:#x}", reqId, static_cast<u32>(wr));
        return wr;
    }
    *result = req.res.content_length_result;
    *contentLength = req.res.content_length;
    LOG_INFO(Lib_Http, "reqId={} result={:#x} contentLength={}", reqId, static_cast<u32>(*result),
             *contentLength);
    return ORBIS_OK;
}

int PS4_SYSV_ABI sceHttpGetStatusCode(int reqId, int* statusCode) {
    LOG_DEBUG(Lib_Http, "called reqId={}", reqId);
    std::unique_lock<std::mutex> lock(g_state.m_mutex);
    if (!g_state.inited) {
        LOG_ERROR(Lib_Http, "Not initialized");
        return ORBIS_HTTP_ERROR_BEFORE_INIT;
    }
    if (!statusCode) {
        LOG_ERROR(Lib_Http, "statusCode output pointer is null");
        return ORBIS_HTTP_ERROR_INVALID_VALUE;
    }
    auto it = g_state.requests.find(reqId);
    if (it == g_state.requests.end()) {
        LOG_DEBUG(Lib_Http, "Invalid reqId={}", reqId);
        return ORBIS_HTTP_ERROR_INVALID_ID;
    }
    auto& req = *it->second;
    int wr = WaitForResponseReady(req, lock);
    if (wr == ORBIS_HTTP_ERROR_EAGAIN) {
        LOG_DEBUG(Lib_Http, "reqId={}: response not yet ready, returning EAGAIN", reqId);
        return ORBIS_HTTP_ERROR_EAGAIN;
    }
    if (wr != ORBIS_OK) {
        LOG_ERROR(Lib_Http, "Wait failed for reqId={}: {:#x}", reqId, static_cast<u32>(wr));
        return wr;
    }
    // Transport failure: no status line was ever received from a server.
    if (req.res.status_code == 0 && req.last_errno != 0) {
        LOG_INFO(Lib_Http, "reqId={} transport failure, errno={:#x}, returning BEFORE_SEND", reqId,
                 static_cast<u32>(req.last_errno));
        return ORBIS_HTTP_ERROR_BEFORE_SEND;
    }
    *statusCode = req.res.status_code;
    LOG_INFO(Lib_Http, "reqId={} status={}", reqId, HttpStatusLabel(req.res.status_code));
    return ORBIS_OK;
}

//***********************************
// Http Header setting functions
//***********************************
int PS4_SYSV_ABI sceHttpAddRequestHeader(int id, const char* name, const char* value, s32 mode) {
    const bool is_credential_header = name && IsCredentialHeader(name);
    if (!is_credential_header) {
        LOG_INFO(Lib_Http, "called id={}, name={}, value={}, mode={}", id, name ? name : "(null)",
                 value ? value : "(null)", mode);
    }
    std::lock_guard<std::mutex> lock(g_state.m_mutex);
    if (!g_state.inited) {
        LOG_ERROR(Lib_Http, "Not initialized");
        return ORBIS_HTTP_ERROR_BEFORE_INIT;
    }
    if (mode != ORBIS_HTTP_HEADER_OVERWRITE && mode != ORBIS_HTTP_HEADER_ADD) {
        LOG_ERROR(Lib_Http, "Invalid mode={} (must be OVERWRITE=0 or ADD=1)", mode);
        return ORBIS_HTTP_ERROR_INVALID_VALUE;
    }
    if (!name || !value) {
        LOG_ERROR(Lib_Http, "name or value is null");
        return ORBIS_HTTP_ERROR_INVALID_VALUE;
    }
    const char* level = "";
    auto* headers = ResolveHeaders(id, level);
    if (!headers) {
        LOG_ERROR(Lib_Http, "Invalid id={} (not a template, connection, or request)", id);
        return ORBIS_HTTP_ERROR_INVALID_ID;
    }
    if (mode == ORBIS_HTTP_HEADER_OVERWRITE) {
        headers->erase(
            std::remove_if(headers->begin(), headers->end(),
                           [&](const auto& kv) { return HeaderNameMatches(kv.first, name); }),
            headers->end());
    }
    headers->emplace_back(name, value);
    if (!is_credential_header) {
        LOG_INFO(Lib_Http, "added header at {} id={}: {}: {} (mode={}, total now {})", level, id,
                 name, value, mode, headers->size());
    }
    return ORBIS_OK;
}

//***********************************
// Connection functions
//***********************************
int PS4_SYSV_ABI sceHttpDeleteConnection(int connId) {
    LOG_INFO(Lib_Http, "called connId={}", connId);
    std::lock_guard<std::mutex> lock(g_state.m_mutex);
    if (!g_state.inited) {
        LOG_ERROR(Lib_Http, "Not initialized");
        return ORBIS_HTTP_ERROR_BEFORE_INIT;
    }
    if (g_state.connections.erase(connId) == 0) {
        LOG_ERROR(Lib_Http, "Invalid connId={}", connId);
        return ORBIS_HTTP_ERROR_INVALID_ID;
    }
    return ORBIS_OK;
}

//***********************************
// Template functions
//***********************************
int PS4_SYSV_ABI sceHttpDeleteTemplate(int tmplId) {
    LOG_INFO(Lib_Http, "called tmplId={}", tmplId);
    std::lock_guard<std::mutex> lock(g_state.m_mutex);
    if (!g_state.inited) {
        LOG_ERROR(Lib_Http, "Not initialized");
        return ORBIS_HTTP_ERROR_BEFORE_INIT;
    }
    if (g_state.templates.erase(tmplId) == 0) {
        LOG_ERROR(Lib_Http, "Invalid tmplId={}", tmplId);
        return ORBIS_HTTP_ERROR_INVALID_ID;
    }
    return ORBIS_OK;
}

//***********************************
// Request functions
//***********************************
int PS4_SYSV_ABI sceHttpDeleteRequest(int reqId) {
    LOG_INFO(Lib_Http, "called reqId={}", reqId);
    std::lock_guard<std::mutex> lock(g_state.m_mutex);
    if (!g_state.inited) {
        LOG_ERROR(Lib_Http, "Not initialized");
        return ORBIS_HTTP_ERROR_BEFORE_INIT;
    }
    auto it = g_state.requests.find(reqId);
    if (it == g_state.requests.end()) {
        LOG_ERROR(Lib_Http, "Invalid reqId={}", reqId);
        return ORBIS_HTTP_ERROR_INVALID_ID;
    }
    auto req_ptr = it->second;
    if (req_ptr->state == HttpRequestState::Created) {
        LOG_INFO(Lib_Http,
                 "reqId={} abandoned before sceHttpSendRequest (state=Created); "
                 "{} headers, content_length={} were prepared but never transmitted",
                 reqId, req_ptr->headers.size(), req_ptr->content_length);
    }
    req_ptr->deleted = true;
    req_ptr->state = HttpRequestState::Aborted;
    req_ptr->cv.notify_all();
    g_state.requests.erase(it);
    return ORBIS_OK;
}

int PS4_SYSV_ABI sceHttpUriEscape(char* out, u64* require, u64 prepare, const char* in) {
    LOG_TRACE(Lib_Http, "called out={}, require={}, prepare={}, in={}", fmt::ptr(out),
              fmt::ptr(require), prepare, in ? in : "(null)");

    if (!in) {
        LOG_ERROR(Lib_Http, "Invalid input string");
        return ORBIS_HTTP_ERROR_INVALID_VALUE;
    }

    auto IsUnreserved = [](unsigned char c) -> bool {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
               c == '-' || c == '_' || c == '.' || c == '~';
    };

    u64 needed = 0;
    const char* src = in;
    while (*src) {
        unsigned char c = static_cast<unsigned char>(*src);
        if (IsUnreserved(c)) {
            needed++;
        } else {
            needed += 3; // %XX format
        }
        src++;
    }
    needed++; // null terminator

    if (require) {
        *require = needed;
    }

    if (!out) {
        LOG_INFO(Lib_Http, "out is null, only computing required size: {}", needed);
        return ORBIS_OK;
    }

    if (prepare < needed) {
        LOG_ERROR(Lib_Http, "Buffer too small: need {} but only {} available", needed, prepare);
        return ORBIS_HTTP_ERROR_OUT_OF_MEMORY;
    }

    static const char hex_chars[] = "0123456789ABCDEF";
    src = in;
    char* dst = out;
    while (*src) {
        unsigned char c = static_cast<unsigned char>(*src);
        if (IsUnreserved(c)) {
            *dst++ = *src;
        } else {
            *dst++ = '%';
            *dst++ = hex_chars[(c >> 4) & 0x0F];
            *dst++ = hex_chars[c & 0x0F];
        }
        src++;
    }
    *dst = '\0';

    return ORBIS_OK;
}

int PS4_SYSV_ABI sceHttpUriParse(OrbisHttpUriElement* out, const char* srcUri, void* pool,
                                 u64* require, u64 prepare) {
    LOG_TRACE(Lib_Http, "called out={}, srcUri={}, pool={}, require={}, prepare={}", fmt::ptr(out),
              srcUri ? srcUri : "(null)", fmt::ptr(pool), fmt::ptr(require), prepare);
    if (!srcUri) {
        LOG_ERROR(Lib_Http, "invalid url: srcUri is null");
        return ORBIS_HTTP_ERROR_INVALID_URL;
    }
    const bool writeOutput = (out != nullptr) && (pool != nullptr);
    if (!writeOutput && !require) {
        LOG_ERROR(Lib_Http, "Invalid value");
        return ORBIS_HTTP_ERROR_INVALID_VALUE;
    }

    if (writeOutput) {
        memset(out, 0, sizeof(OrbisHttpUriElement));
    }

    char* poolBytes = (char*)pool;

    bool hasScheme = false;
    u64 schemeLen = 0;
    {
        u64 i = 0;
        while (i < 0x20 && srcUri[i]) {
            if (srcUri[i] == ':')
                break;
            const unsigned char c = static_cast<unsigned char>(srcUri[i]);
            if (!isalnum(c) && c != '+' && c != '-' && c != '.')
                break;
            i++;
        }
        if (i > 0 && srcUri[i] == ':' && isalpha(static_cast<unsigned char>(srcUri[0]))) {
            hasScheme = true;
            schemeLen = i;
        }
    }

    u64 poolUsed;    // bytes used in pool
    u64 inputOffset; // current position in input string

    if (hasScheme) {
        if (writeOutput) {
            if (prepare < schemeLen + 1) {
                LOG_ERROR(Lib_Http, "Out of memory");
                return ORBIS_HTTP_ERROR_OUT_OF_MEMORY;
            }
            memcpy(poolBytes, srcUri, schemeLen);
            poolBytes[schemeLen] = '\0';
            out->scheme = poolBytes;
        }
        poolUsed = schemeLen + 1;
        inputOffset = schemeLen + 1;
    } else {
        if (writeOutput) {
            if (prepare < 2) {
                LOG_ERROR(Lib_Http, "Out of memory");
                return ORBIS_HTTP_ERROR_OUT_OF_MEMORY;
            }
            poolBytes[0] = '\0';
            out->scheme = poolBytes;
        }
        poolUsed = 1;
        inputOffset = 0;
    }

    int slashCount = 0;
    {
        const char* p = srcUri + inputOffset;
        while (*p == '/') {
            slashCount++;
            p++;
        }
    }
    if (slashCount >= 2) {
        inputOffset += 2;
        // opaque stays at 0 from memset
    } else {
        if (writeOutput) {
            out->opaque = true;
        }
    }

    const char* authStart = srcUri + inputOffset;
    u64 scanPos = 0;  // current byte offset within the authority area
    u64 colonPos = 0; // offset of the first ':' (only valid when seenColon)
    bool seenColon = false;
    bool seenAt = false;
    u64 atPos = 0;

    auto isUserinfoPunct = [](unsigned char c) -> bool {
        switch (c) {
        case 0x21:
        case 0x24:
        case 0x25:
        case 0x26:
        case 0x27:
        case 0x28:
        case 0x29:
        case 0x2a:
        case 0x2b:
        case 0x2c:
        case 0x2d:
        case 0x2e:
        case 0x3a:
        case 0x3b:
        case 0x3d:
        case 0x5f:
        case 0x7e:
            return true;
        default:
            return false;
        }
    };

    while (true) {
        const unsigned char c = static_cast<unsigned char>(authStart[scanPos]);
        if (c == 0)
            break;
        if (c == '@') {
            seenAt = true;
            atPos = scanPos;
            break;
        }
        if (!seenColon && c == ':') {
            seenColon = true;
            colonPos = scanPos;
        } else {
            if ((signed char)c < 0)
                break;
            if (!isalnum(c) && !isUserinfoPunct(c))
                break;
        }
        scanPos++;
    }

    // Write user/password to pool.
    char* userDest = poolBytes + poolUsed;
    u64 inputAdvance = 0;

    if (seenAt) {
        u64 passOffset;
        u64 passLen;
        u64 userLen;
        if (seenColon) {
            userLen = colonPos;
            passOffset = colonPos + 1;
            passLen = atPos - passOffset;
        } else {
            userLen = atPos;
            passOffset = atPos + 1;
            passLen = 0;
        }

        if (writeOutput) {
            const u64 needed = passOffset + passLen + 1;
            if (prepare - poolUsed < needed) {
                return ORBIS_HTTP_ERROR_OUT_OF_MEMORY;
            }
            memcpy(userDest, authStart, userLen);
            userDest[userLen] = '\0';
            memcpy(userDest + passOffset, authStart + passOffset, passLen);
            userDest[passOffset + passLen] = '\0';
            out->username = userDest;
            out->password = userDest + passOffset;
        }
        poolUsed += passOffset + passLen + 1;
        inputAdvance = atPos + 1;
    } else {
        if (writeOutput) {
            if (prepare - poolUsed < 2) {
                return ORBIS_HTTP_ERROR_OUT_OF_MEMORY;
            }
            userDest[0] = '\0';
            userDest[1] = '\0';
            out->username = userDest;
            out->password = userDest + 1;
        }
        poolUsed += 2;
    }

    inputOffset += inputAdvance;

    char* hostDest = poolBytes + poolUsed;
    const char* hostStart = srcUri + inputOffset;
    const char firstHostChar = hostStart[0];
    u64 hostScanLen = 0;   // bytes scanned in input (including brackets)
    u64 storedHostLen = 0; // bytes stored to pool

    if (firstHostChar == '.') {
        hostScanLen = 0;
        storedHostLen = 0;
    } else if (firstHostChar == '[') {
        hostScanLen = 1;
        while (true) {
            if (hostScanLen == 0xff) {
                return ORBIS_HTTP_ERROR_INVALID_URL;
            }
            const unsigned char c = static_cast<unsigned char>(hostStart[hostScanLen]);
            if (c == 0)
                break;
            if ((signed char)c < 0)
                break;
            if (c == ']')
                break;
            // IPv6 mode allows ':' in addition to host chars
            if (!isalnum(c) && c != '-' && c != '.' && c != '_' && c != ':')
                break;
            hostScanLen++;
        }
        if (hostStart[hostScanLen] != ']') {
            return ORBIS_HTTP_ERROR_INVALID_URL;
        }
        storedHostLen = hostScanLen - 1;
        hostScanLen++; // consume ']' for input advance
    } else {
        // Normal host scan: alphanumeric + '-' '.' '_'
        while (true) {
            if (hostScanLen == 0xff) {
                return ORBIS_HTTP_ERROR_INVALID_URL;
            }
            const unsigned char c = static_cast<unsigned char>(hostStart[hostScanLen]);
            if (c == 0)
                break;
            if ((signed char)c < 0)
                break;
            if (!isalnum(c) && c != '-' && c != '.' && c != '_')
                break;
            hostScanLen++;
        }
        storedHostLen = hostScanLen;
    }

    if (writeOutput) {
        if (prepare - poolUsed < storedHostLen + 1) {
            return ORBIS_HTTP_ERROR_OUT_OF_MEMORY;
        }
        const char* hostCopySrc = (firstHostChar == '[') ? hostStart + 1 : hostStart;
        memcpy(hostDest, hostCopySrc, storedHostLen);
        hostDest[storedHostLen] = '\0';
        out->hostname = hostDest;
    }
    poolUsed += storedHostLen + 1;
    inputOffset += hostScanLen;

    bool hasExplicitPort = false;
    uint16_t portValue = 0;

    if (srcUri[inputOffset] == ':') {
        inputOffset++;
        const char* digits = srcUri + inputOffset;
        u64 digitsLen = 0;
        u32 port32 = 0;
        while (digitsLen < 5 && isdigit(static_cast<unsigned char>(digits[digitsLen]))) {
            port32 = port32 * 10 + (digits[digitsLen] - '0');
            digitsLen++;
        }
        if (port32 > 0x10000) {
            LOG_ERROR(Lib_Http, "Invalid URL");
            return ORBIS_HTTP_ERROR_INVALID_URL;
        }
        const char afterPort = digits[digitsLen];
        if (afterPort != '\0' && afterPort != '/') {
            return ORBIS_HTTP_ERROR_INVALID_URL;
        }
        if (digitsLen > 0) {
            hasExplicitPort = true;
            portValue = static_cast<uint16_t>(port32);
        }
        inputOffset += digitsLen;
    }

    if (writeOutput) {
        if (hasExplicitPort) {
            out->port = portValue;
        } else if (out->scheme) {
            const size_t schSize = std::strlen(out->scheme);
            if (schSize <= 0x20) {
                auto prefixCaseEq = [&](const char* target) {
                    const size_t tlen = std::strlen(target);
                    if (schSize < tlen)
                        return false;
                    for (size_t i = 0; i < tlen; ++i) {
                        if (std::tolower(static_cast<unsigned char>(out->scheme[i])) !=
                            std::tolower(static_cast<unsigned char>(target[i])))
                            return false;
                    }
                    return true;
                };
                if (prefixCaseEq("HTTPS"))
                    out->port = 443;
                else if (prefixCaseEq("HTTP"))
                    out->port = 80;
                else if (prefixCaseEq("TTP"))
                    out->port = 80;
            }
        }
    }

    char* pathDest = poolBytes + poolUsed;
    const char* pathStart = srcUri + inputOffset;
    u64 pathLen = 0;
    while (pathStart[pathLen] && pathStart[pathLen] != '?' && pathStart[pathLen] != '#') {
        if (pathLen >= 0x3fff) {
            return ORBIS_HTTP_ERROR_INVALID_URL;
        }
        pathLen++;
    }

    if (writeOutput) {
        if (prepare - poolUsed < pathLen + 1) {
            LOG_ERROR(Lib_Http, "Out of memory");
            return ORBIS_HTTP_ERROR_OUT_OF_MEMORY;
        }
        memcpy(pathDest, pathStart, pathLen);
        pathDest[pathLen] = '\0';
        std::vector<char> tmp(pathLen + 1);
        memcpy(tmp.data(), pathStart, pathLen);
        tmp[pathLen] = '\0';
        sceHttpUriSweepPath(pathDest, tmp.data(), pathLen + 1);
        out->path = pathDest;
    }
    poolUsed += pathLen + 1;
    inputOffset += pathLen;

    char* queryDest = poolBytes + poolUsed;
    u64 queryLen = 0;
    if (srcUri[inputOffset] == '?') {
        queryLen = 1; // include leading '?'
        while (srcUri[inputOffset + queryLen] && srcUri[inputOffset + queryLen] != '#') {
            if (queryLen >= 0x3fff) {
                return ORBIS_HTTP_ERROR_INVALID_URL;
            }
            queryLen++;
        }
    }

    if (writeOutput) {
        if (prepare - poolUsed < queryLen + 1) {
            return ORBIS_HTTP_ERROR_OUT_OF_MEMORY;
        }
        memcpy(queryDest, srcUri + inputOffset, queryLen);
        queryDest[queryLen] = '\0';
        out->query = queryDest;
    }
    poolUsed += queryLen + 1;
    inputOffset += queryLen;

    char* fragDest = poolBytes + poolUsed;
    u64 fragLen = 0;
    if (srcUri[inputOffset] == '#') {
        u64 i = 1; // include leading '#'
        while (srcUri[inputOffset + i]) {
            if (i >= 0x3fff) {
                return ORBIS_HTTP_ERROR_INVALID_URL;
            }
            i++;
        }
        fragLen = i;
    }

    if (writeOutput) {
        if (prepare - poolUsed < fragLen + 1) {
            return ORBIS_HTTP_ERROR_OUT_OF_MEMORY;
        }
        memcpy(fragDest, srcUri + inputOffset, fragLen);
        fragDest[fragLen] = '\0';
        out->fragment = fragDest;
    }
    poolUsed += fragLen + 1;

    if (require) {
        *require = poolUsed;
    }

    LOG_TRACE(Lib_Http, "parsed successfully, poolUsed={}", poolUsed);
    return ORBIS_OK;
}

int PS4_SYSV_ABI sceHttpUriSweepPath(char* dst, const char* src, u64 srcSize) {
    LOG_TRACE(Lib_Http, "called dst={}, src={}, srcSize={}", fmt::ptr(dst), src ? src : "(null)",
              srcSize);

    if (srcSize == 0) {
        return ORBIS_OK;
    }
    if (!dst || !src) {
        LOG_ERROR(Lib_Http, "Invalid parameters: dst={}, src={}", fmt::ptr(dst), fmt::ptr(src));
        return ORBIS_HTTP_ERROR_INVALID_VALUE;
    }

    // Non-absolute
    if (src[0] != '/') {
        const u64 copyLen = srcSize - 1;
        memcpy(dst, src, copyLen);
        dst[copyLen] = '\0';
        return ORBIS_OK;
    }

    // Absolute path: dst[0]='/', dst[1]='\0'
    dst[0] = '/';
    dst[1] = '\0';
    if (srcSize - 1U <= 1) {
        return ORBIS_OK;
    }

    u64 srcPos = 1;
    char* segmentEnd = dst;
    while (srcPos < srcSize - 1U) {
        if (src[srcPos] == '.') {
            if (src[srcPos + 1] == '/') {
                // "./" - skip
                srcPos += 2;
                continue;
            }
            if (src[srcPos + 1] == '.' && src[srcPos + 2] == '/') {
                char* newSegmentEnd = dst;
                if (segmentEnd != dst) {
                    *segmentEnd = '\0';
                    char* prevSlash = std::strrchr(dst, '/');
                    if (prevSlash == nullptr) {
                        newSegmentEnd = nullptr;
                    } else {
                        prevSlash[1] = '\0';
                        newSegmentEnd = prevSlash;
                    }
                }
                srcPos += 3;
                segmentEnd = newSegmentEnd;
                continue;
            }
        }

        const char* segmentStart = src + srcPos;
        const char* nextSlash = std::strchr(segmentStart, '/');
        const u64 remaining = srcSize - srcPos - 1U;
        u64 copyLen;
        if (nextSlash == nullptr) {
            copyLen = remaining;
        } else {
            const u64 segLen = static_cast<u64>(nextSlash + 1 - segmentStart);
            copyLen = (segLen <= remaining) ? segLen : remaining;
        }
        memcpy(segmentEnd + 1, segmentStart, copyLen);
        segmentEnd[copyLen + 1] = '\0';
        segmentEnd += copyLen;
        srcPos += copyLen;
    }

    return ORBIS_OK;
}

void RegisterLib(Core::Loader::SymbolsResolver* sym) {
    LIB_FUNCTION("EY28T2bkN7k", "libSceHttp", 1, "libSceHttp", sceHttpAddRequestHeader);
    LIB_FUNCTION("qgxDBjorUxs", "libSceHttp", 1, "libSceHttp", sceHttpCreateConnectionWithURL);
    LIB_FUNCTION("Aeu5wVKkF9w", "libSceHttp", 1, "libSceHttp", sceHttpCreateRequestWithURL);
    LIB_FUNCTION("0gYjPTR-6cY", "libSceHttp", 1, "libSceHttp", sceHttpCreateTemplate);
    LIB_FUNCTION("P6A3ytpsiYc", "libSceHttp", 1, "libSceHttp", sceHttpDeleteConnection);
    LIB_FUNCTION("qe7oZ+v4PWA", "libSceHttp", 1, "libSceHttp", sceHttpDeleteRequest);
    LIB_FUNCTION("4I8vEpuEhZ8", "libSceHttp", 1, "libSceHttp", sceHttpDeleteTemplate);
    LIB_FUNCTION("yuO2H2Uvnos", "libSceHttp", 1, "libSceHttp", sceHttpGetResponseContentLength);
    LIB_FUNCTION("0a2TBNfE3BU", "libSceHttp", 1, "libSceHttp", sceHttpGetStatusCode);
    LIB_FUNCTION("A9cVMUtEp4Y", "libSceHttp", 1, "libSceHttp", sceHttpInit);
    LIB_FUNCTION("P5pdoykPYTk", "libSceHttp", 1, "libSceHttp", sceHttpReadData);
    LIB_FUNCTION("1e2BNwI-XzE", "libSceHttp", 1, "libSceHttp", sceHttpSendRequest);
    LIB_FUNCTION("Ik-KpLTlf7Q", "libSceHttp", 1, "libSceHttp", sceHttpTerm);
    LIB_FUNCTION("YuOW3dDAKYc", "libSceHttp", 1, "libSceHttp", sceHttpUriEscape);
};

} // namespace Libraries::Http
