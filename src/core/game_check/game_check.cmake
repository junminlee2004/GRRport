# SPDX-FileCopyrightText: Copyright 2026 GRRport
# SPDX-License-Identifier: GPL-2.0-or-later

target_sources(grrport PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/dump_check.cpp
    ${CMAKE_CURRENT_LIST_DIR}/dump_check.h
    ${CMAKE_CURRENT_LIST_DIR}/frame_rate_lua.cpp
    ${CMAKE_CURRENT_LIST_DIR}/frame_rate_lua.h
    ${CMAKE_CURRENT_LIST_DIR}/game_check.cpp
    ${CMAKE_CURRENT_LIST_DIR}/game_check.h
    ${CMAKE_CURRENT_LIST_DIR}/game_patches.cpp
    ${CMAKE_CURRENT_LIST_DIR}/game_patches.h
    ${CMAKE_CURRENT_LIST_DIR}/start_report.cpp
    ${CMAKE_CURRENT_LIST_DIR}/start_report.h
    ${CMAKE_CURRENT_LIST_DIR}/trophy_list.cpp
    ${CMAKE_CURRENT_LIST_DIR}/trophy_list.h)

# The Gravity Rush Remastered patches, with their on and off flags, are part of the executable,
# with the Lua code the frame rate fixes add to the game's own scripts.
cmrc_add_resource_library(grrport-patches
    ALIAS res::grrport_patches
    NAMESPACE grrport_patches
    src/resources/patches/GravityRushRemastered-Orbis.xml
    src/resources/patches/frame_rate/pacing_comic.lua
    src/resources/patches/frame_rate/pacing_data.lua
    src/resources/patches/frame_rate/pacing_wait.lua)
target_link_libraries(grrport PRIVATE res::grrport_patches)

# The button prompt packs, a folder for each layout, are part of the executable.
file(GLOB_RECURSE GRRPORT_PROMPT_MODS RELATIVE ${CMAKE_SOURCE_DIR} CONFIGURE_DEPENDS
    ${CMAKE_SOURCE_DIR}/src/resources/prompt_mods/GRR/*)
cmrc_add_resource_library(grrport-prompt-mods
    ALIAS res::grrport_prompt_mods
    NAMESPACE grrport_prompt_mods
    ${GRRPORT_PROMPT_MODS})
target_link_libraries(grrport PRIVATE res::grrport_prompt_mods)
