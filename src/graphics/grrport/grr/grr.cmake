# SPDX-FileCopyrightText: Copyright 2026 GRRport
# SPDX-License-Identifier: GPL-2.0-or-later

# Gravity Rush Remastered's renderer: its sources, and its shaders, which target Vulkan 1.2 and
# use no 64-bit integers.
target_sources(grrport PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/back_prompts.cpp
    ${CMAKE_CURRENT_LIST_DIR}/back_prompts.h
    ${CMAKE_CURRENT_LIST_DIR}/clock.cpp
    ${CMAKE_CURRENT_LIST_DIR}/clock.h
    ${CMAKE_CURRENT_LIST_DIR}/casters.cpp
    ${CMAKE_CURRENT_LIST_DIR}/casters.h
    ${CMAKE_CURRENT_LIST_DIR}/comics.cpp
    ${CMAKE_CURRENT_LIST_DIR}/comics.h
    ${CMAKE_CURRENT_LIST_DIR}/costumes.cpp
    ${CMAKE_CURRENT_LIST_DIR}/costumes.h
    ${CMAKE_CURRENT_LIST_DIR}/cull.cpp
    ${CMAKE_CURRENT_LIST_DIR}/cull.h
    ${CMAKE_CURRENT_LIST_DIR}/device.cpp
    ${CMAKE_CURRENT_LIST_DIR}/dof.cpp
    ${CMAKE_CURRENT_LIST_DIR}/dof.h
    ${CMAKE_CURRENT_LIST_DIR}/exposure.cpp
    ${CMAKE_CURRENT_LIST_DIR}/exposure.h
    ${CMAKE_CURRENT_LIST_DIR}/device.h
    ${CMAKE_CURRENT_LIST_DIR}/field_of_view.cpp
    ${CMAKE_CURRENT_LIST_DIR}/field_of_view.h
    ${CMAKE_CURRENT_LIST_DIR}/buttons.cpp
    ${CMAKE_CURRENT_LIST_DIR}/buttons.h
    ${CMAKE_CURRENT_LIST_DIR}/frame_capture.cpp
    ${CMAKE_CURRENT_LIST_DIR}/frame_capture.h
    ${CMAKE_CURRENT_LIST_DIR}/frame_generation.cpp
    ${CMAKE_CURRENT_LIST_DIR}/frame_generation.h
    ${CMAKE_CURRENT_LIST_DIR}/low_latency.cpp
    ${CMAKE_CURRENT_LIST_DIR}/low_latency.h
    ${CMAKE_CURRENT_LIST_DIR}/game_work.cpp
    ${CMAKE_CURRENT_LIST_DIR}/game_work.h
    ${CMAKE_CURRENT_LIST_DIR}/hud.cpp
    ${CMAKE_CURRENT_LIST_DIR}/hud.h
    ${CMAKE_CURRENT_LIST_DIR}/loading_tip.cpp
    ${CMAKE_CURRENT_LIST_DIR}/loading_tip.h
    ${CMAKE_CURRENT_LIST_DIR}/loose_files.cpp
    ${CMAKE_CURRENT_LIST_DIR}/loose_files.h
    ${CMAKE_CURRENT_LIST_DIR}/menu_mouse.cpp
    ${CMAKE_CURRENT_LIST_DIR}/menu_mouse.h
    ${CMAKE_CURRENT_LIST_DIR}/meshes.cpp
    ${CMAKE_CURRENT_LIST_DIR}/meshes.h
    ${CMAKE_CURRENT_LIST_DIR}/motion.cpp
    ${CMAKE_CURRENT_LIST_DIR}/motion.h
    ${CMAKE_CURRENT_LIST_DIR}/mouse_camera.cpp
    ${CMAKE_CURRENT_LIST_DIR}/mouse_camera.h
    ${CMAKE_CURRENT_LIST_DIR}/particles.cpp
    ${CMAKE_CURRENT_LIST_DIR}/particles.h
    ${CMAKE_CURRENT_LIST_DIR}/pause_menu.cpp
    ${CMAKE_CURRENT_LIST_DIR}/pause_menu.h
    ${CMAKE_CURRENT_LIST_DIR}/region.cpp
    ${CMAKE_CURRENT_LIST_DIR}/region.h
    ${CMAKE_CURRENT_LIST_DIR}/renderer.cpp
    ${CMAKE_CURRENT_LIST_DIR}/renderer.h
    ${CMAKE_CURRENT_LIST_DIR}/scene.h
    ${CMAKE_CURRENT_LIST_DIR}/scene_ring.cpp
    ${CMAKE_CURRENT_LIST_DIR}/scene_ring.h
    ${CMAKE_CURRENT_LIST_DIR}/scripts.cpp
    ${CMAKE_CURRENT_LIST_DIR}/scripts.h
    ${CMAKE_CURRENT_LIST_DIR}/serial_table.h
    ${CMAKE_CURRENT_LIST_DIR}/settings_page.cpp
    ${CMAKE_CURRENT_LIST_DIR}/settings_page.h
    ${CMAKE_CURRENT_LIST_DIR}/settings_picture.cpp
    ${CMAKE_CURRENT_LIST_DIR}/settings_picture.h
    ${CMAKE_CURRENT_LIST_DIR}/screen.cpp
    ${CMAKE_CURRENT_LIST_DIR}/screen.h
    ${CMAKE_CURRENT_LIST_DIR}/shake.cpp
    ${CMAKE_CURRENT_LIST_DIR}/shake.h
    ${CMAKE_CURRENT_LIST_DIR}/ssao.cpp
    ${CMAKE_CURRENT_LIST_DIR}/ssao.h
    ${CMAKE_CURRENT_LIST_DIR}/steps.cpp
    ${CMAKE_CURRENT_LIST_DIR}/steps.h
    ${CMAKE_CURRENT_LIST_DIR}/sun_range.cpp
    ${CMAKE_CURRENT_LIST_DIR}/sun_range.h
    ${CMAKE_CURRENT_LIST_DIR}/sway.cpp
    ${CMAKE_CURRENT_LIST_DIR}/sway.h
    ${CMAKE_CURRENT_LIST_DIR}/texts.cpp
    ${CMAKE_CURRENT_LIST_DIR}/texts.h
    ${CMAKE_CURRENT_LIST_DIR}/textures.cpp
    ${CMAKE_CURRENT_LIST_DIR}/textures.h
    ${CMAKE_CURRENT_LIST_DIR}/tilt.cpp
    ${CMAKE_CURRENT_LIST_DIR}/tilt.h
    ${CMAKE_CURRENT_LIST_DIR}/touch.cpp
    ${CMAKE_CURRENT_LIST_DIR}/touch.h
    ${CMAKE_CURRENT_LIST_DIR}/title_comic.cpp
    ${CMAKE_CURRENT_LIST_DIR}/title_comic.h
    ${CMAKE_CURRENT_LIST_DIR}/title_exit.cpp
    ${CMAKE_CURRENT_LIST_DIR}/title_exit.h
    ${CMAKE_CURRENT_LIST_DIR}/upscale_passes.cpp
    ${CMAKE_CURRENT_LIST_DIR}/upscale_passes.h
    ${CMAKE_CURRENT_LIST_DIR}/upscaler.cpp
    ${CMAKE_CURRENT_LIST_DIR}/upscaler.h
    ${CMAKE_CURRENT_LIST_DIR}/vita_menus.cpp
    ${CMAKE_CURRENT_LIST_DIR}/vita_menus.h)

set(GRR_DIR ${CMAKE_CURRENT_LIST_DIR})
set(GRR_SHADER_DIR ${GRRPORT_SHADER_INCLUDE}/graphics/grrport/grr/shaders)

# Further arguments are preprocessor definitions, NAME=VALUE. glslang compiles the shader to a
# module, spirv-opt optimises it (AMD's pre-RDNA compiler can take minutes to hours per pipeline on
# glslang's output), and the module's words become a header.
function(grr_add_shader FILENAME SHADER_NAME)
    set(HEADER_FILE ${GRR_SHADER_DIR}/${SHADER_NAME}.h)
    set(SPIRV_FILE ${GRR_SHADER_DIR}/${SHADER_NAME}.spv)
    set(DEPFILE ${SPIRV_FILE}.d)
    string(TOUPPER ${SHADER_NAME} SYMBOL)
    list(TRANSFORM ARGN PREPEND "-D" OUTPUT_VARIABLE DEFINITIONS)
    add_custom_command(
        OUTPUT ${SPIRV_FILE} ${HEADER_FILE}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${GRR_SHADER_DIR}
        COMMAND ${GRRPORT_GLSLANG} --target-env vulkan1.2
                -o ${SPIRV_FILE} --depfile ${DEPFILE} ${DEFINITIONS}
                ${GRR_DIR}/shaders/${FILENAME}
        COMMAND spirv-opt -O ${SPIRV_FILE} -o ${SPIRV_FILE}
        COMMAND ${CMAKE_COMMAND} "-DSPIRV_FILE=${SPIRV_FILE}" "-DHEADER_FILE=${HEADER_FILE}"
                "-DSYMBOL=${SYMBOL}" -P ${GRR_DIR}/shader_header.cmake
        COMMAND ${CMAKE_COMMAND} "-DHEADER_FILE=${HEADER_FILE}"
                -P ${GRR_DIR}/check_no_int64.cmake
        DEPENDS ${GRRPORT_GLSLANG} spirv-opt ${GRR_DIR}/shaders/${FILENAME}
                ${GRR_DIR}/shader_header.cmake ${GRR_DIR}/check_no_int64.cmake
        DEPFILE ${DEPFILE}
        BYPRODUCTS ${DEPFILE}
        COMMENT "Building GRRport shader grr/${FILENAME} as ${SHADER_NAME}"
        VERBATIM)
    set(GRRPORT_SHADER_HEADERS ${GRRPORT_SHADER_HEADERS} ${HEADER_FILE} PARENT_SCOPE)
endfunction()

grr_add_shader(bloom.frag grr_bloom_across_frag PASS=0)
grr_add_shader(bloom.frag grr_bloom_down_frag PASS=1)
grr_add_shader(bloom.frag grr_bloom_blur_frag PASS=2)
grr_add_shader(bloom.frag grr_bloom_blur_twice_frag PASS=3)
grr_add_shader(bloom.frag grr_bloom_down_once_frag PASS=4)
grr_add_shader(caster_triangles.comp grr_caster_triangles_comp)
grr_add_shader(casters.comp grr_casters_comp)
grr_add_shader(composite.vert grr_composite_vert)
grr_add_shader(composite.vert grr_picture_vert UV=1)
grr_add_shader(composite.frag grr_composite_frag POST=0)
grr_add_shader(composite.frag grr_composite_post_frag POST=1)
grr_add_shader(composite.frag grr_composite_post_tall_frag POST=1 TALL)
grr_add_shader(composite.frag grr_composite_tall_frag TALL)
grr_add_shader(composite.frag grr_gain_frag GAIN)
grr_add_shader(debug.vert grr_debug_vert)
grr_add_shader(cull.comp grr_cull_comp)
grr_add_shader(cull.comp grr_cull_few_comp FEW)
grr_add_shader(delay.comp grr_delay_comp)
grr_add_shader(exposure.comp grr_exposure_comp)
grr_add_shader(effect.vert grr_effect_vert)
grr_add_shader(effect.frag grr_effect_frag)
grr_add_shader(effect.frag grr_effect_half_frag HALF)
grr_add_shader(enemy.vert grr_enemy_vert)
grr_add_shader(enemy.vert grr_enemy_split_vert GEOMETRY)
grr_add_shader(enemy.geom grr_enemy_geom)
grr_add_shader(enemy.frag grr_enemy_frag)
grr_add_shader(enemy.frag grr_enemy_fogged_frag FOGGED)
grr_add_shader(farthest.comp grr_farthest_comp)
grr_add_shader(farthest.comp grr_farthest_together_comp TOGETHER)
grr_add_shader(farthest.comp grr_farthest_spans_comp SPANS)
grr_add_shader(half.frag grr_half_depth_frag DEPTH)
grr_add_shader(half.frag grr_half_apply_frag)
grr_add_shader(half.frag grr_half_ink_frag INK)
grr_add_shader(frame_generation.comp grr_frame_generation_comp)
grr_add_shader(fxaa.frag grr_fxaa_frag)
grr_add_shader(fxaa.frag grr_fxaa_quad_frag QUAD)
grr_add_shader(debug.frag grr_debug_frag)
grr_add_shader(looking_boxes.comp grr_looking_boxes_comp)
grr_add_shader(looking_boxes.comp grr_looking_skinned_comp SKINNED)
grr_add_shader(looking_levels.comp grr_looking_levels_comp)
grr_add_shader(looking_tiles.comp grr_looking_tiles_comp)
grr_add_shader(mesh.vert grr_mesh_vert)
grr_add_shader(mesh.vert grr_mesh_split_vert GEOMETRY)
grr_add_shader(mesh.vert grr_mesh_main_vert MAIN)
grr_add_shader(mesh.vert grr_mesh_leaf_vert LEAF)
grr_add_shader(mesh.frag grr_mesh_leaf_frag LEAF FOGGED)
grr_add_shader(cut.frag grr_cut_frag)
grr_add_shader(mesh.vert grr_standin_vert STAND_IN)
grr_add_shader(contour.geom grr_contour_geom)
grr_add_shader(split.vert grr_split_vert)
grr_add_shader(split.vert grr_split_listed_vert LISTED)
grr_add_shader(split_enemy.vert grr_split_enemy_vert)
grr_add_shader(split_shell.vert grr_split_shell_vert)
grr_add_shader(split_shell.vert grr_split_shell_cut_vert CUT)
grr_add_shader(mesh.frag grr_mesh_frag)
grr_add_shader(mesh.frag grr_mesh_fogged_frag FOGGED)
grr_add_shader(mesh.frag grr_mesh_toon_frag TOON FOGGED)
grr_add_shader(mesh.frag grr_mesh_main_frag MAIN=0x13u FOGGED)
grr_add_shader(mesh.frag grr_mesh_main_lit_frag MAIN=0x14u FOGGED)
grr_add_shader(mesh.frag grr_mesh_stone_frag FOGGED STONE)
grr_add_shader(standin.frag grr_standin_frag)
grr_add_shader(motion.vert grr_motion_vert)
grr_add_shader(motion.frag grr_motion_frag)
grr_add_shader(motion.frag grr_camera_motion_frag CAMERA)
grr_add_shader(imgui.vert grr_imgui_vert)
grr_add_shader(imgui.frag grr_imgui_frag)
grr_add_shader(imgui.frag grr_imgui_hdr_frag HDR)
grr_add_shader(particle.vert grr_particle_vert)
grr_add_shader(particle.frag grr_particle_frag)
grr_add_shader(particle.frag grr_particle_half_frag HALF)
grr_add_shader(particle_distortion.frag grr_particle_distortion_frag)
grr_add_shader(present.frag grr_present_frag SCALE=0)
grr_add_shader(present_hdr.frag grr_present_hdr_frag)
grr_add_shader(present.frag grr_scale_frag SCALE=1)
grr_add_shader(screen.vert grr_screen_vert)
grr_add_shader(screen.frag grr_screen_frag)
grr_add_shader(screen_mask.frag grr_screen_mask_frag)
grr_add_shader(ssao.frag grr_ssao_csz_frag PASS=0)
grr_add_shader(ssao.frag grr_ssao_minify_frag PASS=1)
grr_add_shader(ssao.frag grr_ssao_blur_frag PASS=2)
grr_add_shader(ssao.frag grr_ssao_blur_apply_frag PASS=3)
grr_add_shader(ssao_gen.frag grr_ssao_gen_frag)
grr_add_shader(ssao.frag grr_ssao_half_csz_frag PASS=0 HALF)
grr_add_shader(ssao.frag grr_ssao_half_blur_frag PASS=2 HALF)
grr_add_shader(ssao.frag grr_ssao_half_apply_frag PASS=3 HALF)
grr_add_shader(ssao_gen.frag grr_ssao_half_gen_frag HALF)
grr_add_shader(dof.vert grr_dof_vert)
grr_add_shader(dof.frag grr_dof_coc_frag PASS=0)
grr_add_shader(dof.frag grr_dof_across_frag PASS=1)
grr_add_shader(dof.frag grr_dof_down_frag PASS=2)
grr_add_shader(dof.frag grr_dof_blur_frag PASS=3)
grr_add_shader(dof.frag grr_dof_apply_frag PASS=4)
grr_add_shader(placed.vert grr_placed_vert)
grr_add_shader(solid.vert grr_solid_vert)
grr_add_shader(solid.vert grr_solid_shadow_vert SHADOW)
grr_add_shader(shadow.vert grr_shadow_vert)
grr_add_shader(shadow.frag grr_shadow_frag)
grr_add_shader(shell.vert grr_shell_vert)
grr_add_shader(shell.geom grr_shell_geom)
grr_add_shader(shell.geom grr_shell_cut_geom CUT)
grr_add_shader(shell.frag grr_shell_cut_frag CUT)
grr_add_shader(shell.frag grr_shell_fogged_frag FOGGED)
grr_add_shader(shell.frag grr_shell_shaded_frag SHADED)
grr_add_shader(shell.frag grr_shell_cut_fogged_frag CUT FOGGED)
# The upscalers' passes (upscale_passes.cpp).
grr_add_shader(sgsr2_activate.comp grr_sgsr2_activate_comp)
grr_add_shader(sgsr2_convert.comp grr_sgsr2_convert_comp)
grr_add_shader(sgsr2_upscale.comp grr_sgsr2_upscale_comp)
grr_add_shader(upscale_easu.comp grr_upscale_easu_comp)
grr_add_shader(upscale_easu.frag grr_upscale_easu_frag)
grr_add_shader(upscale_inputs.comp grr_upscale_inputs_comp)
grr_add_shader(upscale_sharpen.comp grr_upscale_sharpen_comp)
grr_add_shader(upscale_sharpen.frag grr_upscale_sharpen_frag)
# The sky behind the scene at GfxRenderPassSky_vso's depth, 0.9999 in the game's clip space.
grr_add_shader(composite.vert grr_sky_vert DEPTH=0.00005)
grr_add_shader(sky.frag grr_sky_frag SKY=0)
grr_add_shader(sky.frag grr_sky_far_frag SKY=1)
grr_add_shader(sky.frag grr_sky_occlusion_frag SKY=2)
grr_add_shader(sky.frag grr_sky_half_occlusion_frag SKY=2 HALF)
foreach(BITS 32 64 128)
    grr_add_shader(detile.comp grr_detile_micro_${BITS}_comp
                   BITS_PER_PIXEL=${BITS} IS_MACRO_TILED=0)
    grr_add_shader(detile.comp grr_detile_macro_${BITS}_comp
                   BITS_PER_PIXEL=${BITS} IS_MACRO_TILED=1)
endforeach()
