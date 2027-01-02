// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Common::FS {

enum class PathType {
    UserDir,     // Where GRRport stores its data, as UserFolderMode tells.
    LogDir,      // Where log files are stored.
    GameDataDir, // Where game data is stored.
    TrophyDir,   // Where trophy metadata and the player's trophy progress are stored.
    SaveDataDir, // Where the game's saves are stored.
    ShaderDir,   // Where the compiled pipelines are stored.
};

constexpr auto PORTABLE_DIR = "userdata";
constexpr auto GLOBAL_DIR = "GRRport";

/// Where GRRport keeps the user folder.
enum class UserFolderMode {
    /// PORTABLE_DIR, beside the executable.
    Portable,
    /// GLOBAL_DIR, in the application data of the user's account.
    Global,
};

/// What became of the launcher's request for the other user folder mode when this run started.
enum class UserFolderSwitch {
    /// No request, or the folder moved to the mode's place.
    None,
    /// The mode's place held a folder already. The game uses it, and the other stays in place.
    Kept,
    /// The folder could not be moved, and the mode stays as it was.
    Failed,
};

// Sub-directories contained within a user data directory
constexpr auto LOG_DIR = "log";
constexpr auto GAMEDATA_DIR = "data";
constexpr auto TROPHY_DIR = "trophy";
constexpr auto SAVEDATA_DIR = "savedata";
constexpr auto SHADER_DIR = "shader";

// Filenames
constexpr auto LOG_FILE = "log.txt";

/**
 * Validates a given path.
 *
 * A given path is valid if it meets these conditions:
 * - The path is not empty
 * - The path is not too long
 *
 * @param path Filesystem path
 *
 * @returns True if the path is valid, false otherwise.
 */

/**
 * Converts a filesystem path to a UTF-8 encoded std::string.
 *
 * @param path Filesystem path
 *
 * @returns UTF-8 encoded std::string.
 */
[[nodiscard]] std::string PathToUTF8String(const std::filesystem::path& path);

/// Whether the user folder and its folders exist and take files.
[[nodiscard]] bool IsUserDirWritable();

/// Writes the file at path whole: beside it first, then in its place, so a quit while it is
/// written leaves the old file as it was. Logs a failure.
bool WriteWholeFile(const std::filesystem::path& path, std::string_view text);

/**
 * Gets the filesystem path associated with the PathType enum.
 *
 * @param user_path PathType enum
 *
 * @returns The filesystem path associated with the PathType enum.
 */
[[nodiscard]] const std::filesystem::path& GetUserPath(PathType user_path);

/// The executable's file, on Linux its AppImage when it runs from one. Empty when unknown.
[[nodiscard]] std::filesystem::path GetExecutableFile();

/// The folder that holds the executable, on macOS the one that holds its app bundle.
[[nodiscard]] std::filesystem::path GetExecutableDirectory();

#ifdef __APPLE__
/// The app bundle that holds the executable, where the player keeps it. Empty when none does.
[[nodiscard]] const std::filesystem::path& GetAppBundle();
#endif

/// The user folder of the global mode. Empty when the account has no application data folder.
[[nodiscard]] std::filesystem::path GetGlobalUserFolder();

[[nodiscard]] UserFolderMode GetUserFolderMode();

[[nodiscard]] UserFolderSwitch GetUserFolderSwitch();

/// Asks for mode's user folder. The executable moves the folder when it next starts in this
/// run's environment, which is what RestartExecutable gives it.
void RequestUserFolderMode(UserFolderMode mode);

/// Starts the executable again with this run's arguments. On Linux and macOS this process becomes
/// it, and the call returns only on failure. On Windows the new process waits for this one to end,
/// so the caller ends at once. Returns false when the executable did not start.
bool RestartExecutable();

/**
 * Gets the filesystem path associated with the PathType enum as a UTF-8 encoded std::string.
 *
 * @param user_path PathType enum
 *
 * @returns The filesystem path associated with the PathType enum as a UTF-8 encoded std::string.
 */

/**
 * Sets a new filesystem path associated with the PathType enum.
 * If the filesystem object at new_path is not a directory, this function will not do anything.
 *
 * @param user_path PathType enum
 * @param new_path New filesystem path
 */

/**
 * Recursively searches for an installed game by its ID.
 * Limits search depth to prevent excessive filesystem traversal.
 *
 * @param dir Base directory to start the search from
 * @param game_id The game ID to search for
 * @param max_depth Maximum directory depth to search
 *
 * @returns A path to eboot.bin for an unpacked game, or the ".zar" archive itself for a
 *          packed one. std::nullopt if the game isn't found.
 */

} // namespace Common::FS
