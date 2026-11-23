# SPDX-FileCopyrightText: Copyright 2026 GRRport
# SPDX-License-Identifier: GPL-2.0-or-later

target_sources(shadps4 PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/game_check.cpp
    ${CMAKE_CURRENT_LIST_DIR}/game_check.h
    ${CMAKE_CURRENT_LIST_DIR}/game_patches.cpp
    ${CMAKE_CURRENT_LIST_DIR}/game_patches.h)

# The Gravity Rush 2 patches, with their on and off flags, are part of the executable.
cmrc_add_resource_library(grrport-patches
    ALIAS res::grrport_patches
    NAMESPACE grrport_patches
    src/resources/patches/GravityDaze2-Orbis.xml)
target_link_libraries(shadps4 PRIVATE res::grrport_patches)

# GR2Launcher's GR2 packs: button prompts and input presets for each pad type, and the Halloween
# photo items. The executable writes them to the user folder before the game starts.
file(GLOB_RECURSE GRRPORT_PROMPT_MODS RELATIVE ${CMAKE_SOURCE_DIR} CONFIGURE_DEPENDS
    ${CMAKE_SOURCE_DIR}/src/resources/prompt_mods/GR2/*)
cmrc_add_resource_library(grrport-prompt-mods
    ALIAS res::grrport_prompt_mods
    NAMESPACE grrport_prompt_mods
    ${GRRPORT_PROMPT_MODS})
target_link_libraries(shadps4 PRIVATE res::grrport_prompt_mods)
