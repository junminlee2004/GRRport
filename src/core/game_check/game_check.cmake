# SPDX-FileCopyrightText: Copyright 2026 GRRport
# SPDX-License-Identifier: GPL-2.0-or-later

target_sources(grrport PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/frame_rate_lua.cpp
    ${CMAKE_CURRENT_LIST_DIR}/frame_rate_lua.h
    ${CMAKE_CURRENT_LIST_DIR}/game_check.cpp
    ${CMAKE_CURRENT_LIST_DIR}/game_check.h
    ${CMAKE_CURRENT_LIST_DIR}/game_patches.cpp
    ${CMAKE_CURRENT_LIST_DIR}/game_patches.h)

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

# GR2Launcher's GR2 packs: button prompts and input presets for each pad type, and the Halloween
# photo items. The executable writes them to the user folder before the game starts.
file(GLOB_RECURSE GRRPORT_PROMPT_MODS RELATIVE ${CMAKE_SOURCE_DIR} CONFIGURE_DEPENDS
    ${CMAKE_SOURCE_DIR}/src/resources/prompt_mods/GR2/*)
cmrc_add_resource_library(grrport-prompt-mods
    ALIAS res::grrport_prompt_mods
    NAMESPACE grrport_prompt_mods
    ${GRRPORT_PROMPT_MODS})
target_link_libraries(grrport PRIVATE res::grrport_prompt_mods)
