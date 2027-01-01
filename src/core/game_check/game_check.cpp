// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cerrno>
#include <functional>
#include <iterator>
#include <string>
#include <utility>
#include <vector>
#include <SDL3/SDL_messagebox.h>
#include <cmrc/cmrc.hpp>
#include <fmt/format.h>

#include "common/gravity_rush.h"
#include "common/logging/log.h"
#include "common/path_util.h"
#include "core/file_format/npbind.h"
#include "core/file_format/psf.h"
#include "core/file_sys/fs.h"
#include "core/file_sys/ifile.h"
#include "core/game_check/dump_check.h"
#include "core/game_check/game_check.h"
#include "core/language/language.h"
#include "core/loader/elf.h"
#include "core/port_settings.h"

#ifdef _WIN32
#include <windows.h>
// windows.h first
#include "launcher/launcher.h"
#else
#include <fcntl.h>
#include <sys/file.h>
#ifndef __ANDROID__
#include "launcher/launcher.h"
#endif
#endif

CMRC_DECLARE(grrport_patches);

namespace GrrPort::GameCheck {

namespace {

using Core::FileSys::IBackend;

constexpr const char* PatchFile = "src/resources/patches/GravityRushRemastered-Orbis.xml";

constexpr std::array UpdateSuffixes{"-patch", "-UPDATE"};

constexpr std::string_view ParamSfo = "sce_sys/param.sfo";
// A part of the game that an update does not hold whole, as its archive or extracted.
constexpr std::string_view FirstArchive = "arc/arc_0_ep_0_0.psarc";
constexpr std::string_view GameFolder = "xml";
constexpr std::string_view NpBind = "sce_sys/npbind.dat";

constexpr std::string_view PkgNote =
    "If your game dump is in .pkg format, please extract it beforehand.";

// Set by Find before anything reads it.
std::string g_title_id;
std::string g_version;
bool g_loose_files = false;
// The roots of the game Find found, the update's first.
std::vector<std::filesystem::path> g_roots;

// English text with fmt's {} markers in the player's language, filled in. A translation that does
// not take the values falls back to the English.
template <typename... Args>
std::string Say(std::string_view english, const Args&... args) {
    try {
        return fmt::format(fmt::runtime(Language::Text(english)), args...);
    } catch (const fmt::format_error&) {
        return fmt::format(fmt::runtime(english), args...);
    }
}

void Tell(const std::string& text) {
    LOG_ERROR(Loader, "GRRport: {}", text);
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Gravity Rush Remastered", text.c_str(),
                             nullptr);
}

void Warn(const std::string& text) {
    LOG_WARNING(Loader, "GRRport: {}", text);
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_WARNING, "Gravity Rush Remastered", text.c_str(),
                             nullptr);
}

std::optional<std::string> AppVersion(IBackend& files) {
    const std::optional<std::vector<u8>> bytes = files.ReadFile(ParamSfo);
    PSF psf;
    if (!bytes || !psf.Open(*bytes)) {
        return std::nullopt;
    }
    const std::optional<std::string_view> version = psf.GetString("APP_VER");
    return version ? std::optional<std::string>{*version} : std::nullopt;
}

bool IsThisGame(IBackend& files) {
    const std::optional<std::vector<u8>> bytes = files.ReadFile("sce_sys/param.sfo");
    PSF psf;
    if (!bytes || !psf.Open(*bytes)) {
        return false;
    }
    const std::string_view content = psf.GetString("CONTENT_ID").value_or("");
    const std::string_view title = psf.GetString("TITLE_ID").value_or("");
    return std::ranges::any_of(Common::GravityRushRemasteredSerials, [&](std::string_view serial) {
        return title == serial || content.find(serial) != content.npos;
    });
}

// The title ID the loader takes from the param.sfo, or nothing for a file that does not read.
std::string TitleIdOf(IBackend& files) {
    const std::optional<std::vector<u8>> bytes = files.ReadFile(ParamSfo);
    PSF psf;
    if (!bytes || !psf.Open(*bytes)) {
        return {};
    }
    const std::string_view content = psf.GetString("CONTENT_ID").value_or("");
    return std::string{content.size() >= 16 ? content.substr(7, 9)
                                            : psf.GetString("TITLE_ID").value_or("")};
}

// A folder or archive's own name, as the player sees it.
std::string NameOf(const std::filesystem::path& root) {
    return Common::FS::PathToUTF8String(root.filename());
}

std::string NoGame(const std::filesystem::path& folder) {
    std::string text =
        Say("No CUSAXXXXX folder or .zar archive found in\n{}\n\nPut Gravity Rush Remastered "
            "beside Gravity Rush Remastered\xE2\x84\xA2"
            ".exe as a folder or a .zar archive named by its title ID, for example CUSA01130 "
            "or CUSA01130.zar. An update goes beside it as CUSA01130-patch, or copied over "
            "the game.\n\n{}",
            Common::FS::PathToUTF8String(folder), Language::Text(PkgNote));
#ifdef __linux__
    constexpr std::string_view Windows = "\xE2\x84\xA2.exe";
    if (const auto at = text.find(Windows); at != std::string::npos) {
        text.replace(at, Windows.size(), "\xE2\x84\xA2.AppImage");
    }
#endif
    return text;
}

// The game takes its trophy list's ID from npbind.dat, the update's over the game's. A missing or
// unreadable one fails the game's trophy setup for the whole run, so the player is warned.
void CheckTrophyIds(IBackend& game, IBackend* update, const std::string& game_name,
                    const std::string& update_name) {
    const auto holds = [](IBackend* files) {
        return files != nullptr && files->Exists(NpBind) && !files->IsDirectory(NpBind);
    };
    IBackend* const files = holds(update) ? update : holds(&game) ? &game : nullptr;
    if (files == nullptr) {
        Warn(Say("No sce_sys\\npbind.dat found in:\n{}\n\nYou will not be able to earn trophies. "
                 "Please dump the game and the update again.",
                 update != nullptr ? update_name + '\n' + game_name : game_name));
        return;
    }
    const std::optional<std::vector<u8>> bytes = files->ReadFile(NpBind);
    NPBindFile npbind;
    if (!bytes || !npbind.Load(std::span<const u8>{*bytes}) || npbind.GetNpCommIds().empty()) {
        Warn(Say("sce_sys\\npbind.dat in {} is corrupted. You will not be able to earn trophies. "
                 "Please dump the game and the update again.",
                 files == update ? update_name : game_name));
    }
}

std::optional<Game> Check(const std::string& id, const std::optional<std::filesystem::path>& root,
                          const std::optional<std::filesystem::path>& update_root) {
    // The names the folders have, or those the messages suggest for the missing one.
    const std::string game_name = root ? NameOf(*root) : id;
    const std::string update_name = update_root ? NameOf(*update_root) : id + "-patch";
    if (!root) {
        Tell(Say("No {} folder found beside {}. GRRport needs the game as well as its update: "
                 "put the game beside it as {}, or copy the update over the game folder.\n\n{}",
                 id, update_name, id, Language::Text(PkgNote)));
        return std::nullopt;
    }
    const std::unique_ptr<IBackend> game = Core::FileSys::OpenGameBackend(*root);
    const std::unique_ptr<IBackend> update =
        update_root ? Core::FileSys::OpenGameBackend(*update_root) : nullptr;
    if (game == nullptr || (update_root && update == nullptr)) {
        Tell(Say("{} cannot be opened. Your game files may be corrupted.",
                 update_root && update == nullptr ? update_name : game_name));
        return std::nullopt;
    }
    if (!game->Exists(ParamSfo) || (update != nullptr && !update->Exists(ParamSfo))) {
        Tell(Say("{} has no sce_sys\\param.sfo directly inside it, so GRRport cannot use it. If "
                 "its files are one folder deeper, move them up a level.\n\n{}",
                 game->Exists(ParamSfo) ? update_name : game_name, Language::Text(PkgNote)));
        return std::nullopt;
    }
    if (!(update != nullptr && update->Exists("eboot.bin")) && !game->Exists("eboot.bin")) {
        Tell(Say("No eboot.bin found. Your game files may be corrupted."));
        return std::nullopt;
    }

    std::unique_ptr<Core::FileSys::IFile> program =
        update != nullptr ? update->Open("eboot.bin", Common::FS::FileAccessMode::Read) : nullptr;
    if (program == nullptr) {
        program = game->Open("eboot.bin", Common::FS::FileAccessMode::Read);
    }
    Core::Loader::Elf elf;
    elf.Open(std::move(program));
    if (!elf.IsElfFile()) {
        Tell(Say("{} cannot be opened. Your game files may be corrupted.", "eboot.bin"));
        return std::nullopt;
    }

    // The loader takes the title ID from param.sfo, and the hooks fit only this game.
    const std::unique_ptr<IBackend>& started =
        update != nullptr && update->Exists("sce_sys/param.sfo") ? update : game;
    if (!IsThisGame(*started)) {
        Tell(Say("The file sce_sys/param.sfo in {} is missing, damaged or from another game. Dump "
                 "Gravity Rush Remastered again.",
                 started == game ? game_name : update_name));
        return std::nullopt;
    }

    // Without an update beside the game, an update copied over it shows in its version.
    const std::optional<std::string> version = AppVersion(update != nullptr ? *update : *game);
    g_title_id = id;
    g_version = version.value_or("");
    g_roots.clear();
    if (update_root) {
        g_roots.push_back(*update_root);
    }
    g_roots.push_back(*root);
    // The mounts read the update over the game from where it is.
    Core::FileSys::MntPoints::update_root = update_root.value_or(std::filesystem::path{});
    LOG_INFO(Loader, "GRRport: Gravity Rush Remastered {} version {} in {}; update in {}", id,
             version.value_or("unknown"), Common::FS::PathToUTF8String(*root),
             update_root ? Common::FS::PathToUTF8String(*update_root) : "the game's folder");
    // The reference is of the archives.
    g_loose_files = IsExtracted(*game, update.get());
    if (g_loose_files) {
        LOG_INFO(Loader, "GRRport: the archives are extracted; their files are not compared");
    } else if (const std::vector<std::string> differing =
                   CompareDump(id, g_version, *game, update.get());
               !differing.empty()) {
        std::string names;
        for (const std::string& name : differing) {
            names += '\n' + name;
        }
        Warn(Say("These game files differ from a good dump of Gravity Rush Remastered. If the game "
                 "hangs or crashes, please dump it again.\n{}",
                 names));
    }
    CheckTrophyIds(*game, update.get(), game_name, update_name);
    return Game{*root};
}

// What a folder or archive holds of a title.
struct Part {
    std::filesystem::path root;
    std::string title_id;
    // The game's own files are in it, alone or with the update copied over them.
    bool game = false;
    // Named after the title ID with an update's suffix.
    bool named_update = false;
};

// The parts in folder, those named after their title ID first, then in the order of their names.
// Its param.sfo tells what a folder or a .zar archive holds, whatever it is called.
std::vector<Part> ListParts(const std::filesystem::path& folder) {
    std::vector<std::filesystem::path> roots;
    std::error_code ignored;
    for (const std::filesystem::directory_entry& entry :
         std::filesystem::directory_iterator{folder, ignored}) {
        if (entry.is_directory(ignored) || Core::FileSys::IsZArchiveFile(entry.path())) {
            roots.push_back(entry.path());
        }
    }
    std::ranges::sort(roots);
    std::vector<Part> parts;
    std::vector<Part> others;
    for (const std::filesystem::path& root : roots) {
        const bool archive = Core::FileSys::IsZArchiveFile(root);
        // A folder without the file is not opened, so other folders cost one look each.
        if (!archive && !std::filesystem::exists(root / ParamSfo, ignored)) {
            continue;
        }
        const std::string name =
            Common::FS::PathToUTF8String(archive ? root.stem() : root.filename());
        // The mounts lay it over the game by its name.
        if (name.ends_with("-mods")) {
            continue;
        }
        const std::unique_ptr<IBackend> files = Core::FileSys::OpenGameBackend(root);
        if (files == nullptr) {
            continue;
        }
        Part part{.root = root, .title_id = TitleIdOf(*files)};
        part.game =
            name == part.title_id || files->Exists(FirstArchive) || files->IsDirectory(GameFolder);
        part.named_update = std::ranges::any_of(
            UpdateSuffixes, [&](const char* suffix) { return name == part.title_id + suffix; });
        const bool named = part.named_update || name == part.title_id;
        (named ? parts : others).push_back(std::move(part));
    }
    std::ranges::move(others, std::back_inserter(parts));
    return parts;
}

// A game and its update in a folder.
struct Dump {
    std::string id;
    std::optional<std::filesystem::path> root;
    std::optional<std::filesystem::path> update;
};

// Finds them in chosen. A chosen that is the game itself, as RecompLauncher gives it, counts with
// the update beside it.
std::optional<Dump> FindDump(const std::filesystem::path& chosen) {
    if (chosen.empty()) {
        return std::nullopt;
    }
    std::error_code ignored;
    const bool itself = Core::FileSys::IsZArchiveFile(chosen) ||
                        std::filesystem::exists(chosen / ParamSfo, ignored);
    const std::filesystem::path folder =
        itself ? std::filesystem::absolute(chosen / ".." / "", ignored).lexically_normal() : chosen;
    std::vector<Part> parts = ListParts(folder);
    if (itself) {
        const auto own = std::ranges::find_if(parts, [&](const Part& part) {
            return std::filesystem::equivalent(part.root, chosen, ignored);
        });
        if (own == parts.end() ||
            !std::ranges::contains(Common::GravityRushRemasteredSerials, own->title_id)) {
            return std::nullopt;
        }
        std::erase_if(parts, [mine = *own](const Part& part) {
            return part.title_id != mine.title_id ||
                   (mine.game && part.game && !part.named_update && part.root != mine.root);
        });
    }
    // First the titles with a part that tells its title, then those known by a name alone, whose
    // check tells the player what is wrong with them.
    for (const bool by_name : {false, true}) {
        for (const std::string_view serial : Common::GravityRushRemasteredSerials) {
            Dump dump{std::string{serial}, {}, {}};
            bool whole_update = false;
            for (const Part& part : parts) {
                if (part.title_id != serial) {
                    continue;
                }
                if (part.game && !part.named_update) {
                    dump.root = dump.root.value_or(part.root);
                } else if (!dump.update) {
                    dump.update = part.root;
                    whole_update = part.game;
                }
            }
            if (!dump.root && whole_update) {
                // The game with its update copied over it, under the update's name.
                std::swap(dump.root, dump.update);
            }
            if (!by_name && !dump.root && !dump.update) {
                continue;
            }
            const auto named = [&](const std::string& name) {
                const auto root = Core::FileSys::ResolveGameRoot(folder / name);
                return root != dump.root && root != dump.update ? root : std::nullopt;
            };
            if (!dump.root) {
                dump.root = named(dump.id);
            }
            for (const char* const suffix : UpdateSuffixes) {
                if (!dump.update) {
                    dump.update = named(dump.id + suffix);
                }
            }
            if (dump.root || dump.update) {
                return dump;
            }
        }
    }
    return std::nullopt;
}

// Tells that no game was found. The launcher's message lets the player choose another folder.
std::optional<std::filesystem::path> AskFolder(const std::string& text) {
#if (defined(_WIN32) || defined(__linux__) || defined(__APPLE__)) && !defined(__ANDROID__)
    LOG_ERROR(Loader, "GRRport: {}", text);
    return Launcher::AskGameFolder(text);
#else
    Tell(text);
    return std::nullopt;
#endif
}

} // namespace

std::optional<Game> Find(const std::filesystem::path& given) {
    const std::filesystem::path beside = Common::FS::GetExecutableDirectory();
    std::filesystem::path chosen = given.empty() ? PortSettings.GetGameDirectory() : given;
    for (;;) {
        // The folder the player chose counts before the executable's.
        if (const std::optional<Dump> dump = FindDump(chosen)) {
            const std::optional<Game> game = Check(dump->id, dump->root, dump->update);
            // The settings keep a chosen folder once its dump passes the checks.
            if (game && chosen != PortSettings.GetGameDirectory()) {
                PortSettings.SetGameDirectory(chosen);
                PortSettings.Save();
            } else if (!game && chosen == PortSettings.GetGameDirectory()) {
                // They drop one that fails: the launcher, which could change it, does not open.
                PortSettings.SetGameDirectory({});
                PortSettings.Save();
            }
            return game;
        }
        if (const std::optional<Dump> dump = FindDump(beside)) {
            return Check(dump->id, dump->root, dump->update);
        }
        const std::optional<std::filesystem::path> folder =
            AskFolder(NoGame(chosen.empty() ? beside : chosen));
        if (!folder) {
            return std::nullopt;
        }
        chosen = *folder;
    }
}

bool HoldsGame(const std::filesystem::path& folder) {
    return FindDump(folder).has_value();
}

bool HoldUserFolder() {
    const std::filesystem::path& folder = Common::FS::GetUserPath(Common::FS::PathType::UserDir);
#ifdef _WIN32
    // A named mutex marks the folder. Its name holds a hash of the canonical path, which spells
    // the folder one way whatever path started the executable.
    std::error_code error;
    const std::filesystem::path canonical = std::filesystem::canonical(folder, error);
    const std::wstring name =
        L"Local\\GRRport " +
        std::to_wstring(std::hash<std::wstring>{}((error ? folder : canonical).wstring()));
    SetLastError(ERROR_SUCCESS);
    // The handle stays open until the process ends.
    const HANDLE mutex = CreateMutexW(nullptr, FALSE, name.c_str());
    const bool held = mutex == nullptr || GetLastError() != ERROR_ALREADY_EXISTS;
    if (!held) {
        CloseHandle(mutex);
    }
#else
    // A lock on the folder marks it. The descriptor stays open until the process ends.
    const int handle = open(folder.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    const bool held = handle < 0 || flock(handle, LOCK_EX | LOCK_NB) == 0 || errno != EWOULDBLOCK;
#endif
    if (!held) {
        LOG_WARNING(Loader, "GRRport: another copy of the game runs from {}; this one closes",
                    Common::FS::PathToUTF8String(folder));
        const std::string text = Say("Gravity Rush Remastered is already running.");
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_WARNING, "Gravity Rush Remastered", text.c_str(),
                                 nullptr);
    }
    return held;
}

std::string TitleId() {
    return g_title_id;
}

bool LooseFiles() {
    return g_loose_files;
}

std::unique_ptr<WholeRead> StartWholeRead() {
    return std::make_unique<WholeRead>(g_title_id, g_version, g_roots);
}

std::vector<std::vector<u8>> Files(std::string_view path) {
    std::vector<std::vector<u8>> copies;
    for (const std::filesystem::path& root : g_roots) {
        const std::unique_ptr<IBackend> files = Core::FileSys::OpenGameBackend(root);
        if (files == nullptr) {
            continue;
        }
        if (std::optional<std::vector<u8>> bytes = files->ReadFile(path)) {
            copies.push_back(std::move(*bytes));
        }
    }
    return copies;
}

std::string_view PatchXml() {
    const cmrc::file file = cmrc::grrport_patches::get_filesystem().open(PatchFile);
    return std::string_view{file.begin(), file.size()};
}

} // namespace GrrPort::GameCheck
