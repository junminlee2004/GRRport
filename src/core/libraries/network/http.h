// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <mutex>
#include "common/types.h"

namespace Core::Loader {
class SymbolsResolver;
}

namespace Libraries::Http {

enum OrbisHttpNBEvents : u32 {
    ORBIS_HTTP_NB_EVENT_IN = 0x00000001U,           // Ready to receive (response data available).
    ORBIS_HTTP_NB_EVENT_OUT = 0x00000002U,          // Ready to send.
    ORBIS_HTTP_NB_EVENT_SOCK_ERR = 0x00000008U,     // Socket-level error during send/recv.
    ORBIS_HTTP_NB_EVENT_HUP = 0x00000010U,          // Request interrupted by the application.
    ORBIS_HTTP_NB_EVENT_RESOLVED = 0x00010000U,     // DNS resolution completed.
    ORBIS_HTTP_NB_EVENT_RESOLVER_ERR = 0x00020000U, // DNS resolution failed.
};

enum OrbisHttpsFlags : u32 {
    ORBIS_HTTPS_FLAG_SERVER_VERIFY = 0x01,
    ORBIS_HTTPS_FLAG_CLIENT_VERIFY = 0x02,
    ORBIS_HTTPS_FLAG_CN_CHECK = 0x04,
    ORBIS_HTTPS_FLAG_NOT_AFTER_CHECK = 0x08,
    ORBIS_HTTPS_FLAG_NOT_BEFORE_CHECK = 0x10,
    ORBIS_HTTPS_FLAG_KNOWN_CA_CHECK = 0x20,
    ORBIS_HTTPS_FLAG_SESSION_REUSE = 0x40,
    ORBIS_HTTPS_FLAG_SNI = 0x80,
};

// Used as the initial value of HttpSettings::ssl_flags.
constexpr u32 ORBIS_HTTPS_FLAG_SDK_DEFAULT = ORBIS_HTTPS_FLAG_SERVER_VERIFY |
                                             ORBIS_HTTPS_FLAG_CN_CHECK |
                                             ORBIS_HTTPS_FLAG_KNOWN_CA_CHECK | ORBIS_HTTPS_FLAG_SNI;

enum OrbisHttpMethod : s32 {
    ORBIS_HTTP_METHOD_GET = 0,
    ORBIS_HTTP_METHOD_POST = 1,
    ORBIS_HTTP_METHOD_HEAD = 2,
    ORBIS_HTTP_METHOD_OPTIONS = 3,
    ORBIS_HTTP_METHOD_PUT = 4,
    ORBIS_HTTP_METHOD_DELETE = 5,
    ORBIS_HTTP_METHOD_TRACE = 6,
    ORBIS_HTTP_METHOD_CONNECT = 7,
    ORBIS_HTTP_METHOD_CUSTOM = 8,
};

// mode argument for sceHttpAddRequestHeader.
enum OrbisHttpHeaderModes : s32 {
    ORBIS_HTTP_HEADER_OVERWRITE = 0,
    ORBIS_HTTP_HEADER_ADD = 1,
};

struct OrbisHttpUriElement {
    bool opaque;
    char* scheme;
    char* username;
    char* password;
    char* hostname;
    char* path;
    char* query;
    char* fragment;
    u16 port;
    u8 reserved[10];
};

// Non-blocking event reported by sceHttpWaitRequest.
struct OrbisHttpNBEvent {
    u32 events;
    u32 eventDetail;
    int id;
    void* userArg;
};

int PS4_SYSV_ABI sceHttpCreateConnectionWithURL(int tmplId, const char* url, bool enableKeepalive);
int PS4_SYSV_ABI sceHttpCreateRequestWithURL(int connId, s32 method, const char* url,
                                             u64 contentLength);
int PS4_SYSV_ABI sceHttpCreateTemplate(int libhttpCtxId, const char* userAgent, int httpVer,
                                       int isAutoProxyConf);
int PS4_SYSV_ABI sceHttpInit(int libnetMemId, int libsslCtxId, u64 poolSize);
int PS4_SYSV_ABI sceHttpSendRequest(int reqId, const void* postData, u64 size);
//***********************************
// Init/Terminate functions
//***********************************
int PS4_SYSV_ABI sceHttpTerm(int libhttpCtxId);
//***********************************
// Http Communication functions
//***********************************
int PS4_SYSV_ABI sceHttpReadData(s32 reqId, void* data, u64 size);
int PS4_SYSV_ABI sceHttpGetAllResponseHeaders(int reqId, char** header, u64* headerSize);
int PS4_SYSV_ABI sceHttpGetResponseContentLength(int reqId, int* result, u64* contentLength);
int PS4_SYSV_ABI sceHttpGetStatusCode(int reqId, int* statusCode);
//***********************************
// Http Header setting functions
//***********************************
int PS4_SYSV_ABI sceHttpAddRequestHeader(int id, const char* name, const char* value, s32 mode);
//***********************************
// Connection functions
//***********************************
int PS4_SYSV_ABI sceHttpDeleteConnection(int connId);
//***********************************
// Template functions
//***********************************
int PS4_SYSV_ABI sceHttpDeleteTemplate(int tmplId);
//***********************************
// Request functions
//***********************************
int PS4_SYSV_ABI sceHttpDeleteRequest(int reqId);
int PS4_SYSV_ABI sceHttpUriEscape(char* out, u64* require, u64 prepare, const char* in);
int PS4_SYSV_ABI sceHttpUriParse(OrbisHttpUriElement* out, const char* srcUri, void* pool,
                                 u64* require, u64 prepare);
int PS4_SYSV_ABI sceHttpUriSweepPath(char* dst, const char* src, u64 srcSize);

void RegisterLib(Core::Loader::SymbolsResolver* sym);
} // namespace Libraries::Http
