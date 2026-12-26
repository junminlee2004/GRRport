// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <filesystem>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_joystick.h>

#include "common/types.h"
#include "core/file_sys/ifile.h"

// Button prompt packs for Gravity Rush Remastered. A pack replaces members of the game's PSARC
// archives with Xbox or Switch Pro button art and text. The game files stay as they are: the
// archive the game opens is served with a patched table of contents and the new member data
// appended after the original bytes. A pack may also replace bytes of the game's executable that
// its members depend on. The packs are built into the program; one of the same layout in the user
// folder's prompt_mods/GRR takes its place.
namespace PromptPacks {

/// Applies the code patches of the active packs to the loaded executable. A pack whose code does
/// not match is not applied at all. Runs once the executable is loaded, before its code is decoded
/// for the CPU patches.
void ApplyCodePatches();

/// Returns the handle the game reads an archive through: the original one, or one that serves
/// the archive with the members the active packs replace.
std::unique_ptr<Core::FileSys::IFile> WrapArchive(std::string_view guest_path,
                                                  std::unique_ptr<Core::FileSys::IFile> file);

/// Sets the size a path stat reports for an archive the active packs replace members of.
void FixArchiveStat(std::string_view guest_path, Core::FileSys::FileStat& stat);

/// Reads a file of the game's as it is on the disk, loose under /app0 or else from the archive at
/// archive_path. Empty when neither has it.
std::vector<u8> ReadGameFile(std::string_view archive_path, std::string_view path);

/// The files of the game with button prompts, as they are with the prompts of one layout.
struct Prompts {
    /// 0 for those the game started with, else another number for each layout and its bindings.
    u8 number{};
    bool menu_keys{};
    /// By lower-case path. Every layout has the same ones.
    std::map<std::string, std::vector<u8>> files;

    std::span<const u8> File(std::string_view path) const;
};

/// Main thread, for every event of the window: on the Automatic setting the prompts become those of
/// the device the player used last. The game keeps the files it read at its start, so what it reads
/// from them is replaced where it is used: its texts, its button font and its pictures.
void OnInput(const SDL_Event& event);

/// The input config was read again while the game runs: draws the prompts of the player's bindings
/// anew.
void OnBindings();

/// Any thread: the prompts shown now, null until they first change while the game runs; and those
/// of a number shown so far, from then on, of which 0 are the ones the game started with.
const Prompts* Shown();
const Prompts* Of(u8 number);

/// Any thread: the layout of the device used last, "playstation" for the game's own prompts, or
/// the one that the settings fix.
std::string_view LastLayout();

/// The input config lines the button prompt pack applies on top of the player's own config, or an
/// empty path when no button prompt pack is active.
std::filesystem::path InputOverrideFile();

/// Whether the prompts are the keyboard's and the button font has the pause menu's own keys, in
/// characters that the game leaves empty: 0 Escape, 1 and 2, 3 Backspace, 4 Delete, 5 Space, 6
/// WASD, 7 Page Up, 8 Page Down, 9 E, M, N for Q, O the wheel and P the left button of the mouse.
bool HasMenuKeys();

/// Whether motion sensors may be enabled while the button prompt pack is in use.
bool MotionAllowed();

/// Whether the program holds the pack of a button prompt layout.
bool IsBuiltIn(std::string_view layout);

/// The layout of a connected pad: "playstation" for the game's own prompts.
std::string_view LayoutOfPad(SDL_JoystickID id);

/// The layout of the pad that plays as player 1, as the Automatic setting picks it: "keyboard"
/// when no pad is connected, "playstation" for the game's own prompts.
std::string_view AutomaticLayout();

} // namespace PromptPacks
