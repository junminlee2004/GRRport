// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <cmrc/cmrc.hpp>

#include "common/logging/log.h"
#include "common/memory_patcher.h"
#include "common/types.h"
#include "core/game_check/frame_rate_lua.h"
#include "core/game_check/game_patches.h"

CMRC_DECLARE(grrport_patches);

namespace GrrPort::FrameRateLua {

namespace {

constexpr u64 ImageBase = 0x400000;

struct File {
    std::string_view name;
    u64 address;
    size_t size;
    /// FNV-1a 64 of version 01.00's text, and of the rewritten text the patch generator's minify
    /// and this code make.
    u64 stock_hash;
    u64 patched_hash;
    /// GRRport's code, added after the game's.
    const char* code;
    /// Init.lua's wait() gives way to the pacing one.
    bool drop_wait;
};

constexpr std::array Files{
    File{"/Common/Layout.lua", 0x19e8600, 2235, 0x2c1525fcff48420d, 0x77d66de2c8fe2f9d,
         "src/resources/patches/frame_rate/pacing_data.lua", false},
    File{"/Common/Math.lua", 0x19e8ec0, 3844, 0xfd9bc36ea2edc8cc, 0xa13a0ff3cf6d3dd7,
         "src/resources/patches/frame_rate/pacing_comic.lua", false},
    File{"/Sandbox/Init.lua", 0x19ea470, 4245, 0xf0912809eea1cd34, 0xdf8667ab18dd5233,
         "src/resources/patches/frame_rate/pacing_wait.lua", true},
};

u64 Hash(std::string_view text) {
    u64 hash = 0xcbf29ce484222325;
    for (const char c : text) {
        hash = (hash ^ static_cast<u8>(c)) * 0x100000001b3;
    }
    return hash;
}

// The lexer of the patch generator (lualex.py), on bytes: Python's \s, \d and names on ASCII.
struct Token {
    std::string_view text;
    int line;
    bool name;
};

bool IsSpace(char c) {
    return c == ' ' || (c >= '\t' && c <= '\r') || (c >= '\x1c' && c <= '\x1f');
}

bool IsDigit(char c) {
    return c >= '0' && c <= '9';
}

bool IsNameStart(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

bool IsHex(char c) {
    return IsDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

size_t Skip(std::string_view s, size_t at, bool (*in)(char)) {
    while (at < s.size() && in(s[at])) {
        ++at;
    }
    return at;
}

// A closed long bracket, [==[ to ]==], at at: its length, or 0.
size_t LongBracket(std::string_view s, size_t at) {
    if (at >= s.size() || s[at] != '[') {
        return 0;
    }
    const size_t open = Skip(s, at + 1, [](char c) { return c == '='; });
    if (open >= s.size() || s[open] != '[') {
        return 0;
    }
    const std::string close = "]" + std::string(open - at - 1, '=') + "]";
    const size_t end = s.find(close, open + 1);
    return end == std::string_view::npos ? 0 : end + close.size() - at;
}

// A quoted string on one line, with backslash escapes: its length, or 0.
size_t Quoted(std::string_view s, size_t at) {
    for (size_t i = at + 1; i < s.size(); ++i) {
        if (s[i] == '\\') {
            if (++i == s.size()) {
                return 0;
            }
        } else if (s[i] == s[at]) {
            return i + 1 - at;
        } else if (s[i] == '\n') {
            return 0;
        }
    }
    return 0;
}

// An optional exponent after the digits ending at at.
size_t Exponent(std::string_view s, size_t at) {
    if (at >= s.size() || (s[at] != 'e' && s[at] != 'E')) {
        return at;
    }
    size_t sign = at + 1;
    if (sign < s.size() && (s[sign] == '+' || s[sign] == '-')) {
        ++sign;
    }
    const size_t end = Skip(s, sign, IsDigit);
    return end > sign ? end : at;
}

size_t Number(std::string_view s, size_t at) {
    if (s[at] == '0' && at + 1 < s.size() && (s[at + 1] == 'x' || s[at + 1] == 'X')) {
        const size_t end = Skip(s, at + 2, IsHex);
        if (end > at + 2) {
            return end - at;
        }
    }
    if (IsDigit(s[at])) {
        size_t end = Skip(s, at, IsDigit);
        if (end < s.size() && s[end] == '.') {
            ++end;
        }
        return Exponent(s, Skip(s, end, IsDigit)) - at;
    }
    if (s[at] == '.' && at + 1 < s.size() && IsDigit(s[at + 1])) {
        return Exponent(s, Skip(s, at + 1, IsDigit)) - at;
    }
    return 0;
}

size_t Operator(std::string_view s, size_t at) {
    for (const std::string_view op : {"...", "..", "==", "~=", "<=", ">="}) {
        if (s.substr(at, op.size()) == op) {
            return op.size();
        }
    }
    return std::string_view{"-+*/%^#<>=(){}[];:,."}.find(s[at]) != std::string_view::npos ? 1 : 0;
}

std::vector<Token> Lex(std::string_view s) {
    std::vector<Token> tokens;
    int line = 1;
    size_t at = 0;
    while (at < s.size()) {
        bool kept = true;
        bool name = false;
        size_t size = 0;
        if (IsSpace(s[at])) {
            size = Skip(s, at, IsSpace) - at;
            kept = false;
        } else if (s.substr(at, 2) == "--") {
            size = LongBracket(s, at + 2);
            size = size != 0 ? size + 2 : std::min(s.find('\n', at), s.size()) - at;
            kept = false;
        } else if ((size = LongBracket(s, at)) != 0) {
        } else if ((s[at] == '"' || s[at] == '\'') && (size = Quoted(s, at)) != 0) {
        } else if ((size = Number(s, at)) != 0) {
        } else if (IsNameStart(s[at])) {
            size = Skip(s, at, [](char c) { return IsNameStart(c) || IsDigit(c); }) - at;
            name = true;
        } else {
            size = Operator(s, at);
        }
        if (size == 0) {
            ++at;
            continue;
        }
        const std::string_view text = s.substr(at, size);
        if (kept) {
            tokens.push_back({text, line, name});
        }
        line += static_cast<int>(std::ranges::count(text, '\n'));
        at += size;
    }
    return tokens;
}

// The tokens of Init.lua's "function wait(" to its "end", as the generator's block walk finds them.
std::optional<std::pair<size_t, size_t>> WaitFunction(const std::vector<Token>& tokens) {
    size_t head = 0;
    while (head + 2 < tokens.size() &&
           !(tokens[head].text == "function" && tokens[head + 1].text == "wait" &&
             tokens[head + 2].text == "(")) {
        ++head;
    }
    if (head + 2 >= tokens.size()) {
        return std::nullopt;
    }
    struct Block {
        size_t head;
        bool loop;
        bool opened;
    };
    std::vector<Block> stack;
    for (size_t i = 0; i < tokens.size(); ++i) {
        const std::string_view t = tokens[i].text;
        if (!tokens[i].name) {
            continue;
        }
        if (t == "while" || t == "for") {
            stack.push_back({i, true, false});
        } else if (t == "do" && !stack.empty() && stack.back().loop && !stack.back().opened) {
            stack.back().opened = true;
        } else if (t == "do" || t == "function" || t == "if" || t == "repeat") {
            stack.push_back({i, false, true});
        } else if ((t == "end" || t == "until") && !stack.empty()) {
            if (stack.back().head == head) {
                return std::pair{head, i};
            }
            stack.pop_back();
        }
    }
    return std::nullopt;
}

// The tokens without comments, one space apart on a line, each on its own line.
std::string Minify(const std::vector<Token>& tokens,
                   std::optional<std::pair<size_t, size_t>> drop) {
    std::string out;
    int line = 1;
    for (size_t i = 0; i < tokens.size(); ++i) {
        if (drop && i >= drop->first && i <= drop->second) {
            continue;
        }
        if (tokens[i].line != line) {
            out.append(static_cast<size_t>(tokens[i].line - line), '\n');
        } else if (!out.empty()) {
            out += ' ';
        }
        out += tokens[i].text;
        line = tokens[i].line;
    }
    return out + '\n';
}

std::optional<std::string> Rewrite(const File& file, std::string_view stock) {
    if (Hash(stock) != file.stock_hash) {
        LOG_ERROR(Loader, "GRRport: {} is not version 01.00's", file.name);
        return std::nullopt;
    }
    const std::vector<Token> tokens = Lex(stock);
    std::optional<std::pair<size_t, size_t>> drop;
    if (file.drop_wait && !(drop = WaitFunction(tokens))) {
        LOG_ERROR(Loader, "GRRport: {} has no wait()", file.name);
        return std::nullopt;
    }
    const cmrc::file code = cmrc::grrport_patches::get_filesystem().open(file.code);
    std::string text = Minify(tokens, drop) + std::string{code.begin(), code.end()};
    // A checkout that turned the code's line ends into CRLF changes nothing.
    std::erase(text, '\r');
    if (text.size() > file.size) {
        LOG_ERROR(Loader, "GRRport: the rewritten {} takes {} bytes of {}", file.name, text.size(),
                  file.size);
        return std::nullopt;
    }
    text.resize(file.size, ' ');
    if (Hash(text) != file.patched_hash) {
        LOG_ERROR(Loader, "GRRport: the rewritten {} differs from the tested one", file.name);
        return std::nullopt;
    }
    return text;
}

} // namespace

void Apply() {
    if (!GamePatches::IsEnabled(GamePatches::HighFrameRatePatch, "", false)) {
        return;
    }
    std::array<std::string, Files.size()> texts;
    for (size_t i = 0; i < Files.size(); ++i) {
        const File& file = Files[i];
        const char* const stock = reinterpret_cast<const char*>(MemoryPatcher::g_eboot_address +
                                                                file.address - ImageBase);
        std::optional<std::string> text = Rewrite(file, {stock, file.size});
        if (!text) {
            LOG_ERROR(Loader, "GRRport: the frame rate fixes leave the game's Lua as it is");
            return;
        }
        texts[i] = std::move(*text);
    }
    for (size_t i = 0; i < Files.size(); ++i) {
        std::memcpy(
            reinterpret_cast<void*>(MemoryPatcher::g_eboot_address + Files[i].address - ImageBase),
            texts[i].data(), texts[i].size());
    }
    LOG_INFO(Loader, "GRRport: the frame rate fixes rewrote the game's Lua pacing");
}

} // namespace GrrPort::FrameRateLua
