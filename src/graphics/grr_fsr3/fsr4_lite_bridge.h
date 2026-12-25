// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

// C interface to the FSR 4.1.2 Lite Vulkan provider. Only fsr4_lite_bridge.c includes its headers,
// whose type names collide with the FidelityFX SDK's. C++ includes vk_common.h first.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <vulkan/vulkan.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GRR_FSR4_SHADER_COUNT 10u // 0 pre-pass, 1-8 model passes, 9 post-pass
#define GRR_FSR4_FILE_COUNT 11u   // The shaders and the initializer.
#define GRR_FSR4_NAME_MAX 96u
#define GRR_FSR4_ENTRY_POINT_MAX 128u
#define GRR_FSR4_INITIALIZER_BYTES 27392u
#define GRR_FSR4_FRAMES_IN_FLIGHT 3u

#define GRR_FSR4_PRESET_NATIVE 0u
#define GRR_FSR4_PRESET_QUALITY 1u
#define GRR_FSR4_PRESET_BALANCED 2u
#define GRR_FSR4_PRESET_PERFORMANCE 3u
#define GRR_FSR4_PRESET_ULTRA_PERFORMANCE 4u
#define GRR_FSR4_PRESET_DRS 5u

// Stage of a failed call.
#define GRR_FSR4_STAGE_NONE 0u
#define GRR_FSR4_STAGE_HOST_MEMORY 1u
#define GRR_FSR4_STAGE_BACKEND 2u  // Backend context: device checks, shaders, ring, pools.
#define GRR_FSR4_STAGE_PROVIDER 3u // Provider context: pipelines, internal resources.
#define GRR_FSR4_STAGE_BEGIN_FRAME 4u
#define GRR_FSR4_STAGE_IMAGE_STATE 5u
#define GRR_FSR4_STAGE_DISPATCH 6u

/// Provider result code of a rejected parameter.
#define GRR_FSR4_API_ERROR_PARAMETER 6u

typedef struct GrrFsr4Context GrrFsr4Context;

/// File names of one model set: 0-9 the shaders, 10 the initializer.
typedef struct GrrFsr4AssetNames {
    char tier[8];
    char files[GRR_FSR4_FILE_COUNT][GRR_FSR4_NAME_MAX];
} GrrFsr4AssetNames;

typedef struct GrrFsr4Shader {
    const uint32_t* words;
    size_t size_bytes;
    const char* entry_point; ///< At most GRR_FSR4_ENTRY_POINT_MAX - 1 bytes; creation copies it.
    uint32_t subgroup_size;  ///< Required subgroup size, or 0 for the backend's.
} GrrFsr4Shader;

typedef struct GrrFsr4CreateInfo {
    VkDevice device;
    VkPhysicalDevice physical_device;
    GrrFsr4Shader shaders[GRR_FSR4_SHADER_COUNT];
    const void* initializer;
    size_t initializer_size;
    uint32_t max_render_width;
    uint32_t max_render_height;
    uint32_t max_output_width;
    uint32_t max_output_height;
} GrrFsr4CreateInfo;

/// An image with one mip and one layer.
typedef struct GrrFsr4Image {
    VkImage image;
    VkImageView view;
    uint32_t width;
    uint32_t height;
    /// GENERAL, or for an input SHADER_READ_ONLY_OPTIMAL, which may be a depth image's depth.
    VkImageLayout layout;
} GrrFsr4Image;

/**
 * One dispatch. The colour (linear light through its view), depth (32-bit float, 0 at the near
 * plane) and motion vector images are readable by compute shaders; the output
 * (R16G16B16A16_SFLOAT) was made writable by a compute barrier. All four are left readable by
 * compute shaders, in their layouts.
 */
typedef struct GrrFsr4DispatchInfo {
    VkCommandBuffer command_buffer;
    uint64_t frame_id;
    GrrFsr4Image color;
    GrrFsr4Image depth;
    GrrFsr4Image motion_vectors;
    GrrFsr4Image output;
    float jitter_x;
    float jitter_y;
    float motion_vector_scale_x;
    float motion_vector_scale_y;
    uint32_t render_width;
    uint32_t render_height;
    uint32_t output_width;
    uint32_t output_height;
    uint32_t reset;
} GrrFsr4DispatchInfo;

/// Result of a call. vk_result is the VkResult of a failed backend call and api_result the code of
/// a failed provider call; both are 0 otherwise.
typedef struct GrrFsr4Status {
    uint32_t stage; ///< GRR_FSR4_STAGE_*
    int32_t vk_result;
    uint32_t api_result;
} GrrFsr4Status;

/// Fills the file names of a model set. Returns false above 7680x4320.
bool GrrFsr4GetAssetNames(uint32_t preset, uint32_t output_width, uint32_t output_height,
                          GrrFsr4AssetNames* names);

/// Size of the activation storage buffer for an output extent, or 0 above 7680x4320.
uint64_t GrrFsr4ScratchBytes(uint32_t output_width, uint32_t output_height);

/// VkResult of checking a shader against the descriptor layout of pass `pass` (0-9).
int32_t GrrFsr4ValidateShader(const GrrFsr4Shader* shader, uint32_t pass);

/// Creates a context. Thread safe as long as one creation runs at a time.
GrrFsr4Status GrrFsr4Create(const GrrFsr4CreateInfo* info, GrrFsr4Context** context);

/// Device memory of the provider's resources.
uint64_t GrrFsr4MemoryBytes(const GrrFsr4Context* context);

/**
 * Records one dispatch into info->command_buffer, outside a render pass. At most
 * GRR_FSR4_FRAMES_IN_FLIGHT dispatches may be unretired. After a failure the context accepts
 * no further dispatch.
 */
GrrFsr4Status GrrFsr4Dispatch(GrrFsr4Context* context, const GrrFsr4DispatchInfo* info);

/// Releases the per-frame resources of every dispatch up to completed_frame_id, whose command
/// buffers the GPU has finished. Returns a VkResult.
int32_t GrrFsr4Retire(GrrFsr4Context* context, uint64_t completed_frame_id);

/// Destroys a context whose command buffers the GPU has finished.
void GrrFsr4Destroy(GrrFsr4Context* context);

#ifdef __cplusplus
}
#endif
