// SPDX-FileCopyrightText: Copyright 2025-2026 shadPS4 Emulator Project
// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <clocale>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <vector>
#include <CLI/CLI.hpp>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_messagebox.h>
#include <SDL3/SDL_stdinc.h>

#include "GRRport.h"
#include "common/arch.h"
#include "common/logging/log.h"
#include "common/memory_patcher.h"
#include "common/path_util.h"
#include "core/file_sys/fs.h"
#include "core/game_check/game_check.h"
#include "core/game_check/start_report.h"
#include "core/port_settings.h"
#include "core/port_state.h"
#include "core/recompiled/recompiled.h"
#include "core/user_settings.h"
#if defined(ENABLE_RECOMPILED_MODE) && !defined(ARCH_X86_64)
#include "core/recompiled/build.h"
#endif
#include "graphics/grrport/settings.h"

#ifdef _WIN32
#include <windows.h>
#include "launcher/launcher.h"
#elif defined(__linux__)
#include "launcher/launcher.h"
#elif defined(__APPLE__)
#include <sys/sysctl.h>
#include "launcher/launcher.h"
#endif

int main(int argc, char* argv[]) {
#ifdef _WIN32
    // Narrow paths are UTF-8, so GRRport runs from a folder of any name.
    std::setlocale(LC_CTYPE, "en_US.UTF8");
    GrrPort::Launcher::AttachTerminal();
    SetConsoleOutputCP(CP_UTF8);
#endif
    CLI::App app{"GRRport CLI"};
    // Windows gives argv in the ANSI code page, which lacks letters a folder's name may have.
    argv = app.ensure_utf8(argv);
    GrrPort::GameCheck::RememberStart(argc, argv);

    // -nolauncher starts the game at once. CLI11 takes no long names after a single dash. It goes
    // from a copy of the arguments: a restart of the executable reads the process's own on macOS.
    [[maybe_unused]] bool noLauncher = false;
    std::vector<char*> arguments(argv, argv + argc);
    for (int i = 1; i < argc && std::string(arguments[i]) != "--"; i++) {
        if (std::string(arguments[i]) == "-nolauncher") {
            noLauncher = true;
            arguments.erase(arguments.begin() + i);
            argc--;
            i--;
        }
    }
    argv = arguments.data();

#ifdef __APPLE__
    // In a build folder the driver's manifest is beside the executable, where the Vulkan loader
    // looks only when told. An app bundle keeps it in its resources, where the loader looks itself.
    const std::filesystem::path beside = Common::FS::GetExecutableFile().parent_path();
    if (std::filesystem::exists(beside / "kosmickrisp_mesa_icd.json")) {
        setenv("VK_DRIVER_FILES", beside.string().c_str(), 1);
    }
#endif

#if defined(__APPLE__) && defined(ARCH_X86_64)
    // KosmicKrisp only supports Apple Silicon. Check that we are not running on an Intel Mac.
    int sysctl_ret = 0;
    size_t sysctl_size = sizeof(sysctl_ret);
    sysctlbyname("sysctl.proc_translated", &sysctl_ret, &sysctl_size, nullptr, 0);
    if (sysctl_ret != 1) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "GRRport",
                                 "GRRport only supports Apple Silicon Macs.", nullptr);
        std::cout << "GRRport only supports Apple Silicon Macs." << std::endl;
        return -1;
    }
#endif

    // ---- CLI state ----
    std::vector<std::string> gameArgs;
    std::optional<std::filesystem::path> overrideRoot;
    bool waitForDebugger = false;

    std::optional<std::string> fullscreenStr;
    bool ignoreGamePatch = false;
    bool showFps = false;
    bool configClean = false;
    bool configGlobal = false;

    std::filesystem::path gameFolder;
    std::optional<std::string> patchFile;

    std::vector<std::pair<std::filesystem::path, std::string>> mounts;
    static std::vector<std::string> env_vars;

    // ---- Options ----
    app.add_option("-p,--patch", patchFile, "Patch file to apply");
    app.add_flag("-i,--ignore-game-patch", ignoreGamePatch,
                 "Disable automatic loading of game patches");

    app.add_option("-f,--fullscreen", fullscreenStr, "Fullscreen mode (true|false)");

    app.add_option("--override-root", overrideRoot)->check(CLI::ExistingDirectory);

    app.add_flag("--wait-for-debugger", waitForDebugger);

    app.add_flag("--show-fps", showFps);
    app.add_flag("--config-clean", configClean);
    app.add_flag("--config-global", configGlobal);

    app.add_option("--game", gameFolder,
                   "The game's folder or .zar archive, or the folder that holds it and its update "
                   "(same as Options > Paths)")
        ->check(CLI::ExistingPath);
    app.add_option("--mount", mounts, "Mount source to destination");
    app.add_option("-e,--env", env_vars, "Environment variables to pass to the guest");

    // ---- Capture args after `--` verbatim ----
    app.allow_extras();

    try {
        bool double_dash_found = false;
        int double_dash_index;
        for (int i = 0; i < argc; i++) {
            if (double_dash_found) {
                gameArgs.emplace_back(argv[i]);
            }
            if (!double_dash_found && std::string(argv[i]) == "--") {
                double_dash_found = true;
                double_dash_index = i;
            }
        }

        // If the -- arg is present, only parse args before it
        if (double_dash_found) {
            app.parse(double_dash_index, argv);
        } else {
            app.parse(argc, argv);
        }
    } catch (const CLI::ParseError& e) {
        return app.exit(e);
    }

    if (!Common::FS::IsUserDirWritable()) {
        const std::string text = fmt::format(
            "GRRport cannot write to\n{}\n\nIt keeps its settings and your saves there. Move "
            "GRRport "
            "and the game to a folder of your own, not Program Files, with a shorter path.",
            Common::FS::PathToUTF8String(Common::FS::GetUserPath(Common::FS::PathType::UserDir)));
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Gravity Rush Remastered", text.c_str(),
                                 nullptr);
        return 1;
    }

    // Initialize main log with default config
    Common::Log::Setup(Common::FS::LOG_FILE);

    // For a start that ends before the game's log.
    GrrPort::GameCheck::LogLaunch();

    // GRRport: Steam hides the real gamepads from the programs it starts, which leaves its own
    // virtual pad, one without motion sensors. SDL lists every gamepad again.
    SDL_SetHintWithPriority(SDL_HINT_GAMECONTROLLER_IGNORE_DEVICES, "", SDL_HINT_OVERRIDE);

    // Load configurations
    PortSettings.Load();
    UserSettings.Load();
    Core::Recompiled::Configure();

    if (!GrrPort::GameCheck::HoldUserFolder()) {
        return 1;
    }

    // --fullscreen sets the Setup dialog's Fullscreen option, which the launcher then shows.
    if (fullscreenStr) {
        if (*fullscreenStr != "true" && *fullscreenStr != "false") {
            LOG_ERROR(Debug, "Invalid argument for --fullscreen (use true|false)");
            return 1;
        }
        auto values = GrrPort::Settings::Get();
        values.display.fullscreen = *fullscreenStr == "true";
        GrrPort::Settings::Set(values);
    }

    // The launcher restarts the executable with the same options once the player picks another
    // folder there, and that folder then counts.
    constexpr const char* GameTaken = "GRRPORT_GAME_TAKEN";
    if (!gameFolder.empty()) {
        if (SDL_getenv_unsafe(GameTaken) != nullptr) {
            gameFolder.clear();
        } else {
            gameFolder = std::filesystem::absolute(gameFolder);
            SDL_setenv_unsafe(GameTaken, "1", 1);
        }
    }

    // GRRport starts only Gravity Rush Remastered, checked at every start.
    const std::optional<GrrPort::GameCheck::Game> game = GrrPort::GameCheck::Find(gameFolder);
    if (!game) {
        return 1;
    }

#if defined(ENABLE_RECOMPILED_MODE) && !defined(ARCH_X86_64)
    // The libraries of recompiled mode, made from the game on this machine: the first time, for
    // another generator and for new hook code, after which the start goes on to the game.
    noLauncher = Core::Recompiled::Build::RestartedForHookCode() || noLauncher;
    if (const std::optional<Core::Recompiled::Build::Job> job = Core::Recompiled::Build::Needed()) {
        if (!GrrPort::Launcher::Recompile(*job)) {
            return 0;
        }
    }
#endif

#if (defined(_WIN32) || defined(__linux__) || defined(__APPLE__)) && !defined(__ANDROID__)
    if (!noLauncher && !GrrPort::Launcher::Run(game->root)) {
        return 0;
    }
#endif

#ifndef ARCH_X86_64
    // Only an x86-64 CPU runs the game's own code. Any other needs the libraries made from it,
    // which no release holds.
    if (!Core::Recompiled::Enabled() || !std::filesystem::exists(Core::Recompiled::Library())) {
        const char* const text =
            "This build runs Gravity Rush Remastered from recompiled libraries made from your own "
            "copy of the game, and none are set up. The app makes them itself, in the folder "
            "recompiled beside it; a build without the app's generator needs recompiled_library in "
            "the Debug section of userdata/config.json to name the file librecomp.so, with the "
            "other libraries beside it.";
        LOG_CRITICAL(Loader, "GRRport: {}", text);
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Gravity Rush Remastered", text, nullptr);
        return 1;
    }
#endif

    // ---- Apply flags ----
    if (patchFile)
        MemoryPatcher::patch_file = *patchFile;

    if (ignoreGamePatch)
        Core::FileSys::MntPoints::ignore_game_patches = true;

    if (showFps)
        PortSettings.SetShowFpsCounter(true);

    if (configClean)
        PortSettings.SetConfigMode(ConfigMode::Clean);

    if (configGlobal)
        PortSettings.SetConfigMode(ConfigMode::Global);

    auto* port = Common::Singleton<Core::Port>::Instance();
    port->waitForDebuggerBeforeRun = waitForDebugger;
    port->Run(game->root, gameArgs, overrideRoot, mounts, env_vars);

    return 0;
}
