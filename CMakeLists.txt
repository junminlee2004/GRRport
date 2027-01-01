# SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
# SPDX-FileCopyrightText: Copyright 2026 GRRport
# SPDX-License-Identifier: GPL-2.0-or-later

# Version 3.24 needed for FetchContent OVERRIDE_FIND_PACKAGE
cmake_minimum_required(VERSION 3.24)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED True)

if(APPLE)
    list(APPEND ADDITIONAL_LANGUAGES OBJC)
    # Minimum OS version for KosmicKrisp
    set(CMAKE_OSX_DEPLOYMENT_TARGET 26.0 CACHE STRING "")
endif()

if (NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

project(GRRport CXX C ASM ${ADDITIONAL_LANGUAGES})

include(FetchContent)

# Forcing PIE makes sure that the base address is high enough so that it doesn't clash with the PS4 memory.
if(UNIX AND NOT APPLE)
    set(CMAKE_POSITION_INDEPENDENT_CODE TRUE)

    # check PIE support at link time
    include(CheckPIESupported)
    check_pie_supported(OUTPUT_VARIABLE pie_check LANGUAGES C CXX)
    if(NOT CMAKE_C_LINK_PIE_SUPPORTED OR NOT CMAKE_CXX_LINK_PIE_SUPPORTED)
        message(WARNING "PIE is not supported at link time: ${pie_check}")
    endif()
endif()

include(CMakeDependentOption)
cmake_dependent_option(ENABLE_SYSTEM_VULKAN "Enable the system Vulkan driver" OFF APPLE OFF)

option(ENABLE_SYSTEM_LIBRARIES "Enable building against system libraries" OFF)
# Recompiled mode runs the game from C made from its executable. The CPU runtime library in
# CPU_RUNTIME_DIR executes every other guest instruction.
option(ENABLE_RECOMPILED_MODE "Build recompiled mode (needs CPU_RUNTIME_DIR)" OFF)
set(CPU_RUNTIME_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/cpu-runtime" CACHE PATH
    "The CPU runtime library's checkout, for recompiled mode")

# First, determine whether to use CMAKE_OSX_ARCHITECTURES or CMAKE_SYSTEM_PROCESSOR.
if (APPLE AND CMAKE_OSX_ARCHITECTURES)
    set(BASE_ARCHITECTURE "${CMAKE_OSX_ARCHITECTURES}")
elseif (CMAKE_SYSTEM_PROCESSOR)
    set(BASE_ARCHITECTURE "${CMAKE_SYSTEM_PROCESSOR}")
else()
    set(BASE_ARCHITECTURE "${CMAKE_HOST_SYSTEM_PROCESSOR}")
endif()

# Next, match common architecture strings down to a known common value.
if (BASE_ARCHITECTURE MATCHES "(x86)|(X86)|(amd64)|(AMD64)")
    set(ARCHITECTURE "x86_64")
elseif (BASE_ARCHITECTURE MATCHES "(aarch64)|(AARCH64)|(arm64)|(ARM64)")
    set(ARCHITECTURE "arm64")
else()
    message(FATAL_ERROR "Unsupported CPU architecture: ${BASE_ARCHITECTURE}")
endif()

if (ARCHITECTURE STREQUAL "x86_64")
    # x86-64-v2 with AVX, which PS4 game code needs natively. Newer instructions in game code are
    # patched at load time for CPUs that lack them.
    add_compile_options(-march=x86-64-v2 -mavx)
endif()

cmake_host_system_information(RESULT PROC_INFO QUERY PROCESSOR_DESCRIPTION)

message(STATUS "${PROC_INFO}")

if (APPLE AND ARCHITECTURE STREQUAL "x86_64" AND CMAKE_HOST_SYSTEM_PROCESSOR STREQUAL "arm64")
    # Exclude ARM homebrew path to avoid conflicts when cross compiling.
    list(APPEND CMAKE_IGNORE_PREFIX_PATH "/opt/homebrew")

    # Need to reconfigure pkg-config to use the right architecture library paths.
    # It's not ideal to override these but otherwise the build breaks just by having pkg-config installed.
    set(ENV{PKG_CONFIG_DIR} "")
    set(ENV{PKG_CONFIG_LIBDIR} "${CMAKE_SYSROOT}/usr/lib/pkgconfig:${CMAKE_SYSROOT}/usr/share/pkgconfig:${CMAKE_SYSROOT}/usr/local/lib/pkgconfig:${CMAKE_SYSROOT}/usr/local/share/pkgconfig")
    set(ENV{PKG_CONFIG_SYSROOT_DIR} ${CMAKE_SYSROOT})
endif()

# This function should be passed a list of all files in a target. It will automatically generate file groups
# following the directory hierarchy, so that the layout of the files in IDEs matches the one in the filesystem.
function(create_target_directory_groups target_name)

    # Place any files that aren't in the source list in a separate group so that they don't get in the way.
    source_group("Other Files" REGULAR_EXPRESSION ".")

    get_target_property(target_sources "${target_name}" SOURCES)

    foreach(file_name IN LISTS target_sources)
        get_filename_component(dir_name "${file_name}" PATH)
        # Group names use '\' as a separator even though the entire rest of CMake uses '/'...
        string(REPLACE "/" "\\" group_name "${dir_name}")
        source_group("${group_name}" FILES "${file_name}")
    endforeach()
endfunction()

# Setup a custom clang-format target (if clang-format can be found) that will run
# against all the src files. This should be used before making a pull request.
if (CLANG_FORMAT)
    set(SRCS ${PROJECT_SOURCE_DIR}/src)
    set(CCOMMENT "Running clang format against all the .h and .cpp files in src/")
    if (WIN32)
        add_custom_target(clang-format
            COMMAND powershell.exe -Command "Get-ChildItem '${SRCS}/*' -Include *.cpp,*.h,*.mm -Recurse | Foreach {&'${CLANG_FORMAT}' -i $_.fullname}"
            COMMENT ${CCOMMENT})
    else()
        add_custom_target(clang-format
            COMMAND find ${SRCS} -iname *.h -o -iname *.cpp -o -iname *.mm | xargs ${CLANG_FORMAT} -i
            COMMENT ${CCOMMENT})
    endif()
    unset(SRCS)
    unset(CCOMMENT)
endif()

# generate git revision information
include("${CMAKE_CURRENT_SOURCE_DIR}/externals/cmake-modules/GetGitRevisionDescription.cmake")
get_git_head_revision(GIT_REF_SPEC GIT_REV)
git_describe(GIT_DESC --always --long --dirty)

# Set Version
set(PORT_VERSION_MAJOR "0")
set(PORT_VERSION_MINOR "21")
set(PORT_VERSION_PATCH "1")

set_source_files_properties(src/dist/grrport.rc PROPERTIES COMPILE_DEFINITIONS "PORT_VERSION_MAJOR=${PORT_VERSION_MAJOR};PORT_VERSION_MINOR=${PORT_VERSION_MINOR};PORT_VERSION_PATCH=${PORT_VERSION_PATCH}")

set(APP_VERSION_NUM "${PORT_VERSION_MAJOR}.${PORT_VERSION_MINOR}.${PORT_VERSION_PATCH}")
set(APP_VERSION "${APP_VERSION_NUM} WIP")
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/src/common/scm_rev.cpp.in" "${CMAKE_CURRENT_BINARY_DIR}/src/common/scm_rev.cpp" @ONLY)

if (ENABLE_SYSTEM_LIBRARIES)
    list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
    find_package(Boost 1.84.0 CONFIG)
    find_package(CLI11 2.6.1 CONFIG)
    find_package(FFmpeg 5.1.2 MODULE)
    find_package(fmt 12.0.0 CONFIG)
    find_package(Freetype 2.14.1 MODULE)
    find_package(glslang 15 CONFIG)
    find_package(magic_enum 0.9.7 CONFIG)
    find_package(miniupnpc 2.3.3 MODULE)
    find_package(miniz 3.1 CONFIG)
    find_package(nlohmann_json 3.12 CONFIG)
    find_package(OpenAL CONFIG)
    find_package(LibreSSL 4.3.1 MODULE)
    find_package(SDL3 3.1.2 CONFIG)
    find_package(stb MODULE)
    find_package(tsl-robin-map 1.3.0 CONFIG)
    find_package(VulkanHeaders 1.4.330 CONFIG)
    find_package(VulkanMemoryAllocator 3.1.0 CONFIG)
    find_package(xbyak 7.07 CONFIG)
    find_package(ZArchive 0.1.2 MODULE)
    find_package(ZLIB 1.3 MODULE)
    find_package(Zydis 5.0.0 MODULE)
    find_package(zstd 1.5.6 CONFIG)
    find_package(pugixml 1.14 CONFIG)
    find_package(absl 20250512.1 CONFIG)
    if (APPLE)
        find_package(date 3.0.1 CONFIG)
        find_package(epoll-shim 3.14 CONFIG)
    endif()
    list(POP_BACK CMAKE_MODULE_PATH)
endif()

add_subdirectory(externals)

# SDL's driver for the Steam Controller of 2026 comes from its release-3.4.x branch at 48d9c4de58,
# which reads the controller's newer reports. Its two headers lie beside it.
if (TARGET SDL3-static)
    get_target_property(SDL3_SOURCES SDL3-static SOURCES)
    list(FILTER SDL3_SOURCES EXCLUDE REGEX "/SDL_hidapi_steam_triton\\.c$")
    set_property(TARGET SDL3-static PROPERTY SOURCES ${SDL3_SOURCES}
                 ${CMAKE_CURRENT_SOURCE_DIR}/third_party/sdl3/SDL_hidapi_steam_triton.c)
    target_include_directories(SDL3-static PRIVATE externals/sdl3/src/joystick/hidapi)
endif()

include_directories(src)

set(AUDIO_LIB src/core/libraries/audio/audioout.cpp
              src/core/libraries/audio/audioout.h
              src/core/libraries/audio/audioout_backend.h
              src/core/libraries/audio/audioout_error.h
              src/core/libraries/audio/sdl_audio_out.cpp
              src/core/libraries/audio/openal_audio_out.cpp
              src/core/libraries/audio/openal_manager.h
              src/core/libraries/ngs2/ngs2.cpp
              src/core/libraries/ngs2/ngs2.h
              src/core/libraries/audio3d/audio3d.cpp
              src/core/libraries/audio3d/audio3d_openal.cpp
              src/core/libraries/audio3d/audio3d_openal.h
              src/core/libraries/audio3d/audio3d.h
              src/core/libraries/audio3d/audio3d_error.h
)

set(GNM_LIB src/core/libraries/gnmdriver/gnmdriver.cpp
            src/core/libraries/gnmdriver/gnmdriver.h
)

set(KERNEL_LIB src/core/libraries/kernel/coredump/coredump.cpp
               src/core/libraries/kernel/coredump/coredump.h
               src/core/libraries/kernel/sync/mutex.cpp
               src/core/libraries/kernel/sync/mutex.h
               src/core/libraries/kernel/sync/semaphore.h
               src/core/libraries/kernel/threads/condvar.cpp
               src/core/libraries/kernel/threads/event_flag.cpp
               src/core/libraries/kernel/threads/exception.cpp
               src/core/libraries/kernel/threads/exception.h
               src/core/libraries/kernel/threads/exception_codes.h
               src/core/libraries/kernel/threads/mutex.cpp
               src/core/libraries/kernel/threads/pthread_attr.cpp
               src/core/libraries/kernel/threads/pthread.cpp
               src/core/libraries/kernel/threads/pthread_spec.cpp
               src/core/libraries/kernel/threads/rwlock.cpp
               src/core/libraries/kernel/threads/semaphore.cpp
               src/core/libraries/kernel/threads/sleepq.cpp
               src/core/libraries/kernel/threads/sleepq.h
               src/core/libraries/kernel/threads/stack.cpp
               src/core/libraries/kernel/threads/tcb.cpp
               src/core/libraries/kernel/threads/pthread.h
               src/core/libraries/kernel/threads/thread_state.cpp
               src/core/libraries/kernel/threads/thread_state.h
               src/core/libraries/kernel/process.cpp
               src/core/libraries/kernel/process.h
               src/core/libraries/kernel/equeue.cpp
               src/core/libraries/kernel/equeue.h
               src/core/libraries/kernel/file_system.cpp
               src/core/libraries/kernel/file_system.h
               src/core/libraries/kernel/kernel.cpp
               src/core/libraries/kernel/kernel.h
               src/core/libraries/kernel/memory.cpp
               src/core/libraries/kernel/memory.h
               src/core/libraries/kernel/threads.cpp
               src/core/libraries/kernel/threads.h
               src/core/libraries/kernel/time.cpp
               src/core/libraries/kernel/time.h
               src/core/libraries/kernel/orbis_error.h
               src/core/libraries/kernel/posix_error.h
               src/core/libraries/kernel/aio.cpp
               src/core/libraries/kernel/aio.h
)

if (ARCHITECTURE STREQUAL "x86_64" OR ARCHITECTURE STREQUAL "arm64")
    list(APPEND KERNEL_LIB src/core/libraries/kernel/threads/stack_asm.cpp)
endif()

set(NETWORK_LIBS src/core/libraries/network/http.cpp
                 src/core/libraries/network/http.h
                 src/core/libraries/network/http_error.h
                 src/core/libraries/network/netctl.cpp
                 src/core/libraries/network/netctl.h
                 src/core/libraries/network/net_ctl_obj.cpp
                 src/core/libraries/network/net_ctl_obj.h
                 src/core/libraries/network/net_ctl_codes.h
                 src/core/libraries/network/ssl2.cpp
                 src/core/libraries/network/ssl2.h
)

set(AVPLAYER_LIB src/core/libraries/avplayer/avplayer_common.cpp
                 src/core/libraries/avplayer/avplayer_common.h
                 src/core/libraries/avplayer/avplayer_file_streamer.cpp
                 src/core/libraries/avplayer/avplayer_file_streamer.h
                 src/core/libraries/avplayer/avplayer_handle_streamer.cpp
                 src/core/libraries/avplayer/avplayer_handle_streamer.h
                 src/core/libraries/avplayer/avplayer_impl.cpp
                 src/core/libraries/avplayer/avplayer_impl.h
                 src/core/libraries/avplayer/avplayer_source.cpp
                 src/core/libraries/avplayer/avplayer_source.h
                 src/core/libraries/avplayer/avplayer_state.cpp
                 src/core/libraries/avplayer/avplayer_state.h
                 src/core/libraries/avplayer/avplayer.cpp
                 src/core/libraries/avplayer/avplayer.h
                 src/core/libraries/avplayer/avplayer_error.h
)

set(SYSTEM_LIBS src/core/libraries/system/commondialog.cpp
                src/core/libraries/system/commondialog.h
                src/core/libraries/system/msgdialog.cpp
                src/core/libraries/system/msgdialog.h
                src/core/libraries/system/msgdialog_ui.cpp
                src/core/libraries/save_data/save_backup.cpp
                src/core/libraries/save_data/save_backup.h
                src/core/libraries/save_data/save_instance.cpp
                src/core/libraries/save_data/save_instance.h
                src/core/libraries/save_data/save_memory.cpp
                src/core/libraries/save_data/save_memory.h
                src/core/libraries/save_data/savedata.cpp
                src/core/libraries/save_data/savedata.h
                src/core/libraries/save_data/savedata_error.h
                src/core/libraries/save_data/dialog/savedatadialog.cpp
                src/core/libraries/save_data/dialog/savedatadialog.h
                src/core/libraries/save_data/dialog/savedatadialog_ui.cpp
                src/core/libraries/save_data/dialog/savedatadialog_ui.h
                src/core/libraries/sysmodule/sysmodule.cpp
                src/core/libraries/sysmodule/sysmodule.h
                src/core/libraries/sysmodule/sysmodule_internal.cpp
                src/core/libraries/sysmodule/sysmodule_internal.h
                src/core/libraries/sysmodule/sysmodule_error.h
                src/core/libraries/sysmodule/sysmodule_table.h
                src/core/libraries/system/systemservice.cpp
                src/core/libraries/system/systemservice.h
                src/core/libraries/system/systemservice_error.h
                src/core/libraries/system/userservice.cpp
                src/core/libraries/system/userservice.h
                src/core/libraries/system/userservice_error.h
                src/core/libraries/rtc/rtc.cpp
                src/core/libraries/rtc/rtc.h
                src/core/libraries/rtc/rtc_error.h
                src/core/libraries/disc_map/disc_map.cpp
                src/core/libraries/disc_map/disc_map.h
                src/core/libraries/disc_map/disc_map_codes.h
                src/core/libraries/ngs2/ngs2.cpp
                src/core/libraries/ngs2/ngs2.h
                src/core/libraries/ngs2/ngs2_error.h
                src/core/libraries/ngs2/ngs2_impl.cpp
                src/core/libraries/ngs2/ngs2_impl.h
                src/core/libraries/ngs2/ngs2_mixer.cpp
                src/core/libraries/ngs2/ngs2_mixer.h
                src/core/libraries/ngs2/ngs2_vag_coefs.h
                src/core/libraries/audio3d/audio3d.cpp
                src/core/libraries/audio3d/audio3d.h
                src/core/libraries/audio3d/audio3d_error.h
                src/core/libraries/font/font.cpp
                src/core/libraries/font/font.h
                src/core/libraries/font/font_gpos.cpp
                src/core/libraries/font/font_gpos.h
                src/core/libraries/font/font_internal.cpp
                src/core/libraries/font/font_internal.h
                src/core/libraries/font/fontft.cpp
                src/core/libraries/font/fontft.h
                src/core/libraries/font/fontft_internal.cpp
                src/core/libraries/font/fontft_internal.h
                src/core/libraries/font/font_error.h
                src/core/libraries/invitation_dialog/invitation_dialog.cpp
                src/core/libraries/invitation_dialog/invitation_dialog.h
                src/core/libraries/invitation_dialog/invitation_dialog_ui.cpp
                src/core/libraries/invitation_dialog/invitation_dialog_ui.h
)

set(VIDEOOUT_LIB src/core/libraries/videoout/buffer.h
                 src/core/libraries/videoout/driver.cpp
                 src/core/libraries/videoout/driver.h
                 src/core/libraries/videoout/video_out.cpp
                 src/core/libraries/videoout/video_out.h
                 src/core/libraries/videoout/videoout_error.h
)

set(PORT_LIBC_INTERNAL_LIB src/core/libraries/libc_internal/libc_internal.cpp
                 src/core/libraries/libc_internal/libc_internal.h
                 src/core/libraries/libc_internal/libc_internal_io.cpp
                 src/core/libraries/libc_internal/libc_internal_io.h
                 src/core/libraries/libc_internal/libc_internal_memory.cpp
                 src/core/libraries/libc_internal/libc_internal_memory.h
                 src/core/libraries/libc_internal/libc_internal_threads.cpp
                 src/core/libraries/libc_internal/libc_internal_threads.h
)

set(IME_LIB src/core/libraries/ime/error_dialog.cpp
            src/core/libraries/ime/error_dialog.h
)

set(PAD_LIB src/core/libraries/pad/pad.cpp
            src/core/libraries/pad/pad.h
            src/core/libraries/pad/pad_errors.h
)

set(PLAYGO_LIB src/core/libraries/playgo/playgo.cpp
               src/core/libraries/playgo/playgo.h
               src/core/libraries/playgo/playgo_types.h
)

set(FIBER_LIB src/core/libraries/fiber/fiber_context.cpp
              src/core/libraries/fiber/fiber.cpp
              src/core/libraries/fiber/fiber.h
              src/core/libraries/fiber/fiber_error.h
)

set(VDEC_LIB src/core/libraries/videodec/video_utils.cpp
             src/core/libraries/videodec/video_utils.h
)

set(NP_LIBS src/core/libraries/np/np_error.h
            src/core/libraries/np/np_common.cpp
            src/core/libraries/np/np_common.h
            src/core/libraries/np/np_manager.cpp
            src/core/libraries/np/np_manager.h
            src/core/libraries/np/np_matching2/np_matching2.cpp
            src/core/libraries/np/np_matching2/np_matching2.h
            src/core/libraries/np/np_matching2/np_matching2_internal.cpp
            src/core/libraries/np/np_matching2/np_matching2_internal.h
            src/core/libraries/np/np_matching2/np_matching2_mm.cpp
            src/core/libraries/np/np_matching2/np_matching2_mm.h
            src/core/libraries/np/np_matching2/np_matching2_signaling.cpp
            src/core/libraries/np/np_matching2/np_matching2_signaling.h
            src/core/libraries/np/np_types2.h
            src/core/libraries/np/np_trophy.cpp
            src/core/libraries/np/np_trophy.h
            src/core/libraries/np/trophy_ui.cpp
            src/core/libraries/np/trophy_ui.h
            src/core/libraries/np/np_auth/np_auth.cpp
            src/core/libraries/np/np_auth/np_auth.h
            src/core/libraries/np/np_auth/np_auth_ctx.h
            src/core/libraries/np/np_sns_facebook_dialog.cpp
            src/core/libraries/np/np_sns_facebook_dialog.h
            src/core/libraries/np/np_handler/np_handler.cpp
            src/core/libraries/np/np_handler/np_handler.h
            src/core/libraries/np/np_handler/np_handler_friends.cpp
            src/core/libraries/np/np_handler/np_handler_auth.cpp
            src/core/libraries/np/np_handler/np_handler_invitation.cpp
            src/core/libraries/np/np_handler/np_handler_score.cpp
            src/core/libraries/np/np_handler/np_handler_trophy.cpp
            src/core/libraries/np/np_handler/np_handler_tus.cpp
            src/core/libraries/np/np_handler/np_handler_web_api.cpp
            src/core/libraries/np/signaling_handler.cpp
            src/core/libraries/np/signaling_handler.h
            src/core/libraries/np/np_commerce/np_commerce.cpp
            src/core/libraries/np/np_commerce/np_commerce.h
            src/core/libraries/np/np_commerce/np_commerce_ui.cpp
            src/core/libraries/np/np_commerce/np_commerce_ui.h
            src/core/libraries/np/np_profile_dialog/np_profile_dialog.cpp
            src/core/libraries/np/np_profile_dialog/np_profile_dialog.h
            src/core/libraries/np/np_profile_dialog/np_profile_dialog_ui.cpp
            src/core/libraries/np/np_profile_dialog/np_profile_dialog_ui.h
            src/core/libraries/np/np_score/np_score.cpp
            src/core/libraries/np/np_score/np_score.h
            src/core/libraries/np/np_score/np_score_ctx.h
            src/core/libraries/np/np_signaling/np_signaling_state.cpp
            src/core/libraries/np/np_signaling/np_signaling_state.h
            src/core/libraries/np/np_signaling/np_signaling_transport.cpp
            src/core/libraries/np/np_signaling/np_signaling_transport.h
            src/core/libraries/np/np_web_api/np_web_api.cpp
            src/core/libraries/np/np_web_api/np_web_api.h
            src/core/libraries/np/np_web_api/np_web_api_internal.cpp
            src/core/libraries/np/np_web_api/np_web_api_internal.h
            src/core/libraries/np/np_tus/np_tus.cpp
            src/core/libraries/np/np_tus/np_tus.h
            src/core/libraries/np/np_tus/np_tus_ctx.h
            src/core/libraries/np/np_utility/np_utility.cpp
            src/core/libraries/np/np_utility/np_utility.h
            src/core/libraries/np/np_utility/np_utility_ctx.h
)

set(MISC_LIBS  src/core/libraries/screenshot/screenshot.cpp
               src/core/libraries/screenshot/screenshot.h
)

set(DEV_TOOLS src/core/devtools/layer.cpp
              src/core/devtools/layer.h
)

set(COMMON src/common/logging/classes.cpp
           src/common/logging/classes.h
           src/common/logging/formatter.h
           src/common/logging/log.cpp
           src/common/logging/log.h
           src/common/logging/log_file_sink.h
           src/common/aes.h
           src/common/alignment.h
           src/common/arch.h
           src/common/assert.cpp
           src/common/assert.h
           src/common/bit_field.h
           src/common/concepts.h
           src/common/cstring.h
           src/common/decoder.cpp
           src/common/decoder.h
           src/common/elf_info.h
           src/common/endian.h
           src/common/enum.h
           src/common/io_file.cpp
           src/common/io_file.h
           src/common/error.cpp
           src/common/error.h
           src/common/fixed_value.h
           src/common/gravity_rush.h
           src/common/native_clock.cpp
           src/common/native_clock.h
           src/common/path_util.cpp
           src/common/path_util.h
           src/common/object_pool.h
           src/common/polyfill_thread.h
           src/common/rdtsc.cpp
           src/common/rdtsc.h
           src/common/scope_exit.h
           src/common/sha1.h
           src/common/shared_first_mutex.h
           src/common/signal_context.h
           src/common/signal_context.cpp
           src/common/singleton.h
           src/common/slab_heap.h
           src/common/slot_vector.cpp
           src/common/slot_vector.h
           src/common/spin_lock.cpp
           src/common/spin_lock.h
           src/common/stb.cpp
           src/common/stb.h
           src/common/string_util.cpp
           src/common/string_util.h
           src/common/thread.cpp
           src/common/thread.h
           src/common/types.h
           src/common/uint128.h
           src/common/va_ctx.h
           src/common/ntapi.h
           src/common/ntapi.cpp
           src/common/memory_patcher.h
           src/common/memory_patcher.cpp
           src/common/multi_level_page_table.h
           ${CMAKE_CURRENT_BINARY_DIR}/src/common/scm_rev.cpp
           src/common/scm_rev.h
)

set(NET_CORE  src/core/net/guest_net.cpp
              src/core/net/guest_net.h
              src/core/net/host_net.cpp
              src/core/net/host_net.h
              src/core/net/p2p_codec.cpp
              src/core/net/p2p_codec.h
              src/core/net/p2p_crypto.cpp
              src/core/net/p2p_crypto.h
              src/core/net/p2p_tcp.cpp
              src/core/net/p2p_tcp.h
              src/core/net/p2p_transport.cpp
              src/core/net/p2p_transport.h
)

set(NET_LIB   src/core/libraries/net/net.cpp
              src/core/libraries/net/net.h
              src/core/libraries/net/net_discovery.cpp
              src/core/libraries/net/net_discovery.h
              src/core/libraries/net/net_error.h
              src/core/libraries/net/net_kernel.cpp
              src/core/libraries/net/net_kernel.h
              src/core/libraries/net/net_log.cpp
              src/core/libraries/net/net_log.h
              src/core/libraries/net/net_p2p.cpp
              src/core/libraries/net/net_p2p.h
              src/core/libraries/net/net_resolver.cpp
              src/core/libraries/net/net_resolver.h
              src/core/libraries/net/net_translate.cpp
              src/core/libraries/net/net_translate.h
              src/core/libraries/net/net_types.h
              src/core/libraries/net/net_util.cpp
              src/core/libraries/net/net_util.h
              src/core/libraries/net/net_upnp.cpp
              src/core/libraries/net/net_upnp.h
)

set(CORE src/core/aerolib/stubs.cpp
         src/core/aerolib/stubs.h
         src/core/aerolib/aerolib.cpp
         src/core/aerolib/aerolib.h
         src/core/address_space.cpp
         src/core/address_space.h
         src/core/file_sys/devices/base_device.cpp
         src/core/file_sys/devices/base_device.h
         src/core/file_sys/devices/logger.cpp
         src/core/file_sys/devices/logger.h
         src/core/file_sys/devices/nop_device.h
         src/core/file_sys/devices/console_device.cpp
         src/core/file_sys/devices/console_device.h
         src/core/file_sys/devices/deci_tty_device.cpp
         src/core/file_sys/devices/deci_tty_device.h
         src/core/file_sys/devices/random_device.cpp
         src/core/file_sys/devices/random_device.h
         src/core/file_sys/devices/rng_device.cpp
         src/core/file_sys/devices/rng_device.h
         src/core/file_sys/devices/urandom_device.cpp
         src/core/file_sys/devices/urandom_device.h
         src/core/file_sys/devices/srandom_device.cpp
         src/core/file_sys/devices/srandom_device.h
         src/core/file_sys/devices/zero_device.cpp
         src/core/file_sys/devices/zero_device.h
         src/core/file_sys/directories/base_directory.cpp
         src/core/file_sys/directories/base_directory.h
         src/core/file_sys/directories/normal_directory.cpp
         src/core/file_sys/directories/normal_directory.h
         src/core/file_sys/directories/pfs_directory.cpp
         src/core/file_sys/directories/pfs_directory.h
         src/core/file_format/psf.cpp
         src/core/file_format/psf.h
         src/core/file_format/playgo_chunk.cpp
         src/core/file_format/playgo_chunk.h
         src/core/file_format/trp.cpp
         src/core/file_format/trp.h
         src/core/file_format/npbind.cpp
         src/core/file_format/npbind.h
         src/core/file_sys/fs.cpp
         src/core/file_sys/fs.h
         src/core/file_sys/ifile.cpp
         src/core/file_sys/ifile.h
         src/core/file_sys/backends/host_fs.cpp
         src/core/file_sys/backends/host_fs.h
         src/core/file_sys/backends/zarchive_fs.cpp
         src/core/file_sys/backends/zarchive_fs.h
         src/core/loader/dwarf.cpp
         src/core/loader/dwarf.h
         src/core/loader/elf.cpp
         src/core/loader/elf.h
         src/core/loader/symbols_resolver.h
         src/core/loader/symbols_resolver.cpp
         src/core/libraries/libs.h
         src/core/libraries/libs.cpp
         ${AVPLAYER_LIB}
         ${AUDIO_LIB}
         ${GNM_LIB}
         ${KERNEL_LIB}
         ${NETWORK_LIBS}
         ${SYSTEM_LIBS}
         ${PORT_LIBC_INTERNAL_LIB}
         ${PAD_LIB}
         ${VIDEOOUT_LIB}
         ${NP_LIBS}
         ${PLAYGO_LIB}
         ${MISC_LIBS}
         ${IME_LIB}
         ${VDEC_LIB}
         ${DEV_TOOLS}
         src/core/debug_state.cpp
         src/core/debug_state.h
         src/core/debugger.cpp
         src/core/debugger.h
         src/core/linker.cpp
         src/core/linker.h
         src/core/memory.cpp
         src/core/memory.h
         src/core/module.cpp
         src/core/module.h
         src/core/recompiled/recompiled.cpp
         src/core/recompiled/recompiled.h
         src/core/signals.cpp
         src/core/signals.h
         src/core/thread.cpp
         src/core/thread.h
         src/core/tls.cpp
         src/core/tls.h
         src/core/port_state.cpp
         src/core/port_state.h
         src/core/port_settings.cpp
         src/core/port_settings.h
         src/core/user_manager.cpp
         src/core/user_manager.h
         src/core/user_settings.cpp
         src/core/user_settings.h
         ${FIBER_LIB}
         ${NET_CORE}
         ${NET_LIB}
)

if (ARCHITECTURE STREQUAL "x86_64")
    set(CORE ${CORE}
             src/core/cpu_patches.cpp
             src/core/cpu_patches.h)
endif()

set(GRAPHICS src/graphics/amdgpu/pixel_format.cpp
               src/graphics/amdgpu/pixel_format.h
               src/graphics/amdgpu/resource.h
               src/graphics/amdgpu/tiling.cpp
               src/graphics/amdgpu/tiling.h
               src/graphics/renderer_vulkan/liverpool_to_vk.cpp
               src/graphics/renderer_vulkan/liverpool_to_vk.h
               src/graphics/renderer_vulkan/vk_common.cpp
               src/graphics/renderer_vulkan/vk_common.h
)

set(IMGUI src/imgui/imgui_config.h
          src/imgui/imgui_layer.h
          src/imgui/imgui_std.h
          src/imgui/imgui_texture.h
          src/imgui/invitation_prompt_layer.h
          src/imgui/shadnet_notifications_layer.h
          src/imgui/notifications_layer.cpp
          src/imgui/notifications_layer.h
          src/imgui/trophy_list_layer.cpp
          src/imgui/trophy_list_layer.h
          src/imgui/renderer/imgui_core.cpp
          src/imgui/renderer/imgui_core.h
          src/imgui/renderer/imgui_impl_sdl3.cpp
          src/imgui/renderer/imgui_impl_sdl3.h
          src/imgui/renderer/font_data.cpp
          src/imgui/renderer/font_data.h
          src/imgui/renderer/font_stack.cpp
          src/imgui/renderer/font_stack.h
          src/imgui/renderer/texture_manager.cpp
          src/imgui/renderer/texture_manager.h
)

set(INPUT src/input/controller.cpp
          src/input/controller.h
          src/input/selected_pad.cpp
          src/input/selected_pad.h
          src/input/steam_overlay.cpp
          src/input/steam_overlay.h
          src/input/valve_keys.cpp
          src/input/valve_keys.h
          src/input/game_functions.cpp
          src/input/game_functions.h
          src/input/pad_bindings.cpp
          src/input/pad_bindings.h
          src/input/controller_state.cpp
          src/input/input_handler.cpp
          src/input/input_handler.h
          src/input/input_mouse.cpp
          src/input/input_mouse.h
          src/input/menu_keys.cpp
          src/input/menu_keys.h
          src/input/pad_speaker.cpp
          src/input/pad_speaker.h
          src/input/sbc_encoder.cpp
          src/input/sbc_encoder.h
          src/input/mouse_look.cpp
          src/input/mouse_look.h
)

set(PORT src/GRRport.cpp
         src/GRRport.h
         src/sdl_window.h
         src/sdl_window.cpp
)

# shadNet protobuf generation
set(SHADNET_PROTO_OUT "${CMAKE_CURRENT_BINARY_DIR}/shadnet_proto_gen")
file(MAKE_DIRECTORY "${SHADNET_PROTO_OUT}")
add_custom_command(
    OUTPUT
        "${SHADNET_PROTO_OUT}/shadnet.pb.cc"
        "${SHADNET_PROTO_OUT}/shadnet.pb.h"
    COMMAND protobuf::protoc
        "--proto_path=${CMAKE_CURRENT_SOURCE_DIR}/src/shadnet"
        "--cpp_out=${SHADNET_PROTO_OUT}"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/shadnet/shadnet.proto"
    DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/shadnet/shadnet.proto"
    COMMENT "Generating shadnet protobuf sources"
    VERBATIM
)

set(SHADNET src/shadnet/client.cpp
            src/shadnet/client.h
            src/shadnet/proxy.cpp
            src/shadnet/proxy.h
            src/shadnet/proxy_client.h
            src/shadnet/server_probe.cpp
            src/shadnet/server_probe.h
            "${SHADNET_PROTO_OUT}/shadnet.pb.cc"
)
if (APPLE)
    list(APPEND PORT src/sdl_window_apple.mm)
endif()


add_executable(grrport
    ${IMGUI}
    ${INPUT}
    ${COMMON}
    ${CORE}
    ${GRAPHICS}
    ${PORT}
    ${SHADNET}
    src/main.cpp
    src/GRRport.cpp
    src/GRRport.h
    src/sdl_window.h
    src/sdl_window.cpp
)

create_target_directory_groups(grrport)

target_link_libraries(grrport PRIVATE spdlog::spdlog)
target_link_libraries(grrport PRIVATE magic_enum::magic_enum fmt::fmt tsl::robin_map xbyak::xbyak FFmpeg::ffmpeg Dear_ImGui ZLIB::ZLIB)
target_link_libraries(grrport PRIVATE Boost::headers GPUOpen::VulkanMemoryAllocator LibAtrac9 Vulkan::Headers xxHash::xxhash Zydis::Zydis SDL3::SDL3 pugixml::pugixml)
target_link_libraries(grrport PRIVATE stb::headers lfreist-hwinfo::hwinfo nlohmann_json::nlohmann_json miniz::miniz CLI11::CLI11 OpenAL::OpenAL Cpp_Httplib miniupnpc::miniupnpc)
target_link_libraries(grrport PRIVATE Freetype::Freetype)
target_link_libraries(grrport PRIVATE libprotobuf)
target_link_libraries(grrport PRIVATE ZArchive::zarchive)
target_link_libraries(grrport PRIVATE zstd::libzstd)
target_include_directories(grrport PRIVATE "${SHADNET_PROTO_OUT}")

if (ENABLE_RECOMPILED_MODE)
    if (NOT EXISTS "${CPU_RUNTIME_DIR}/src/cpu/guest_cpu.h")
        message(FATAL_ERROR "Recompiled mode: CPU_RUNTIME_DIR must name the CPU runtime library's checkout")
    endif()
    # The library's own build: C11 with GNU extensions, its x86-64 paths enabled on Linux too.
    file(GLOB CPU_RUNTIME_SOURCES "${CPU_RUNTIME_DIR}/src/cpu/*.c")
    add_library(cpu_runtime STATIC ${CPU_RUNTIME_SOURCES} "${CPU_RUNTIME_DIR}/src/cpu/hostcall.S")
    target_include_directories(cpu_runtime PUBLIC "${CPU_RUNTIME_DIR}/src/cpu")
    # GRRport's Zydis tells a displacement's presence by its size (Zydis 4.1: has_displacement).
    target_compile_definitions(cpu_runtime PRIVATE HAVE_GUEST_CPU=1 _GNU_SOURCE has_displacement=size)
    target_compile_options(cpu_runtime PRIVATE $<$<COMPILE_LANGUAGE:C>:-std=gnu11> -Wno-unused-parameter)
    if (ARCHITECTURE STREQUAL "x86_64")
        target_compile_options(cpu_runtime PRIVATE -mcx16)
    endif()
    target_link_libraries(cpu_runtime PRIVATE Zydis::Zydis ${CMAKE_DL_LIBS} m)
    target_link_libraries(grrport PRIVATE cpu_runtime)
    target_compile_definitions(grrport PRIVATE ENABLE_RECOMPILED_MODE)
    # The libraries' build on the player's machine, which the app's generator makes.
    target_sources(grrport PRIVATE src/core/recompiled/build.cpp src/core/recompiled/build.h)
endif()

if (NOT ARCHITECTURE STREQUAL "x86_64")
    # The hooks' code is x86-64 on every host. Xbyak takes 32-bit mode on any other host CPU
    # unless told.
    target_compile_definitions(grrport PRIVATE XBYAK64)
endif()

if (${CMAKE_SYSTEM_NAME} STREQUAL "FreeBSD")
    target_link_libraries(grrport PRIVATE "/usr/local/lib/libuuid.so")
endif()

target_compile_definitions(grrport PRIVATE IMGUI_USER_CONFIG="imgui/imgui_config.h")
target_compile_definitions(Dear_ImGui PRIVATE IMGUI_USER_CONFIG="${PROJECT_SOURCE_DIR}/src/imgui/imgui_config.h")

if (${CMAKE_SYSTEM_NAME} STREQUAL "Linux")
    target_link_libraries(grrport PRIVATE uuid)
endif()

if (APPLE)
    if (NOT ENABLE_SYSTEM_VULKAN)
        # Bundle Vulkan loader and KosmicKrisp driver with the port.
        set_property(TARGET grrport APPEND PROPERTY BUILD_RPATH "@executable_path")

        set(LOADER_DEST "${CMAKE_CURRENT_BINARY_DIR}/libvulkan.dylib")
        set(DRIVER_DEST "${CMAKE_CURRENT_BINARY_DIR}/libvulkan_kosmickrisp.dylib")
        set(ICD_DEST "${CMAKE_CURRENT_BINARY_DIR}/kosmickrisp_mesa_icd.json")

        add_custom_command(
            OUTPUT ${LOADER_DEST}
            DEPENDS ${VULKAN_LOADER_PATH} vulkan
            COMMAND ${CMAKE_COMMAND} -E copy ${VULKAN_LOADER_PATH} ${LOADER_DEST})
        add_custom_command(
            OUTPUT ${DRIVER_DEST}
            DEPENDS ${VULKAN_DRIVER_PATH} kosmickrisp
            COMMAND ${CMAKE_COMMAND} -E copy ${VULKAN_DRIVER_PATH} ${DRIVER_DEST})
        add_custom_command(
            OUTPUT ${ICD_DEST}
            DEPENDS ${VULKAN_ICD_PATH} kosmickrisp
            COMMAND ${CMAKE_COMMAND} -E copy ${VULKAN_ICD_PATH} ${ICD_DEST})

        add_custom_target(CopyVulkanDriver DEPENDS ${LOADER_DEST} ${DRIVER_DEST} ${ICD_DEST})
        add_dependencies(grrport CopyVulkanDriver)
    endif()

    if (ARCHITECTURE STREQUAL "x86_64")
        # Reserve system-managed memory space.
        target_link_options(grrport PRIVATE -Wl,-ld_classic,-no_pie,-no_fixup_chains,-no_huge,-pagezero_size,0x4000,-segaddr,TCB_SPACE,0x4000,-segaddr,SYSTEM_MANAGED,0x400000,-segaddr,SYSTEM_RESERVED,0x7FFFFC000,-segaddr,USER_AREA,0x7000000000,-image_base,0x700000000000)
    endif()

    # Replacement for std::chrono::time_zone
    target_link_libraries(grrport PRIVATE date::date-tz epoll-shim)

    # Create and embed Info.plist
    set(INFO_PLIST_PATH ${CMAKE_CURRENT_BINARY_DIR}/src/dist/Info.plist)
    configure_file(${CMAKE_CURRENT_SOURCE_DIR}/src/dist/MacOSBundleInfo.plist.in ${INFO_PLIST_PATH})
    target_link_options(grrport PRIVATE LINKER:-sectcreate,__TEXT,__info_plist,${INFO_PLIST_PATH})
elseif (${CMAKE_SYSTEM_NAME} STREQUAL "FreeBSD")
    target_link_libraries(grrport PRIVATE date::date-tz epoll-shim)
endif()

if (WIN32)
    target_link_libraries(grrport PRIVATE mincore wepoll wbemuuid)

    if (MSVC)
        # MSVC likes putting opinions on what people can use, disable:
        add_compile_definitions(_CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE _SCL_SECURE_NO_WARNINGS)
    endif()

    add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN)

    if (MSVC)
        # Needed for conflicts with time.h of windows.h
        add_compile_definitions(_TIMESPEC_DEFINED)
    endif()

    # Target Windows 10 RS5
    add_compile_definitions(NTDDI_VERSION=0x0A000006 _WIN32_WINNT=0x0A00 WINVER=0x0A00)

    if (MSVC)
        target_link_libraries(grrport PRIVATE clang_rt.builtins-x86_64.lib)
    endif()

    # Disable ASLR so we can reserve the user area
    if (MSVC)
        target_link_options(grrport PRIVATE /DYNAMICBASE:NO)
    else()
        target_link_options(grrport PRIVATE -Wl,--disable-dynamicbase)
    endif()

    # Increase stack commit area (Needed, otherwise there are crashes)
    if (MSVC)
        target_link_options(grrport PRIVATE /STACK:0x200000,0x200000)
    else()
        target_link_options(grrport PRIVATE -Wl,--stack,2097152)
    endif()

    # Change base image address
    if (MSVC)
        target_link_options(grrport PRIVATE /BASE:0x700000000000)
    else()
        target_link_options(grrport PRIVATE -Wl,--image-base=0x700000000000)
    endif()
endif()

if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(grrport PRIVATE
        LINKER:--version-script=${CMAKE_CURRENT_SOURCE_DIR}/src/dist/exports.map)
    set_property(TARGET grrport APPEND PROPERTY
        LINK_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/dist/exports.map)
endif()

if (WIN32)
    target_sources(grrport PRIVATE src/dist/grrport.rc)
endif()

if (NOT MSVC)
    target_compile_options(grrport PRIVATE -Wno-invalid-offsetof)
endif()

# Codegen items for the Linux and Windows builds; macOS keeps upstream's defaults.
if (NOT APPLE)
    # The toolchains emit stack-protector canaries by default, in most hot prologues and epilogues.
    # Hardening is traded for that time. clang-cl takes the MSVC spelling.
    if (MSVC)
        target_compile_options(grrport PRIVATE /GS-)
    else()
        target_compile_options(grrport PRIVATE -fno-stack-protector)
    endif()
endif()

add_compile_definitions(BOOST_ASIO_STANDALONE)

target_include_directories(grrport PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

include("${CMAKE_CURRENT_SOURCE_DIR}/src/graphics/grrport/grrport.cmake")
include("${CMAKE_CURRENT_SOURCE_DIR}/src/graphics/grr_fsr3/grr_fsr3.cmake")
include("${CMAKE_CURRENT_SOURCE_DIR}/src/core/prompt_packs/prompt_packs.cmake")

# embed resources

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/CMakeRC.cmake")
cmrc_add_resource_library(embedded-resources
        ALIAS res::embedded
        NAMESPACE res
        src/resources/bronze.png
        src/resources/gold.png
        src/resources/platinum.png
        src/resources/grrport.png
        src/resources/launcher/logo.png
        src/resources/silver.png
        src/resources/trophy.wav)
target_link_libraries(grrport PRIVATE res::embedded)
include("${CMAKE_CURRENT_SOURCE_DIR}/src/launcher/launcher.cmake")
include("${CMAKE_CURRENT_SOURCE_DIR}/src/core/game_check/game_check.cmake")
include("${CMAKE_CURRENT_SOURCE_DIR}/src/core/language/language.cmake")

# ImGui resources
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/src/imgui/renderer)
add_dependencies(grrport ImGui_Resources)
target_include_directories(grrport PRIVATE ${IMGUI_RESOURCES_INCLUDE})


# Install rules
install(TARGETS grrport BUNDLE DESTINATION .)
