# SPDX-FileCopyrightText: Copyright 2026 GRRport
# SPDX-License-Identifier: GPL-2.0-or-later

target_sources(grrport PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/crash_catcher.cpp
    ${CMAKE_CURRENT_LIST_DIR}/crash_catcher.h
    ${CMAKE_CURRENT_LIST_DIR}/device.h
    ${CMAKE_CURRENT_LIST_DIR}/fault_report.cpp
    ${CMAKE_CURRENT_LIST_DIR}/fault_report.h
    ${CMAKE_CURRENT_LIST_DIR}/frame_stats.cpp
    ${CMAKE_CURRENT_LIST_DIR}/frame_stats.h
    ${CMAKE_CURRENT_LIST_DIR}/gpu_features.cpp
    ${CMAKE_CURRENT_LIST_DIR}/gpu_features.h
    ${CMAKE_CURRENT_LIST_DIR}/held_space.h
    ${CMAKE_CURRENT_LIST_DIR}/grrport.cpp
    ${CMAKE_CURRENT_LIST_DIR}/grrport.h
    ${CMAKE_CURRENT_LIST_DIR}/hooks.cpp
    ${CMAKE_CURRENT_LIST_DIR}/hooks.h
    ${CMAKE_CURRENT_LIST_DIR}/imgui_relay.cpp
    ${CMAKE_CURRENT_LIST_DIR}/imgui_relay.h
    ${CMAKE_CURRENT_LIST_DIR}/memory.cpp
    ${CMAKE_CURRENT_LIST_DIR}/memory.h
    ${CMAKE_CURRENT_LIST_DIR}/overlays.cpp
    ${CMAKE_CURRENT_LIST_DIR}/overlays.h
    ${CMAKE_CURRENT_LIST_DIR}/pipelines.cpp
    ${CMAKE_CURRENT_LIST_DIR}/pipelines.h
    ${CMAKE_CURRENT_LIST_DIR}/screenshot.cpp
    ${CMAKE_CURRENT_LIST_DIR}/screenshot.h
    ${CMAKE_CURRENT_LIST_DIR}/settings.cpp
    ${CMAKE_CURRENT_LIST_DIR}/settings.h
    ${CMAKE_CURRENT_LIST_DIR}/splash.cpp
    ${CMAKE_CURRENT_LIST_DIR}/splash.h
    ${CMAKE_CURRENT_LIST_DIR}/splash_text.cpp
    ${CMAKE_CURRENT_LIST_DIR}/splash_text.h
    ${CMAKE_CURRENT_LIST_DIR}/start_error.cpp
    ${CMAKE_CURRENT_LIST_DIR}/start_error.h
    ${CMAKE_CURRENT_LIST_DIR}/swapchain.cpp
    ${CMAKE_CURRENT_LIST_DIR}/swapchain.h
    ${CMAKE_CURRENT_LIST_DIR}/vblank.cpp
    ${CMAKE_CURRENT_LIST_DIR}/vblank.h
    ${CMAKE_CURRENT_LIST_DIR}/window.cpp
    ${CMAKE_CURRENT_LIST_DIR}/window.h)

# The renderer's shaders.
if (TARGET glslang-standalone)
    set(GRRPORT_GLSLANG glslang-standalone)
elseif (TARGET glslang::glslang-standalone)
    set(GRRPORT_GLSLANG glslang::glslang-standalone)
endif()
set(GRRPORT_SHADER_INCLUDE ${CMAKE_CURRENT_BINARY_DIR}/grrport_shaders/include)
set(GRRPORT_SHADER_HEADERS "")
include(${CMAKE_CURRENT_LIST_DIR}/grr/grr.cmake)
add_custom_target(grrport_shaders DEPENDS ${GRRPORT_SHADER_HEADERS})
target_include_directories(grrport PRIVATE ${GRRPORT_SHADER_INCLUDE})
add_dependencies(grrport grrport_shaders)
