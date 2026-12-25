// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <utility>

#include "common/logging/log.h"
#include "core/language/language.h"
#include "video_core/grrport/grr/texts.h"
#include "video_core/grrport/hooks.h"

namespace GrrPort::Grr::Texts {

namespace {

// const u8* FUN_004748d0(texts, key, language): the record of a text, or null.
constexpr Hooks::Entry FindText{0x4748d0, 6, Hooks::FramePrologue};
// The game's texts, and in them the language it shows.
constexpr u64 GameTexts = 0x22d3e88;
constexpr u64 TextsLanguage = 0x20;

// A record: its length in characters and in bytes and its count of runs, 2 bytes each, its layout,
// the text and a zero, then from the next multiple of 4 the runs.
constexpr size_t RecordHead = 8;

// void FUN_0046b7f0(float x, float y, style, key): draws a text on a screen of 960 x 544. The
// style's size and its colour and opacity after it.
constexpr u64 DrawTextAt = 0x46b7f0;
constexpr u64 DefaultStyle = 0x22d3d30;
constexpr size_t StyleBytes = 0x58;
constexpr size_t StyleSize = 0x28;

using DrawTextFunction = void PS4_SYSV_ABI (*)(float x, float y, const void* style,
                                               const char* key);
using FindTextFunction = const u8* PS4_SYSV_ABI (*)(u64 texts, const char* key, u32 language);

VAddr g_base = 0;
FindTextFunction g_find_text = nullptr;
std::vector<Source> g_sources;

template <typename T>
T Load(u64 address) {
    T value;
    std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
    return value;
}

u64 Bank() {
    return Load<u64>(g_base + GameTexts - Hooks::CodeBase);
}

// The game numbers its languages as the console does, but for its last, Latin American Spanish.
int ConsoleLanguage(u32 language) {
    return language == 19 ? 20 : static_cast<int>(language);
}

size_t RunsAt(size_t bytes) {
    return RecordHead + (bytes / 4 + 1) * 4;
}

const u8* PS4_SYSV_ABI OnFindText(u64 texts, const char* key, u32 language) {
    if (key != nullptr) {
        for (const Source source : g_sources) {
            if (const u8* const record = source(key, language)) {
                return record;
            }
        }
    }
    return g_find_text(texts, key, language);
}

} // namespace

size_t Characters(std::string_view text) {
    return static_cast<size_t>(
        std::ranges::count_if(text, [](char c) { return (static_cast<u8>(c) & 0xc0) != 0x80; }));
}

std::string_view Part(std::string_view text, size_t first, size_t count) {
    const auto byte_of = [text](size_t character) {
        size_t byte = 0;
        for (; byte < text.size(); byte++) {
            if ((static_cast<u8>(text[byte]) & 0xc0) != 0x80 && character-- == 0) {
                break;
            }
        }
        return byte;
    };
    const size_t start = byte_of(first);
    return text.substr(start, byte_of(first + count) - start);
}

Record Decode(const u8* record) {
    const u64 at = reinterpret_cast<u64>(record);
    const u16 bytes = Load<u16>(at + 2);
    Record decoded{.text{reinterpret_cast<const char*>(record + RecordHead), bytes},
                   .layout = Load<std::array<u8, 2>>(at + 6)};
    decoded.runs.resize(Load<u16>(at + 4));
    std::memcpy(decoded.runs.data(), record + RunsAt(bytes), decoded.runs.size() * sizeof(Run));
    return decoded;
}

const u8* Keep(const Record& record) {
    const std::array<u16, 3> head{static_cast<u16>(Characters(record.text)),
                                  static_cast<u16>(record.text.size()),
                                  static_cast<u16>(record.runs.size())};
    const size_t runs = RunsAt(record.text.size());
    std::vector<u8> bytes(runs + record.runs.size() * sizeof(Run));
    std::memcpy(bytes.data(), head.data(), sizeof(head));
    std::memcpy(bytes.data() + sizeof(head), record.layout.data(), sizeof(record.layout));
    std::memcpy(bytes.data() + RecordHead, record.text.data(), record.text.size());
    std::memcpy(bytes.data() + runs, record.runs.data(), record.runs.size() * sizeof(Run));
    static std::mutex mutex;
    static std::set<std::vector<u8>> kept;
    std::scoped_lock lock{mutex};
    return kept.insert(std::move(bytes)).first->data();
}

Record Plain(std::string text, const Record& like) {
    Record record{.text = std::move(text), .layout = like.layout};
    record.runs = {{1, static_cast<u16>(Characters(record.text)),
                    like.runs.empty() ? std::array<u8, 4>{} : like.runs.back().look}};
    return record;
}

std::vector<Prompt> PromptsOf(const Record& caption) {
    std::vector<Prompt> prompts;
    for (size_t i = 0; i + 1 < caption.runs.size(); i += 2) {
        const auto part = [&](const Run& run) {
            const std::string_view text =
                Part(caption.text, run.first - 1u, run.last - run.first + 1u);
            const size_t first = std::min(text.find_first_not_of(' '), text.size());
            return std::string(text.substr(first, text.find_last_not_of(' ') + 1 - first));
        };
        prompts.push_back({part(caption.runs[i]), part(caption.runs[i + 1])});
    }
    return prompts;
}

Record Caption(std::span<const Prompt> prompts, const Record& like) {
    Record caption{.layout = like.layout};
    const auto add = [&](const std::string& text, const Run& run) {
        const size_t first = Characters(caption.text) + 1;
        caption.text += text;
        caption.runs.push_back(
            {static_cast<u16>(first), static_cast<u16>(Characters(caption.text)), run.look});
    };
    for (const Prompt& prompt : prompts) {
        add(prompt.icon, like.runs[0]);
        add(" " + prompt.label + (&prompt != &prompts.back() ? "  " : ""), like.runs[1]);
    }
    return caption;
}

std::string LabelOf(const char* key, std::string_view icon, u32 language) {
    const u8* const caption = Own(key, language);
    if (caption == nullptr) {
        return {};
    }
    const std::vector<Prompt> prompts = PromptsOf(Decode(caption));
    const auto found = std::ranges::find(prompts, icon, &Prompt::icon);
    return found != prompts.end() ? found->label : std::string{};
}

void Draw(float x, float y, float size, const std::array<float, 4>& colour,
          const std::string& key) {
    const auto at = [](u64 address) { return g_base + address - Hooks::CodeBase; };
    std::array<u8, StyleBytes> style;
    std::memcpy(style.data(), reinterpret_cast<const void*>(at(DefaultStyle)), style.size());
    std::memcpy(style.data() + StyleSize, &size, sizeof(size));
    std::memcpy(style.data() + StyleSize + sizeof(size), colour.data(), sizeof(colour));
    reinterpret_cast<DrawTextFunction>(at(DrawTextAt))(x, y * 544.0f / 540.0f, style.data(),
                                                       key.c_str());
}

void Add(Source source) {
    g_sources.push_back(source);
}

const u8* Own(const char* key, u32 language) {
    return g_find_text(Bank(), key, language);
}

u32 Shown() {
    const u64 texts = Bank();
    return texts != 0 ? Load<u32>(texts + TextsLanguage) : 1;
}

std::string Say(std::string_view english, u32 language) {
    static std::mutex mutex;
    static std::map<std::pair<u32, std::string>, std::string> said;
    std::scoped_lock lock{mutex};
    const auto [found, added] = said.try_emplace({language, std::string(english)});
    if (added) {
        found->second = Language::TextIn(ConsoleLanguage(language), english);
    }
    return found->second;
}

bool Install(VAddr module_base, Xbyak::CodeGenerator& c, size_t capacity) {
    g_base = module_base;
    const void* original = nullptr;
    if (Hooks::Replace(module_base, FindText, c, capacity,
                       reinterpret_cast<const void*>(&OnFindText),
                       &original) != Hooks::Result::Hooked) {
        LOG_ERROR(Loader, "GRRport: the game's texts are not found by the expected code");
        return false;
    }
    g_find_text = reinterpret_cast<FindTextFunction>(const_cast<void*>(original));
    return true;
}

} // namespace GrrPort::Grr::Texts
