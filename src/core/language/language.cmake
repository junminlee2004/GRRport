# SPDX-FileCopyrightText: Copyright 2026 GRRport
# SPDX-License-Identifier: GPL-2.0-or-later

target_sources(grrport PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/language.cpp
    ${CMAKE_CURRENT_LIST_DIR}/language.h)

# A table for each console language but English, from the English text to its own.
file(GLOB GRRPORT_LANGUAGES RELATIVE ${CMAKE_SOURCE_DIR} CONFIGURE_DEPENDS
    ${CMAKE_SOURCE_DIR}/src/resources/languages/*.json)
cmrc_add_resource_library(grrport-languages
    ALIAS res::grrport_languages
    NAMESPACE grrport_languages
    ${GRRPORT_LANGUAGES})
target_link_libraries(grrport PRIVATE res::grrport_languages)
