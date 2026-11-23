# SPDX-FileCopyrightText: Copyright 2026 GRRport
# SPDX-License-Identifier: GPL-2.0-or-later

# Gravity Rush Remastered's renderer: its sources, and its shaders, which target Vulkan 1.2 and
# use no 64-bit integers.
target_sources(grrport PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/device.cpp
    ${CMAKE_CURRENT_LIST_DIR}/device.h
    ${CMAKE_CURRENT_LIST_DIR}/frame_capture.cpp
    ${CMAKE_CURRENT_LIST_DIR}/frame_capture.h
    ${CMAKE_CURRENT_LIST_DIR}/meshes.cpp
    ${CMAKE_CURRENT_LIST_DIR}/meshes.h
    ${CMAKE_CURRENT_LIST_DIR}/renderer.cpp
    ${CMAKE_CURRENT_LIST_DIR}/renderer.h
    ${CMAKE_CURRENT_LIST_DIR}/scene.h
    ${CMAKE_CURRENT_LIST_DIR}/scene_ring.cpp
    ${CMAKE_CURRENT_LIST_DIR}/scene_ring.h)

set(GRR_DIR ${CMAKE_CURRENT_LIST_DIR})
set(GRR_SHADER_DIR ${GRRPORT_SHADER_INCLUDE}/video_core/grrport/grr/shaders)

function(grr_add_shader FILENAME SHADER_NAME)
    set(HEADER_FILE ${GRR_SHADER_DIR}/${SHADER_NAME}.h)
    set(DEPFILE ${HEADER_FILE}.d)
    string(TOUPPER ${SHADER_NAME} SYMBOL)
    add_custom_command(
        OUTPUT ${HEADER_FILE}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${GRR_SHADER_DIR}
        COMMAND ${GRRPORT_GLSLANG} --target-env vulkan1.2
                -o ${HEADER_FILE} --vn ${SYMBOL} --depfile ${DEPFILE}
                ${GRR_DIR}/shaders/${FILENAME}
        COMMAND ${CMAKE_COMMAND} "-DHEADER_FILE=${HEADER_FILE}"
                -P ${GRR_DIR}/check_no_int64.cmake
        COMMAND ${CMAKE_COMMAND} "-DHEADER_FILE=${HEADER_FILE}" -P ${GRRPORT_HEADER_SCRIPT}
        DEPENDS ${GRRPORT_GLSLANG} ${GRR_DIR}/shaders/${FILENAME}
                ${GRR_DIR}/check_no_int64.cmake ${GRRPORT_HEADER_SCRIPT}
        DEPFILE ${DEPFILE}
        BYPRODUCTS ${DEPFILE}
        COMMENT "Building GRRport shader grr/${FILENAME}"
        VERBATIM)
    set(GRRPORT_SHADER_HEADERS ${GRRPORT_SHADER_HEADERS} ${HEADER_FILE} PARENT_SCOPE)
endfunction()

grr_add_shader(debug.vert grr_debug_vert)
grr_add_shader(debug.frag grr_debug_frag)
grr_add_shader(mesh.vert grr_mesh_vert)
grr_add_shader(mesh.frag grr_mesh_frag)
