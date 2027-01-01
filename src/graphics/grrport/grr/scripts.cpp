// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <atomic>
#include <deque>
#include <optional>
#include <string>
#include <utility>

#include "common/logging/log.h"
#include "core/recompiled/recompiled.h"
#include "graphics/grrport/grr/scripts.h"
#include "graphics/grrport/hooks.h"

namespace GrrPort::Grr::Scripts {

namespace {

// luaL_loadbuffer(L, text, size, name) of the game's Lua 5.1, which every script goes through.
constexpr Hooks::Entry LoadBuffer{
    0x115ce20, 9, {0x55, 0x48, 0x89, 0xe5, 0x53, 0x48, 0x83, 0xec, 0x18}};
// lua_pushcclosure(L, function, upvalues), lua_setfield(L, index, name) and
// lua_pushboolean(L, value).
constexpr u64 PushClosure = 0x1159f00;
constexpr u64 SetField = 0x115a7c0;
constexpr u64 PushBoolean = 0x1159fb0;
constexpr s32 Globals = -10002;

using LoadBufferFunction = s32 PS4_SYSV_ABI (*)(void* lua, const char* text, u64 size,
                                                const char* name);
using PushClosureFunction = void PS4_SYSV_ABI (*)(void* lua, const void* function, s32 upvalues);
using SetFieldFunction = void PS4_SYSV_ABI (*)(void* lua, s32 index, const char* name);
using PushBooleanFunction = void PS4_SYSV_ABI (*)(void* lua, s32 value);

struct Script {
    std::string_view name;
    std::vector<Replacement> replacements;
    std::vector<Function> functions;
    std::atomic<bool> changed{false};
    std::atomic<bool> warned{false};
};

VAddr g_base = 0;
LoadBufferFunction g_load_buffer = nullptr;
// Fixed once the hook is in place.
std::deque<Script> g_scripts;

template <typename F>
F Game(u64 address) {
    return reinterpret_cast<F>(g_base + address - Hooks::CodeBase);
}

bool IsNamed(std::string_view path, std::string_view name) {
    return path.size() >= name.size() &&
           std::ranges::equal(path.substr(path.size() - name.size()), name, [](char a, char b) {
               return (a >= 'A' && a <= 'Z' ? a - 'A' + 'a' : a) == b;
           });
}

std::optional<std::string> Apply(const Script& script, std::string_view source) {
    std::string text{source};
    for (const Replacement& replacement : script.replacements) {
        size_t count = 0;
        for (size_t at = text.find(replacement.from); at != std::string::npos;
             at = text.find(replacement.from, at + replacement.to.size())) {
            text.replace(at, replacement.from.size(), replacement.to);
            count++;
        }
        if (count != replacement.count) {
            return std::nullopt;
        }
    }
    return text;
}

s32 PS4_SYSV_ABI OnLoadBuffer(void* lua, const char* text, u64 size, const char* name) {
    const std::string_view path{name != nullptr ? name : ""};
    const auto script = std::ranges::find_if(
        g_scripts, [&](const Script& candidate) { return IsNamed(path, candidate.name); });
    if (script == g_scripts.end()) {
        return Core::Recompiled::Call(g_load_buffer, lua, text, size, name);
    }
    const std::optional<std::string> changed = Apply(*script, {text, size});
    script->changed = changed.has_value();
    if (!changed) {
        if (!script->warned.exchange(true)) {
            LOG_WARNING(Loader, "GRRport: the script {} is not the expected one and stays as it is",
                        path);
        }
        return Core::Recompiled::Call(g_load_buffer, lua, text, size, name);
    }
    for (const Function& function : script->functions) {
        Core::Recompiled::Call(Game<PushClosureFunction>(PushClosure), lua,
                               reinterpret_cast<const void*>(function.run), 0);
        Core::Recompiled::Call(Game<SetFieldFunction>(SetField), lua, Globals, function.name);
    }
    return Core::Recompiled::Call(g_load_buffer, lua, changed->data(), changed->size(), name);
}

} // namespace

void Change(std::string_view script, std::vector<Replacement> replacements,
            std::vector<Function> functions) {
    Script& added = g_scripts.emplace_back();
    added.name = script;
    added.replacements = std::move(replacements);
    added.functions = std::move(functions);
}

bool Changed(std::string_view script) {
    const auto found = std::ranges::find(g_scripts, script, &Script::name);
    return found != g_scripts.end() && found->changed;
}

void Push(void* lua, bool value) {
    Core::Recompiled::Call(Game<PushBooleanFunction>(PushBoolean), lua, value ? 1 : 0);
}

void Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    g_base = module_base;
    const void* original = nullptr;
    if (Hooks::Replace(module_base, LoadBuffer, c, capacity,
                       reinterpret_cast<const void*>(&OnLoadBuffer),
                       &original) != Hooks::Result::Hooked) {
        LOG_ERROR(Loader, "GRRport: the game's scripts are not loaded by the expected code");
        return;
    }
    g_load_buffer = reinterpret_cast<LoadBufferFunction>(const_cast<void*>(original));
}

} // namespace GrrPort::Grr::Scripts
