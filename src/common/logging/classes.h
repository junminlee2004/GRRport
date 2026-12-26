// SPDX-FileCopyrightText: Copyright 2025-2026 shadPS4 Emulator Project
// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <string_view>

namespace Common::Log {

/**
 * Specifies the sub-system that generated the log message.
 */
enum class Class {
    Common,                  ///< Library routines
    Common_Filesystem,       ///< Filesystem interface library
    Core,                    ///< What the game's code runs on
    Core_Linker,             ///< The module linker
    Config,                  ///< Configuration (including commandline)
    Debug,                   ///< Debugging tools
    Kernel,                  ///< The port's implementation of the PS4 kernel.
    Kernel_Pthread,          ///< The pthread implementation of the kernel.
    Kernel_Fs,               ///< The filesystem implementation of the kernel.
    Kernel_Vmm,              ///< The virtual memory implementation of the kernel.
    Kernel_Event,            ///< The event management implementation of the kernel.
    Lib_Kernel,              ///< The LibKernel implementation.
    Lib_Pad,                 ///< The LibScePad implementation.
    Lib_SystemService,       ///< The LibSceSystemService implementation.
    Lib_UserService,         ///< The LibSceUserService implementation.
    Lib_VideoOut,            ///< The LibSceVideoOut implementation.
    Lib_CommonDlg,           ///< The LibSceCommonDialog implementation.
    Lib_MsgDlg,              ///< The LibSceMsgDialog implementation.
    Lib_AudioOut,            ///< The LibSceAudioOut implementation.
    Lib_Net,                 ///< The LibSceNet implementation.
    Lib_NetCtl,              ///< The LibSceNetCtl implementation.
    Lib_SaveData,            ///< The LibSceSaveData implementation.
    Lib_SaveDataDialog,      ///< The LibSceSaveDataDialog implementation.
    Lib_Ssl2,                ///< The LibSceSsl2 implementation.
    Lib_Http,                ///< The LibSceHttp implementation.
    Lib_SysModule,           ///< The LibSceSysModule implementation
    Lib_NpCommon,            ///< The LibSceNpCommon implementation
    Lib_NpCommerce,          ///< The LibSceNpCommerce implementation
    Lib_NpAuth,              ///< The LibSceNpAuth implementation
    Lib_NpManager,           ///< The LibSceNpManager implementation
    Lib_NpMatching2,         ///< The LibSceNpMatching2 implementation
    Lib_NpSignaling,         ///< The LibSceNpSignaling implementation
    Lib_NpScore,             ///< The LibSceNpScore implementation
    Lib_NpTrophy,            ///< The LibSceNpTrophy implementation
    Lib_NpTus,               ///< The LibSceNpTus implementation
    Lib_NpUtility,           ///< The LibSceNpUtility implementation
    Lib_NpWebApi,            ///< The LibSceWebApi implementation
    Lib_NpProfileDialog,     ///< The LibSceNpProfileDialog implementation
    Lib_NpSnsFacebookDialog, ///< The LibSceNpSnsFacebookDialog implementation
    Lib_Screenshot,          ///< The LibSceScreenshot implementation
    Lib_Rtc,                 ///< The LibSceRtc implementation.
    Lib_PlayGo,              ///< The LibScePlayGo implementation.
    Lib_ErrorDialog,         ///< The LibSceErrorDialog implementation.
    Lib_InvitationDialog,    ///< The LibSceInvitationDialog implementation.
    Lib_AvPlayer,            ///< The LibSceAvPlayer implementation.
    Lib_Ngs2,                ///< The LibSceNgs2 implementation.
    Lib_Audio3d,             ///< The LibSceAudio3d implementation.
    Lib_Fiber,               ///< The LibSceFiber implementation.
    Lib_Font,                ///< The libSceFont implementation.
    Lib_FontFt,              ///< The libSceFontFt implementation.
    Frontend,                ///< The port's UI
    NpHandler,               ///< NpHandler shadNet manager
    Render_Vulkan,           ///< Vulkan backend
    ShadNet,                 ///< shadNet binary protocol client
    ImGui,                   ///< ImGui
    Loader,                  ///< Loading of the game's program and modules
    Input,                   ///< Input handling
    Tty,                     ///< The game's debug output
    Count                    ///< Total number of logging classes
};
static constexpr int NUM_LOG_CLASSES = static_cast<int>(Class::Count);

std::string_view NameOf(Class log_class);

} // namespace Common::Log
