// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <ranges>
#include <set>
#include <thread>
#include <unordered_map>
#include <utility>
#include <fmt/format.h>

#include "common/logging/log.h"
#include "core/language/language.h"
#include "core/prompt_packs/prompt_packs.h"
#include "core/recompiled/recompiled.h"
#include "graphics/grrport/grr/texts.h"
#include "graphics/grrport/hooks.h"

namespace GrrPort::Grr::Texts {

namespace {

// const u8* FUN_004748d0(texts, key, language): the record of a text, or null.
constexpr Hooks::Entry FindText{0x4748d0, 6, Hooks::FramePrologue};
// The game's texts, and in them the language it shows.
constexpr u64 GameTexts = 0x22d3e88;
constexpr u64 TextsLanguage = 0x20;

// The languages' names in the names of their files, txb/<bank>_<language>.txb, and the banks whose
// texts have button prompts. A file: at BankCount the count of its texts, from BankKeys the hashes
// of their keys in ascending order, then as many offsets of their records from the offsets' end.
constexpr u64 LanguageNames = 0x1aca0e0;
constexpr std::array<const char*, 4> Banks{"ui_datafile1", "ingame_ep_datafile1",
                                           "ingame_cm_datafile1", "missionlog_datafile1"};
constexpr size_t BankCount = 0xc;
constexpr size_t BankKeys = 0x10;

// A record: its length in characters and in bytes and its count of runs, 2 bytes each, its layout,
// the text and a zero, then from the next multiple of 4 the runs.
constexpr size_t RecordHead = 8;
// The fonts, by their numbers in a run's look, that have the buttons.
constexpr std::array<u8, 2> ButtonFonts{3, 6};

// void FUN_0046b7f0(float x, float y, style, key): draws a text on a screen of 960 x 544. The
// style's size and its colour and opacity after it.
constexpr u64 DrawTextAt = 0x46b7f0;
constexpr u64 DefaultStyle = 0x22d3d30;
constexpr size_t StyleBytes = 0x58;
constexpr size_t StyleSize = 0x28;
// The width of the outline, which the pictures of the characters keep free around them.
constexpr size_t StyleOutline = 0x3c;
constexpr size_t StyleOutlineStrength = 0x4c;
// The layer, by the numbers the scripts have for them: kLayerNormal is 0, kLayerFront this.
constexpr size_t StyleLayer = 0x50;
constexpr u32 LayerFront = 2;

// void FUN_0125c4a0(picture, text, style, flags): makes the picture of a text's characters. The
// byte at PictureMark is unused.
constexpr Hooks::Entry MakePicture{0x125c4a0, 6, Hooks::FramePrologue};
constexpr u64 PictureMark = 0x45;
// The text's runs, which a picture keeps only until it is made.
constexpr u64 StyleRunCount = 0x18;
constexpr u64 StyleRuns = 0x20;
// void FUN_0125c1c0(where, pictures, entry): leaves a picture, in the entry, to the thread that
// frees them once no frame draws them.
constexpr Hooks::Entry DropPicture{0x125c1c0, 6, Hooks::FramePrologue};
constexpr u64 DroppedPicture = 0x8;
// void FUN_005ac8e0(drawn, page): draws one of a page's items, a text, whose picture is made once,
// when the page is or when it gets another key. The item, in the page's array of them: its class,
// whose kind is TextKind, and the text's own object, with its picture, its style or null, and its
// key.
constexpr Hooks::Entry DrawPageText{0x5ac8e0, 6, Hooks::FramePrologue};
constexpr u64 DrawnItem = 0x14;
constexpr u32 ItemBytes = 0xa0;
constexpr u64 ItemClass = 0x8;
constexpr u64 ClassKind = 0x10;
constexpr u32 TextKind = 1;
constexpr u64 ItemText = 0x98;
constexpr u64 TextPicture = 0x10;
constexpr u64 TextStyle = 0x40;
constexpr u64 TextKey = 0x70;
// Frees a text's picture once no frame draws it (FUN_0046f9c0), and makes the picture of a key's
// text, in the default style (FUN_0046fba0) or in another (FUN_0046fb20), with PageMargin.
constexpr u64 FreePicture = 0x46f9c0;
constexpr u64 PictureOf = 0x46fba0;
constexpr u64 StyledPictureOf = 0x46fb20;
constexpr float PageMargin = 6.0f;

// u64 FUN_0046fd30(text's picture, found): what a draw of a text asks for its picture's texture: 2
// with it, 1 while the picture is made, which such a call only takes a step further, or 0 without
// one. The job that makes the next step, null once it is done.
constexpr Hooks::Entry FindPicture{0x46fd30, 6, Hooks::FramePrologue};
constexpr u64 PictureJob = 0x8;
constexpr u64 BeingMade = 1;

// void FUN_0057f800(): draws the captions at the bottom of the screen, which wait in Captions, each
// with the runs of its style and its text.
constexpr Hooks::Entry DrawCaptions{0x57f800, 6, Hooks::FramePrologue};
constexpr u64 Captions = 0x22d6480;
constexpr u64 CaptionCount = 8;
constexpr u64 CaptionRunCount = 0x28;
constexpr u64 CaptionRuns = 0x30;
constexpr u64 CaptionText = 0x68;
// The allocator that has the runs (FUN_005ef0e0).
constexpr u64 AllocatorOf = 0x5ef0e0;
constexpr u32 CaptionMemory = 0x300;

// A string of the game: its characters, there themselves in a room of at most 15, else a pointer
// to them; and what sets one (FUN_0125d620).
constexpr u64 StringBytes = 0x8;
constexpr u64 StringRoom = 0x20;
constexpr u64 AssignString = 0x125d620;

using DrawTextFunction = void PS4_SYSV_ABI (*)(float x, float y, const void* style,
                                               const char* key);
using FindTextFunction = const u8* PS4_SYSV_ABI (*)(u64 texts, const char* key, u32 language);
using FindPictureFunction = u64 PS4_SYSV_ABI (*)(u64* text_picture, u64* found);

VAddr g_base = 0;
FindTextFunction g_find_text = nullptr;
FindPictureFunction g_find_picture = nullptr;
// How many texts the port has drawn itself.
std::atomic<u32> g_own_texts{0};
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

std::vector<u8> Encode(const Record& record) {
    const std::array<u16, 3> head{static_cast<u16>(Characters(record.text)),
                                  static_cast<u16>(record.text.size()),
                                  static_cast<u16>(record.runs.size())};
    const size_t runs = RunsAt(record.text.size());
    std::vector<u8> bytes(runs + record.runs.size() * sizeof(Run));
    std::memcpy(bytes.data(), head.data(), sizeof(head));
    std::memcpy(bytes.data() + sizeof(head), record.layout.data(), sizeof(record.layout));
    std::memcpy(bytes.data() + RecordHead, record.text.data(), record.text.size());
    std::memcpy(bytes.data() + runs, record.runs.data(), record.runs.size() * sizeof(Run));
    return bytes;
}

bool HasButtons(const Run& run) {
    return std::ranges::contains(ButtonFonts, run.look[1]);
}

bool HasPrompt(std::span<const Run> runs) {
    return std::ranges::any_of(runs, &HasButtons);
}

// The runs with buttons of the texts that have some, by the texture object of their picture. Their
// count spares the draws the lock.
std::mutex g_buttons_mutex;
std::unordered_map<u64, std::vector<Run>> g_buttons;
std::atomic<size_t> g_button_count{0};

// The game keeps the texts it has drawn by what they say and by their runs, whose last byte it does
// not read. It tells the prompts of one layout from another's, whose font may use the same
// characters. A text without prompts stays the one it has drawn.
void Mark(Record& record, u8 prompts) {
    if (!HasPrompt(record.runs)) {
        return;
    }
    for (Run& run : record.runs) {
        run.look[3] = prompts;
    }
}

// The hash the game finds a key by, FNV-1a.
u32 HashOf(std::string_view key) {
    u32 hash = 0x811c9dc5;
    for (const char c : key) {
        hash = (hash ^ static_cast<u8>(c)) * 0x1000193;
    }
    return hash;
}

// The texts of a layout's file, in the order of their keys' hashes.
struct BankFile {
    BankFile(const PromptPacks::Prompts& prompts, const char* bank, const char* language) {
        const auto file = prompts.File(fmt::format("txb/{}_{}.txb", bank, language));
        if (!file.empty()) {
            keys = reinterpret_cast<u64>(file.data()) + BankKeys;
            count = Load<u32>(keys - BankKeys + BankCount);
        }
    }
    u32 Key(u32 i) const {
        return Load<u32>(keys + i * sizeof(u32));
    }
    const u8* Text(u32 i) const {
        const u64 offsets = keys + count * sizeof(u32);
        return reinterpret_cast<const u8*>(offsets + count * sizeof(u32) +
                                           Load<u32>(offsets + i * sizeof(u32)));
    }

    u64 keys = 0;
    u32 count = 0;
};

// The text of a key with a layout's prompts, as its file has it.
std::optional<Record> InFiles(const PromptPacks::Prompts& prompts, u32 hash, const char* language) {
    for (const char* const bank : Banks) {
        const BankFile file{prompts, bank, language};
        const auto indices = std::views::iota(0u, file.count);
        const auto found =
            std::ranges::lower_bound(indices, hash, {}, [&](u32 i) { return file.Key(i); });
        if (found != indices.end() && file.Key(*found) == hash) {
            return Decode(file.Text(*found));
        }
    }
    return std::nullopt;
}

// The hash of the key that has a text. The few texts that several keys have say the same with
// another layout's prompts too.
std::optional<u32> KeyOf(const PromptPacks::Prompts& prompts, const Record& text,
                         const char* language) {
    for (const char* const bank : Banks) {
        const BankFile file{prompts, bank, language};
        for (u32 i = 0; i < file.count; i++) {
            const u8* const record = file.Text(i);
            const u64 at = reinterpret_cast<u64>(record);
            if (Load<u16>(at + 2) == text.text.size() && Load<u16>(at + 4) == text.runs.size() &&
                std::memcmp(record + RecordHead, text.text.data(), text.text.size()) == 0) {
                return file.Key(i);
            }
        }
    }
    return std::nullopt;
}

// A text with the changes the game made to the one before it: the alignment, and a colour or font
// in all the runs that have it.
Record Changed(const Record& before, const Record& now, Record next) {
    if (now.layout[0] != before.layout[0]) {
        next.layout[0] = now.layout[0];
    }
    const size_t runs = std::min(before.runs.size(), now.runs.size());
    for (Run& run : next.runs) {
        for (const size_t part : {0, 1}) {
            for (size_t i = 0; i < runs; i++) {
                if (before.runs[i].look[part] == run.look[part]) {
                    run.look[part] = now.runs[i].look[part];
                    break;
                }
            }
        }
    }
    return next;
}

u64 IdOf(std::string_view key, u32 language) {
    return u64{language} << 32 | HashOf(key);
}

const char* NameOf(u32 language) {
    return Load<const char*>(g_base + LanguageNames - Hooks::CodeBase + language * sizeof(u64));
}

// The game's record of a key, own, as its file has it with the prompts shown now. One that is not
// from the files with prompts stays as it is.
const u8* WithPrompts(const char* key, u32 language, const u8* own) {
    const PromptPacks::Prompts* const prompts = PromptPacks::Shown();
    if (prompts == nullptr || own == nullptr) {
        return own;
    }
    struct Text {
        const PromptPacks::Prompts* prompts = nullptr;
        const u8* record = nullptr;
    };
    static std::mutex mutex;
    static std::unordered_map<u64, Text> texts;
    std::scoped_lock lock{mutex};
    Text& text = texts[IdOf(key, language)];
    if (text.prompts != prompts) {
        const Record now = Decode(own);
        const char* const name = NameOf(language);
        const auto started = InFiles(*PromptPacks::Of(0), HashOf(key), name);
        text = {prompts, Keep(started && started->text == now.text
                                  ? InFiles(*prompts, HashOf(key), name).value_or(now)
                                  : now)};
    }
    return text.record;
}

// What the game gets for a key whose record is made: a copy, which stays at its address while made
// does. The game changes its records in place, and a copy takes over the changes of the one before.
// own is the game's own record if that came before the first copy.
const u8* Copy(u64 id, const u8* made, const u8* own, const char* language) {
    struct Text {
        const u8* made = nullptr;
        const u8* record = nullptr;
        // The record before the game changed it.
        Record before;
        std::unordered_map<const u8*, std::vector<u8>> copies;
    };
    static std::mutex mutex;
    static std::array<std::unordered_map<u64, Text>, 2> texts;
    std::scoped_lock lock{mutex};
    const auto [found, added] = texts[own != nullptr ? 1 : 0].try_emplace(id);
    Text& text = found->second;
    if (added && own != nullptr) {
        text.record = own;
        text.before =
            InFiles(*PromptPacks::Of(0), static_cast<u32>(id), language).value_or(Decode(own));
    }
    if (text.made == made) {
        return text.record;
    }
    const Record next = Decode(made);
    const std::vector<u8> bytes =
        Encode(text.record != nullptr ? Changed(text.before, Decode(text.record), next) : next);
    std::vector<u8>& kept = text.copies.try_emplace(made, bytes).first->second;
    std::ranges::copy(bytes, kept.begin());
    text.made = made;
    text.before = next;
    text.record = kept.data();
    return text.record;
}

// The number of the prompts shown at this thread's last lookup.
thread_local u8 g_found = 0;

const u8* PS4_SYSV_ABI OnFindText(u64 texts, const char* key, u32 language) {
    const PromptPacks::Prompts* const prompts = PromptPacks::Shown();
    g_found = prompts != nullptr ? prompts->number : u8{0};
    if (key != nullptr) {
        for (const Source source : g_sources) {
            if (const u8* const record = source(key, language)) {
                return Copy(IdOf(key, language), record, nullptr, nullptr);
            }
        }
    }
    const u8* const own = Core::Recompiled::Call(g_find_text, texts, key, language);
    if (own == nullptr || key == nullptr || prompts == nullptr) {
        return own;
    }
    return Copy(IdOf(key, language), WithPrompts(key, language, own), own, NameOf(language));
}

// The characters of a string of the game.
const char* StringAt(u64 address) {
    return Load<u64>(address + StringRoom) > 0xf
               ? Load<const char*>(address + StringBytes)
               : reinterpret_cast<const char*>(address + StringBytes);
}

// Marks a picture with the prompts of the text it is made of, which the game has just looked up,
// and keeps where the text has buttons.
void PS4_SYSV_ABI OnMakePicture(u32, const Hooks::Arguments* arguments, u64) {
    *reinterpret_cast<u8*>(arguments->rdi + PictureMark) = g_found;
    const auto* const runs = Load<const Run*>(arguments->rdx + StyleRuns);
    const std::span text{runs, runs != nullptr ? Load<u32>(arguments->rdx + StyleRunCount) : 0};
    if (HasPrompt(text)) {
        std::vector<Run> buttons;
        std::ranges::copy_if(text, std::back_inserter(buttons), &HasButtons);
        std::scoped_lock lock{g_buttons_mutex};
        g_buttons.insert_or_assign(arguments->rdi + PictureTexture, std::move(buttons));
        g_button_count = g_buttons.size();
    }
}

void PS4_SYSV_ABI OnDropPicture(u32, const Hooks::Registers* registers, u64) {
    if (g_button_count != 0) {
        std::scoped_lock lock{g_buttons_mutex};
        g_buttons.erase(Load<u64>(registers->rdx + DroppedPicture) + PictureTexture);
        g_button_count = g_buttons.size();
    }
}

// Gives the captions in the game's queue the prompts shown now. It holds a caption's text and runs
// themselves, not its key.
void PS4_SYSV_ABI OnDrawCaptions(u32, const Hooks::Registers*, u64) {
    const PromptPacks::Prompts* const prompts = PromptPacks::Shown();
    if (prompts == nullptr) {
        return;
    }
    const auto at = [](u64 address) { return g_base + address - Hooks::CodeBase; };
    for (u64 i = 0; i < CaptionCount; i++) {
        const u64 caption = Load<u64>(at(Captions) + i * sizeof(u64));
        if (caption == 0 || Load<u32>(caption + CaptionRunCount) == 0) {
            continue;
        }
        const u64 runs = Load<u64>(caption + CaptionRuns);
        const u8 number = Load<Run>(runs).look[3];
        const std::span shown{reinterpret_cast<const Run*>(runs),
                              Load<u32>(caption + CaptionRunCount)};
        if (number == prompts->number || !HasPrompt(shown)) {
            continue;
        }
        Record now{.text = StringAt(caption + CaptionText), .runs{shown.begin(), shown.end()}};
        const PromptPacks::Prompts* const made = PromptPacks::Of(number);
        const char* const language = NameOf(Shown());
        const auto hash = made != nullptr ? KeyOf(*made, now, language) : std::nullopt;
        Record next = now;
        if (const auto other = hash ? InFiles(*prompts, *hash, language) : std::nullopt) {
            const Record before = *InFiles(*made, *hash, language);
            now.layout = before.layout;
            next = Changed(before, now, *other);
        }
        Mark(next, prompts->number);
        // An allocator: what its functions get first, and the functions.
        const auto* const memory = reinterpret_cast<const u64*>(Core::Recompiled::Call(
            reinterpret_cast<u64 PS4_SYSV_ABI (*)(u32)>(at(AllocatorOf)), CaptionMemory));
        const u64 bytes = next.runs.size() * sizeof(Run);
        const u64 room = Core::Recompiled::Call(
            reinterpret_cast<u64 PS4_SYSV_ABI (*)(u64, u64)>(memory[1]), memory[0], bytes);
        std::memcpy(reinterpret_cast<void*>(room), next.runs.data(), bytes);
        *reinterpret_cast<u64*>(caption + CaptionRuns) = room;
        *reinterpret_cast<u32*>(caption + CaptionRunCount) = static_cast<u32>(next.runs.size());
        Core::Recompiled::Call(reinterpret_cast<void PS4_SYSV_ABI (*)(u64, u64)>(memory[4]),
                               memory[0], runs);
        Core::Recompiled::Call(
            reinterpret_cast<void PS4_SYSV_ABI (*)(u64, const char*)>(at(AssignString)),
            caption + CaptionText, next.text.c_str());
    }
}

// A page's text whose picture has other prompts than those shown now gets a new one.
void PS4_SYSV_ABI OnDrawPageText(u32, const Hooks::Registers* registers, u64) {
    const PromptPacks::Prompts* const prompts = PromptPacks::Shown();
    if (prompts == nullptr) {
        return;
    }
    const u64 item = Load<u64>(registers->rsi) +
                     Load<u32>(Load<u64>(registers->rdi) + DrawnItem) * u64{ItemBytes};
    if (Load<u32>(Load<u64>(item + ItemClass) + ClassKind) != TextKind) {
        return;
    }
    const u64 text = Load<u64>(item + ItemText);
    const u64 picture = Load<u64>(text + TextPicture);
    if (picture == 0 || Load<u8>(picture + PictureMark) == prompts->number) {
        return;
    }
    const char* const key = StringAt(text + TextKey);
    const u64 style = Load<u64>(text + TextStyle);
    const u8* const record = OnFindText(Bank(), key, Shown());
    // A few texts without a prompt have other words for another device.
    const auto words = [&](const PromptPacks::Prompts* made) {
        const auto found =
            made != nullptr ? InFiles(*made, HashOf(key), NameOf(Shown())) : std::nullopt;
        return found ? found->text : std::string{};
    };
    if (record == nullptr ||
        (!HasPrompt(Decode(record).runs) &&
         words(PromptPacks::Of(Load<u8>(picture + PictureMark))) == words(prompts))) {
        *reinterpret_cast<u8*>(picture + PictureMark) = prompts->number;
        return;
    }
    const auto at = [](u64 address) { return g_base + address - Hooks::CodeBase; };
    Core::Recompiled::Call(reinterpret_cast<void PS4_SYSV_ABI (*)(u64)>(at(FreePicture)),
                           text + TextPicture);
    if (style == 0) {
        Core::Recompiled::Call(
            reinterpret_cast<void PS4_SYSV_ABI (*)(u64, const char*)>(at(PictureOf)),
            text + TextPicture, key);
        return;
    }
    // As the game does it.
    float& margin = *reinterpret_cast<float*>(style + StyleOutline);
    const float before = std::exchange(margin, PageMargin);
    Core::Recompiled::Call(
        reinterpret_cast<void PS4_SYSV_ABI (*)(u64, const char*, u64)>(at(StyledPictureOf)),
        text + TextPicture, key, style);
    margin = before;
}

// The game leaves a text out until its picture is made, for two frames or more. That would take all
// texts with prompts when the prompts change, and on the port's own settings page each value that
// does. So the draw waits for theirs, for as long as a slow frame in all: another job may keep the
// thread that makes them.
u64 PS4_SYSV_ABI OnFindPicture(u64* text_picture, u64* found) {
    using Clock = std::chrono::steady_clock;
    constexpr std::chrono::milliseconds Longest{20};
    thread_local const PromptPacks::Prompts* prompts = nullptr;
    thread_local u32 own_texts = 0;
    thread_local Clock::duration left{};
    const PromptPacks::Prompts* const shown = PromptPacks::Shown();
    const u32 drawn = g_own_texts;
    if (shown != prompts || drawn != own_texts) {
        prompts = shown;
        own_texts = drawn;
        left = Longest;
    }
    u64 state = Core::Recompiled::Call(g_find_picture, text_picture, found);
    if (state != BeingMade || left <= Clock::duration::zero()) {
        return state;
    }
    const auto start = Clock::now();
    while (state == BeingMade && Clock::now() - start < left) {
        // A step taken before the last one's job has ended would lose the next one's.
        const u64 picture = std::atomic_ref{*text_picture}.load();
        if (picture != 0 &&
            std::atomic_ref{*reinterpret_cast<u64*>(picture + PictureJob)}.load() != 0) {
            std::this_thread::yield();
            continue;
        }
        state = Core::Recompiled::Call(g_find_picture, text_picture, found);
    }
    left -= Clock::now() - start;
    return state;
}

} // namespace

std::vector<Run> ButtonsOf(u64 texture) {
    if (g_button_count == 0) {
        return {};
    }
    std::scoped_lock lock{g_buttons_mutex};
    const auto found = g_buttons.find(texture);
    return found != g_buttons.end() ? found->second : std::vector<Run>{};
}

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

const u8* Keep(Record record) {
    const PromptPacks::Prompts* const prompts = PromptPacks::Shown();
    Mark(record, prompts != nullptr ? prompts->number : 0);
    static std::mutex mutex;
    static std::set<std::vector<u8>> kept;
    std::scoped_lock lock{mutex};
    return kept.insert(Encode(record)).first->data();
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

void Draw(float x, float y, float size, const std::array<float, 4>& colour, const std::string& key,
          bool outlined, bool front) {
    const auto at = [](u64 address) { return g_base + address - Hooks::CodeBase; };
    std::array<u8, StyleBytes> style;
    std::memcpy(style.data(), reinterpret_cast<const void*>(at(DefaultStyle)), style.size());
    std::memcpy(style.data() + StyleSize, &size, sizeof(size));
    std::memcpy(style.data() + StyleSize + sizeof(size), colour.data(), sizeof(colour));
    if (!outlined) {
        constexpr float None = 0.0f;
        std::memcpy(style.data() + StyleOutline, &None, sizeof(None));
        std::memcpy(style.data() + StyleOutlineStrength, &None, sizeof(None));
    }
    if (front) {
        std::memcpy(style.data() + StyleLayer, &LayerFront, sizeof(LayerFront));
    }
    g_own_texts++;
    Core::Recompiled::Call(reinterpret_cast<DrawTextFunction>(at(DrawTextAt)), x,
                           y * 544.0f / 540.0f, style.data(), key.c_str());
}

void Add(Source source) {
    g_sources.push_back(source);
}

const u8* Own(const char* key, u32 language) {
    return WithPrompts(key, language, Core::Recompiled::Call(g_find_text, Bank(), key, language));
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
    if (Hooks::Replace(module_base, FindPicture, c, capacity,
                       reinterpret_cast<const void*>(&OnFindPicture),
                       &original) != Hooks::Result::Hooked) {
        LOG_ERROR(Loader, "GRRport: the texts' pictures are not found by the expected code: texts "
                          "blink when the button prompts change");
    }
    g_find_picture = reinterpret_cast<FindPictureFunction>(const_cast<void*>(original));
    if (Hooks::ObserveReturn(module_base, MakePicture, c, capacity, &OnMakePicture, 0) !=
            Hooks::Result::Hooked ||
        Hooks::ObserveEntry(module_base, DropPicture, c, capacity, &OnDropPicture, 0) !=
            Hooks::Result::Hooked ||
        Hooks::ObserveEntry(module_base, DrawPageText, c, capacity, &OnDrawPageText, 0) !=
            Hooks::Result::Hooked ||
        Hooks::ObserveEntry(module_base, DrawCaptions, c, capacity, &OnDrawCaptions, 0) !=
            Hooks::Result::Hooked) {
        LOG_ERROR(Loader, "GRRport: the pages' texts and captions are not the expected code: they "
                          "keep the button prompts they had when they appeared");
    }
    return true;
}

} // namespace GrrPort::Grr::Texts
