# SPDX-FileCopyrightText: Copyright 2026 GRRport
# SPDX-License-Identifier: GPL-2.0-or-later

set(GRR_FSR3_DIR ${CMAKE_CURRENT_LIST_DIR})
set(GRR_FFX_ROOT ${PROJECT_SOURCE_DIR}/third_party/fsr-vulkan)
set(GRR_FFX_SDK ${GRR_FFX_ROOT}/upstream/ffx-1.1.4/sdk)

# FidelityFX SDK 1.1.4: the FSR 3.1 upscaler and frame generation, the Vulkan backend and the
# portable C API. The shaders are ready-made SPIR-V in the generated folders.
add_library(grr_ffx_fsr3_host STATIC
    ${GRR_FFX_SDK}/src/shared/ffx_assert.cpp
    ${GRR_FFX_SDK}/src/shared/ffx_message.cpp
    ${GRR_FFX_SDK}/src/shared/ffx_object_management.cpp
    ${GRR_FFX_SDK}/src/components/fsr3upscaler/ffx_fsr3upscaler.cpp
    ${GRR_FFX_SDK}/src/components/opticalflow/ffx_opticalflow.cpp
    ${GRR_FFX_SDK}/src/components/frameinterpolation/ffx_frameinterpolation.cpp)
target_include_directories(grr_ffx_fsr3_host
    PUBLIC ${GRR_FFX_SDK}/include
    PRIVATE ${GRR_FFX_SDK}/src/shared ${GRR_FFX_SDK}/src/components)
target_compile_definitions(grr_ffx_fsr3_host PRIVATE DISABLE_FFX_DEBUG_BREAK)

add_library(grr_ffx_fsr3_vk STATIC
    ${GRR_FFX_SDK}/src/backends/vk/ffx_vk.cpp
    ${GRR_FFX_SDK}/src/backends/shared/ffx_shader_blobs.cpp
    ${GRR_FFX_SDK}/src/backends/shared/blob_accessors/ffx_fsr3upscaler_shaderblobs.cpp
    ${GRR_FFX_SDK}/src/backends/shared/blob_accessors/ffx_frameinterpolation_shaderblobs.cpp
    ${GRR_FFX_SDK}/src/backends/shared/blob_accessors/ffx_opticalflow_shaderblobs.cpp
    ${GRR_FFX_SDK}/src/shared/ffx_breadcrumbs_list.cpp)
target_include_directories(grr_ffx_fsr3_vk PRIVATE
    ${GRR_FFX_SDK}/src/shared
    ${GRR_FFX_SDK}/src/components
    ${GRR_FFX_SDK}/src/backends/shared
    ${GRR_FFX_SDK}/src/backends/shared/blob_accessors
    ${GRR_FFX_ROOT}/generated/ffx-1.1.4/vk/fsr3upscaler
    ${GRR_FFX_ROOT}/generated/ffx-1.1.4/vk/fsr3framegeneration)
target_compile_definitions(grr_ffx_fsr3_vk PRIVATE
    FFX_FSR3UPSCALER=1 FFX_FI=1 FFX_OF=1 DISABLE_FFX_DEBUG_BREAK)
target_link_libraries(grr_ffx_fsr3_vk PUBLIC grr_ffx_fsr3_host Vulkan::Headers)

# The 3_1_5 sources serve the bridge to the SDK 2.3.0 effects.
add_library(grr_ffx_portable STATIC
    ${GRR_FFX_ROOT}/src/ffx_vk_portable.c
    ${GRR_FFX_ROOT}/src/ffx_vk_fsr3_portable.cpp
    ${GRR_FFX_ROOT}/src/ffx_vk_fsr3_3_1_5_reflection.c
    ${GRR_FFX_ROOT}/src/ffx_vk_fsr3_3_1_5_catalog.c
    ${GRR_FFX_ROOT}/src/ffx_vk_fsr3_3_1_5_pipeline.c
    ${GRR_FFX_ROOT}/src/ffx_vk_fsr3_3_1_5_bundle.c
    ${GRR_FFX_ROOT}/src/ffx_vk_fsr3_3_1_5_descriptor.c)
set_target_properties(grr_ffx_portable PROPERTIES C_STANDARD 11)
target_include_directories(grr_ffx_portable
    PUBLIC ${GRR_FFX_ROOT}/include
    PRIVATE ${GRR_FFX_SDK}/include ${GRR_FFX_ROOT}/generated/ffx-2.3.0/vk/fsr3upscaler-q2-v2)
target_compile_definitions(grr_ffx_portable PRIVATE
    FFX_VK_PORTABLE_HAS_FSR3_UPSCALER=1
    DISABLE_FFX_DEBUG_BREAK)
target_link_libraries(grr_ffx_portable PUBLIC Vulkan::Headers PRIVATE grr_ffx_fsr3_vk)

# FSR 3.1.6's frame generation from FidelityFX SDK 2.3.0; FSR 3.1.4's above runs where the GPU
# lacks what it needs. SDK 2.3.0 exports the C names SDK 1.1.4 does, so its sources take the
# names below.
set(GRR_FFX_SDK_2_3_0 ${GRR_FFX_ROOT}/upstream/ffx-2.3.0/Kits/FidelityFX)
add_library(grr_ffx_framegen_3_1_6 STATIC
    ${GRR_FFX_SDK_2_3_0}/api/internal/ffx_assert.cpp
    ${GRR_FFX_SDK_2_3_0}/api/internal/ffx_message.cpp
    ${GRR_FFX_SDK_2_3_0}/api/internal/ffx_object_management.cpp
    ${GRR_FFX_SDK_2_3_0}/framegeneration/fsr3/internal/ffx_frameinterpolation.cpp
    ${GRR_FFX_SDK_2_3_0}/framegeneration/fsr3/internal/ffx_opticalflow.cpp
    ${GRR_FFX_ROOT}/src/ffx_vk_fsr3_3_1_6_framegen_shaderblobs.cpp
    ${GRR_FFX_ROOT}/src/ffx_vk_fsr3_3_1_5_bridge.cpp
    ${GRR_FFX_ROOT}/src/ffx_vk_fsr3_3_1_6_framegen.cpp)
target_include_directories(grr_ffx_framegen_3_1_6 PRIVATE
    ${GRR_FFX_SDK_2_3_0}/api/include
    ${GRR_FFX_SDK_2_3_0}/api/internal
    ${GRR_FFX_SDK_2_3_0}/framegeneration/fsr3/include
    ${GRR_FFX_SDK_2_3_0}/framegeneration/fsr3/internal
    ${GRR_FFX_ROOT}/generated/ffx-2.3.0/vk/fsr3framegeneration-q2-v1)
target_compile_definitions(grr_ffx_framegen_3_1_6 PRIVATE
    DISABLE_FFX_DEBUG_BREAK
    ffxAssertReport=ffxVk315AssertReport
    ffxAssertSetPrintingCallback=ffxVk315AssertSetPrintingCallback
    ffxFsr3UpscalerContextCreate=ffxVk315Fsr3UpscalerContextCreate
    ffxFsr3UpscalerContextDestroy=ffxVk315Fsr3UpscalerContextDestroy
    ffxFsr3UpscalerContextDispatch=ffxVk315Fsr3UpscalerContextDispatch
    ffxFsr3UpscalerContextGenerateReactiveMask=ffxVk315Fsr3UpscalerContextGenerateReactiveMask
    ffxFsr3UpscalerContextGetGpuMemoryUsage=ffxVk315Fsr3UpscalerContextGetGpuMemoryUsage
    ffxFsr3UpscalerGetGpuMemoryUsage=ffxVk315Fsr3UpscalerGetGpuMemoryUsage
    ffxFsr3UpscalerGetJitterOffset=ffxVk315Fsr3UpscalerGetJitterOffset
    ffxFsr3UpscalerGetJitterPhaseCount=ffxVk315Fsr3UpscalerGetJitterPhaseCount
    ffxFsr3UpscalerGetRenderResolutionFromQualityMode=ffxVk315Fsr3UpscalerGetRenderResolutionFromQualityMode
    ffxFsr3UpscalerGetSharedResourceDescriptions=ffxVk315Fsr3UpscalerGetSharedResourceDescriptions
    ffxFsr3UpscalerGetUpscaleRatioFromQualityMode=ffxVk315Fsr3UpscalerGetUpscaleRatioFromQualityMode
    ffxFsr3UpscalerResourceIsNull=ffxVk315Fsr3UpscalerResourceIsNull
    ffxFsr3UpscalerSetConstant=ffxVk315Fsr3UpscalerSetConstant
    ffxFsr3UpscalerSetGlobalDebugMessage=ffxVk315Fsr3UpscalerSetGlobalDebugMessage
    frameInterpolationGetPermutationBlobByIndex=ffxVk316FrameInterpolationGetPermutationBlobByIndex
    frameInterpolationIsWave64=ffxVk316FrameInterpolationIsWave64
    opticalflowGetPermutationBlobByIndex=ffxVk316OpticalflowGetPermutationBlobByIndex
    opticalflowIsWave64=ffxVk316OpticalflowIsWave64
    ffxFrameInterpolationContextCreate=ffxVk316FrameInterpolationContextCreate
    ffxFrameInterpolationContextDestroy=ffxVk316FrameInterpolationContextDestroy
    ffxFrameInterpolationContextEnqueueRefreshPipelineRequest=ffxVk316FrameInterpolationContextEnqueueRefreshPipelineRequest
    ffxFrameInterpolationContextGetGpuMemoryUsage=ffxVk316FrameInterpolationContextGetGpuMemoryUsage
    ffxFrameInterpolationDispatch=ffxVk316FrameInterpolationDispatch
    ffxFrameInterpolationGetGpuMemoryUsage=ffxVk316FrameInterpolationGetGpuMemoryUsage
    ffxFrameInterpolationGetSharedResourceDescriptions=ffxVk316FrameInterpolationGetSharedResourceDescriptions
    ffxFrameInterpolationPrepare=ffxVk316FrameInterpolationPrepare
    ffxFrameInterpolationResourceIsNull=ffxVk316FrameInterpolationResourceIsNull
    ffxFrameInterpolationSetGlobalDebugMessage=ffxVk316FrameInterpolationSetGlobalDebugMessage
    ffxOpticalflowContextCreate=ffxVk316OpticalflowContextCreate
    ffxOpticalflowContextDestroy=ffxVk316OpticalflowContextDestroy
    ffxOpticalflowContextDispatch=ffxVk316OpticalflowContextDispatch
    ffxOpticalflowContextGetGpuMemoryUsage=ffxVk316OpticalflowContextGetGpuMemoryUsage
    ffxOpticalflowGetGpuMemoryUsage=ffxVk316OpticalflowGetGpuMemoryUsage
    ffxOpticalflowGetSharedResourceDescriptions=ffxVk316OpticalflowGetSharedResourceDescriptions
    ffxOpticalflowResourceIsNull=ffxVk316OpticalflowResourceIsNull
    ffxSharedContextGetGpuMemoryUsage=ffxVk316SharedContextGetGpuMemoryUsage
    ffxPrintMessage=ffxVk315PrintMessage
    ffxSafeReleaseCopyResource=ffxVk315SafeReleaseCopyResource
    ffxSafeReleasePipeline=ffxVk315SafeReleasePipeline
    ffxSafeReleaseResource=ffxVk315SafeReleaseResource
    ffxSetPrintMessageCallback=ffxVk315SetPrintMessageCallback)
target_link_libraries(grr_ffx_framegen_3_1_6 PUBLIC grr_ffx_portable)

if (MSVC)
    set(GRR_FFX_NO_WARNINGS /w)
else()
    set(GRR_FFX_NO_WARNINGS -w)
endif()
foreach(GRR_FFX_TARGET grr_ffx_fsr3_host grr_ffx_fsr3_vk grr_ffx_portable)
    set_target_properties(${GRR_FFX_TARGET} PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF)
    target_compile_options(${GRR_FFX_TARGET} PRIVATE ${GRR_FFX_NO_WARNINGS})
endforeach()
# SDK 2.3.0 is C++20.
set_target_properties(grr_ffx_framegen_3_1_6 PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF)
target_compile_options(grr_ffx_framegen_3_1_6 PRIVATE ${GRR_FFX_NO_WARNINGS})

# The SDK sources call MSVC CRT functions, which this header supplies on other platforms.
if (NOT WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    foreach(GRR_FFX_TARGET grr_ffx_fsr3_host grr_ffx_fsr3_vk grr_ffx_framegen_3_1_6)
        target_compile_options(${GRR_FFX_TARGET} PRIVATE
            "SHELL:-include \"${GRR_FFX_ROOT}/src/ffx_1_1_4_portability.hpp\"")
    endforeach()
endif()

# The FSR 4.1.2 Lite provider and the C bridge to it. Only C sources include the provider headers:
# their FFX type names collide with the SDK headers of FSR 3.1.
add_library(grr_ffx_fsr4_lite STATIC
    ${GRR_FFX_ROOT}/src/ffx_vk_fsr4_lite.c
    ${GRR_FFX_ROOT}/src/ffx_vk_fsr4_lite_assets.c
    ${GRR_FFX_ROOT}/src/ffx_vk_fsr4_lite_provider.c
    ${GRR_FFX_ROOT}/src/ffx_vk_fsr4_lite_schedule.c)
target_include_directories(grr_ffx_fsr4_lite PUBLIC ${GRR_FFX_ROOT}/include)
# A context is destroyed only after the GPU has finished its work.
target_compile_definitions(grr_ffx_fsr4_lite PRIVATE FFX_FSR4_VK_HOST_RETIRES_WORK=1)
target_compile_options(grr_ffx_fsr4_lite PRIVATE ${GRR_FFX_NO_WARNINGS})
target_link_libraries(grr_ffx_fsr4_lite PUBLIC Vulkan::Headers)
if (UNIX)
    target_link_libraries(grr_ffx_fsr4_lite PRIVATE m)
endif()

add_library(grr_fsr4_bridge STATIC ${GRR_FSR3_DIR}/fsr4_lite_bridge.c)
target_link_libraries(grr_fsr4_bridge PUBLIC Vulkan::Headers PRIVATE grr_ffx_fsr4_lite)
set_target_properties(grr_ffx_fsr4_lite grr_fsr4_bridge PROPERTIES C_STANDARD 11)

# FSR 4 passes with the results of AMD's modules, compiled without spirv-opt: it may merge float
# operations, whose order keeps the results AMD's.
set(GRR_FSR3_SHADER_INCLUDE ${CMAKE_CURRENT_BINARY_DIR}/grr_fsr3_shaders/include)
set(GRR_FSR3_SHADER_DIR ${GRR_FSR3_SHADER_INCLUDE}/graphics/grr_fsr3/shaders)
set(GRR_FSR3_SHADER_HEADERS "")
foreach(NAME pass0 pass2 pass5 pass7 pass9 pass2_fma pass5_fma pass7_fma pass9_fma)
    set(SHADER_NAME fsr4_main_1080_${NAME}_comp)
    set(SHADER_FILE ${GRR_FSR3_DIR}/shaders/fsr4_main_1080_${NAME}.comp)
    set(HEADER_FILE ${GRR_FSR3_SHADER_DIR}/${SHADER_NAME}.h)
    set(SPIRV_FILE ${GRR_FSR3_SHADER_DIR}/${SHADER_NAME}.spv)
    set(HEADER_SCRIPT ${PROJECT_SOURCE_DIR}/src/graphics/grrport/grr/shader_header.cmake)
    string(TOUPPER ${SHADER_NAME} SYMBOL)
    add_custom_command(
        OUTPUT ${SPIRV_FILE} ${HEADER_FILE}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${GRR_FSR3_SHADER_DIR}
        COMMAND ${GRRPORT_GLSLANG} --target-env vulkan1.2 -o ${SPIRV_FILE} ${SHADER_FILE}
        COMMAND ${CMAKE_COMMAND} "-DSPIRV_FILE=${SPIRV_FILE}" "-DHEADER_FILE=${HEADER_FILE}"
                "-DSYMBOL=${SYMBOL}" -P ${HEADER_SCRIPT}
        DEPENDS ${GRRPORT_GLSLANG} ${SHADER_FILE} ${HEADER_SCRIPT}
        COMMENT "Building GRRport shader ${SHADER_NAME}"
        VERBATIM)
    list(APPEND GRR_FSR3_SHADER_HEADERS ${HEADER_FILE})
endforeach()
add_custom_target(grr_fsr3_shaders DEPENDS ${GRR_FSR3_SHADER_HEADERS})

target_sources(grrport PRIVATE
    ${GRR_FSR3_DIR}/dlss_ngx.h
    ${GRR_FSR3_DIR}/fsr4_assets.cpp
    ${GRR_FSR3_DIR}/fsr4_assets.h
    ${GRR_FSR3_DIR}/fsr4_context.h
    ${GRR_FSR3_DIR}/fsr4_lite_bridge.h
    ${GRR_FSR3_DIR}/vk_trampolines.cpp
    ${GRR_FSR3_DIR}/vk_trampolines.h
    ${GRR_FSR3_DIR}/xess_vulkan.h)
# NGX's headers and static library, of the DLSS SDK 310.9.16. NVIDIA ships NGX for Windows and
# Linux on x86-64; elsewhere dlss_ngx.h's empty functions stand in.
if (ARCHITECTURE STREQUAL "x86_64" AND NOT APPLE)
    target_sources(grrport PRIVATE ${GRR_FSR3_DIR}/dlss_ngx.cpp)
    set(GRR_DLSS_ROOT ${PROJECT_SOURCE_DIR}/third_party/dlss)
    target_include_directories(grrport PRIVATE ${GRR_DLSS_ROOT}/include)
    if (WIN32)
        target_link_libraries(grrport PRIVATE
            ${GRR_DLSS_ROOT}/lib/Windows_x86_64/nvsdk_ngx_d.lib)
    else()
        target_link_libraries(grrport PRIVATE
            ${GRR_DLSS_ROOT}/lib/Linux_x86_64/libnvsdk_ngx.a ${CMAKE_DL_LIBS})
    endif()
endif()
# XeSS's MIT headers; libxess.dll loads at run time from the xess folder of the user folder.
if (WIN32)
    target_sources(grrport PRIVATE ${GRR_FSR3_DIR}/xess_vulkan.cpp)
    target_include_directories(grrport PRIVATE ${PROJECT_SOURCE_DIR}/third_party/xess/include)
endif()
# fsr4_assets.cpp reads SPIR-V.
target_include_directories(grrport PRIVATE
    ${GRR_FSR3_SHADER_INCLUDE}
    ${PROJECT_SOURCE_DIR}/externals/spirv-headers/include)
add_dependencies(grrport grr_fsr3_shaders)
target_link_libraries(grrport PRIVATE grr_ffx_portable grr_ffx_framegen_3_1_6 grr_fsr4_bridge)
