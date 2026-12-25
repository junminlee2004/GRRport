// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <utility>

#include "common/logging/log.h"
#include "common/thread.h"
#include "graphics/grr_fsr3/vk_trampolines.h"
#include "graphics/grrport/grr/device.h"
#include "graphics/grrport/grr/frame_generation.h"
#include "graphics/grrport/grr/shaders/grr_frame_generation_comp.h"
#include "graphics/grrport/settings.h"
#include "graphics/grrport/swapchain.h"
#include "graphics/grrport/vblank.h"

// <vulkan/vulkan.h> must first be included through vk_common.h, which configures it.
#include <ffx_vk_fsr3_3_1_5_bridge.h>
#include <ffx_vk_portable.h>

namespace GrrPort::Grr::FrameGeneration {

namespace {

using Clock = std::chrono::steady_clock;

// The picture as FSR 3.1 takes it: the sRGB bytes of the screen's target, not decoded.
constexpr vk::Format ColourFormat = vk::Format::eR8G8B8A8Unorm;
// The scene's depth and motion as frame_generation.comp writes them: FSR 3.1.6 takes no D32_SFLOAT.
constexpr vk::Format DepthColourFormat = vk::Format::eR32Sfloat;
constexpr vk::Format MotionFormat = vk::Format::eR16G16Sfloat;
constexpr u32 GroupPixels = 8;
// How the images reach FSR 3.1: all but the output are ready to be sampled.
constexpr vk::ImageLayout ReadOnly = vk::ImageLayout::eShaderReadOnlyOptimal;
constexpr vk::ImageUsageFlags StorageUsage =
    vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled;
constexpr vk::ImageUsageFlags HudlessUsage = vk::ImageUsageFlagBits::eSampled |
                                             vk::ImageUsageFlagBits::eTransferSrc |
                                             vk::ImageUsageFlagBits::eTransferDst;
constexpr vk::ImageUsageFlags PictureUsage = vk::ImageUsageFlagBits::eColorAttachment |
                                             vk::ImageUsageFlagBits::eSampled |
                                             vk::ImageUsageFlagBits::eTransferSrc;
// The longest wait between a frame's two presents: half a frame at 20 fps.
constexpr Clock::duration MaxHalfFrame = std::chrono::milliseconds{25};

const Device* g_device = nullptr;
Memory* g_memory = nullptr;
bool g_active = false;
bool g_fsr316 = false;
bool g_subgroup_size_control = false;
u32 g_frame_rate = 60;

// The pass that writes g_depth and g_motion.
vk::Sampler g_sampler;
vk::DescriptorSetLayout g_set_layout;
vk::DescriptorPool g_pool;
vk::DescriptorSet g_set;
vk::PipelineLayout g_layout;
vk::Pipeline g_pipeline;

// The context of the version that runs, FSR 3.1.6's or FSR 3.1.4's with what it was made from.
FfxVkFsr3_3_1_6FrameGenerationContext* g_context_316 = nullptr;
FfxVkPortableFrameGenerationContext* g_context = nullptr;
FfxVkPortableFrameGenerationCreateInfo g_create{};
// The scene's size and the picture's that they are made for, and the size of g_depth and g_motion.
vk::Extent2D g_render;
vk::Extent2D g_picture;
vk::Extent2D g_size;
Image g_depth;
Image g_motion;
Image g_hudless;
Image g_output;
// g_output decoded from sRGB, as the present reads the screen's target.
vk::ImageView g_output_view;

// The next frame recorded has no history.
bool g_reset = true;
u64 g_frame_id = 0;
// FSR 3.1.6's frames whose image views it still holds, and the renderer's frames they ran in.
std::deque<std::pair<u64, u64>> g_kept;
bool g_failure_logged = false;

// The game's frame time, from the presents of the generated frames, on the thread that makes them.
Clock::duration g_interval{};
Clock::time_point g_last_present{};

// A frame whose two presents the thread of the paced presents makes.
struct PacedFrame {
    Swapchain* swapchain = nullptr;
    vk::Fence done;
    u32 generated = 0;
    u32 image = 0;
    LowLatency::Frame input;
    // The thread has waited for done.
    bool waited = false;
};

std::mutex g_paced_mutex;
std::condition_variable g_paced_moved;
// The frames handed over whose presents are not done, the oldest first.
std::deque<PacedFrame> g_paced;

bool Made() {
    return g_context_316 != nullptr || g_context != nullptr;
}

// With the GPU idle: frees the context and the images.
void Free() {
    if (g_context_316 != nullptr) {
        ffxVkFsr3_3_1_6FrameGenerationContextDestroy(g_context_316);
        g_context_316 = nullptr;
    }
    g_kept.clear();
    if (g_context != nullptr) {
        ffxVkPortableFrameGenerationContextDestroy(g_context);
        g_context = nullptr;
    }
    g_device->device.destroyImageView(std::exchange(g_output_view, nullptr), nullptr,
                                      g_device->dispatch);
    g_memory->Destroy(g_depth);
    g_memory->Destroy(g_motion);
    g_memory->Destroy(g_hudless);
    g_memory->Destroy(g_output);
}

bool MakeInputsPass() {
    const auto& dl = g_device->dispatch;
    const vk::Device device = g_device->device;
    // The pass fetches texels, which leaves the sampler nothing to do.
    g_sampler = device.createSampler({}, nullptr, dl).value;
    std::array<vk::DescriptorSetLayoutBinding, 4> bindings;
    for (u32 b = 0; b < bindings.size(); b++) {
        bindings[b] = {b,
                       b < 2 ? vk::DescriptorType::eCombinedImageSampler
                             : vk::DescriptorType::eStorageImage,
                       1, vk::ShaderStageFlagBits::eCompute};
    }
    g_set_layout =
        device
            .createDescriptorSetLayout(
                {.bindingCount = static_cast<u32>(bindings.size()), .pBindings = bindings.data()},
                nullptr, dl)
            .value;
    const std::array sizes{
        vk::DescriptorPoolSize{vk::DescriptorType::eCombinedImageSampler, 2},
        vk::DescriptorPoolSize{vk::DescriptorType::eStorageImage, 2},
    };
    g_pool = device
                 .createDescriptorPool({.maxSets = 1,
                                        .poolSizeCount = static_cast<u32>(sizes.size()),
                                        .pPoolSizes = sizes.data()},
                                       nullptr, dl)
                 .value;
    if (!g_sampler || !g_set_layout || !g_pool) {
        return false;
    }
    const auto [result, sets] = device.allocateDescriptorSets(
        {.descriptorPool = g_pool, .descriptorSetCount = 1, .pSetLayouts = &g_set_layout}, dl);
    if (result != vk::Result::eSuccess) {
        return false;
    }
    g_set = sets[0];
    g_layout =
        device
            .createPipelineLayout({.setLayoutCount = 1, .pSetLayouts = &g_set_layout}, nullptr, dl)
            .value;
    if (!g_layout) {
        return false;
    }
    const vk::ShaderModule module = CreateModule(*g_device, GRR_FRAME_GENERATION_COMP);
    const BuildNote note{module};
    const auto [pipeline_result, pipeline] =
        device.createComputePipeline(g_device->pipeline_cache,
                                     {
                                         .stage =
                                             {
                                                 .stage = vk::ShaderStageFlagBits::eCompute,
                                                 .module = module,
                                                 .pName = "main",
                                             },
                                         .layout = g_layout,
                                     },
                                     nullptr, dl);
    device.destroyShaderModule(module, nullptr, dl);
    if (pipeline_result != vk::Result::eSuccess) {
        LogNoPipeline(pipeline_result);
        return false;
    }
    g_pipeline = pipeline;
    return true;
}

bool MakeFsr316() {
    const FfxVkFsr3_3_1_6FrameGenerationCreateInfo info{
        .physicalDevice = static_cast<VkPhysicalDevice>(g_device->gpu),
        .device = static_cast<VkDevice>(g_device->device),
        .maxRenderWidth = g_size.width,
        .maxRenderHeight = g_size.height,
        .displayWidth = g_picture.width,
        .displayHeight = g_picture.height,
        .colorFormat = static_cast<VkFormat>(ColourFormat),
    };
    const FfxVkFsr3_3_1_6FrameGenerationResult result =
        ffxVkFsr3_3_1_6FrameGenerationContextCreate(&info, &g_context_316);
    if (result != FFX_VK_FSR3_3_1_6_FRAMEGEN_OK) {
        g_context_316 = nullptr;
        LOG_WARNING(Render_Vulkan,
                    "GRRport: frame generation: the FSR 3.1.6 context was not made ({}); FSR 3.1.4 "
                    "runs",
                    static_cast<s32>(result));
        return false;
    }
    return true;
}

bool MakeFsr314() {
    const FfxVkPortableDeviceInfo device_info{
        .structSize = sizeof(FfxVkPortableDeviceInfo),
        .instance = static_cast<VkInstance>(g_device->instance),
        .physicalDevice = static_cast<VkPhysicalDevice>(g_device->gpu),
        .device = static_cast<VkDevice>(g_device->device),
        .getDeviceProcAddr = GrrFsr3::DeviceProcAddr(),
        .queue = static_cast<VkQueue>(g_device->queue),
        .queueFamilyIndex = g_device->queue_family,
        // Upscaler::ExtendDevice enables these with frame generation, the first where the GPU has
        // it.
        .subgroupSizeControlEnabled = g_subgroup_size_control ? VK_TRUE : VK_FALSE,
        .shaderStorageImageWriteWithoutFormatEnabled = VK_TRUE,
    };
    // Without flags the depth is 0 at the near plane and 1 at the far one.
    g_create = {
        .structSize = sizeof(FfxVkPortableFrameGenerationCreateInfo),
        .maxRenderSize = {g_size.width, g_size.height},
        .displaySize = {g_picture.width, g_picture.height},
        .interpolationSourceFormat = static_cast<VkFormat>(ColourFormat),
        .outputFormat = static_cast<VkFormat>(ColourFormat),
    };
    const FfxVkPortableResult result =
        ffxVkPortableFrameGenerationContextCreate(&device_info, &g_create, &g_context);
    if (result != FFX_VK_PORTABLE_OK) {
        g_context = nullptr;
        LOG_ERROR(Render_Vulkan,
                  "GRRport: frame generation: the FSR 3.1.4 context was not made ({})",
                  static_cast<s32>(result));
        return false;
    }
    return true;
}

// With the GPU idle: makes a context, with all its pipelines, and the images for a scene of render
// and a picture of picture.
bool Make(vk::Extent2D render, vk::Extent2D picture) {
    Free();
    const auto start = Clock::now();
    g_render = render;
    g_picture = picture;
    // FSR 3.1.4 takes no scene larger than its picture, as in a window smaller than the game's.
    g_size = {std::min(render.width, picture.width), std::min(render.height, picture.height)};
    if (g_fsr316 && !MakeFsr316()) {
        g_fsr316 = false;
    }
    if (!g_fsr316 && !MakeFsr314()) {
        return false;
    }
    constexpr auto Colour = vk::ImageAspectFlagBits::eColor;
    g_depth = g_memory->CreateImage(DepthColourFormat, g_size, StorageUsage, Colour);
    g_motion = g_memory->CreateImage(MotionFormat, g_size, StorageUsage, Colour);
    g_hudless = g_memory->CreateImage(ColourFormat, picture, HudlessUsage, Colour);
    g_output = g_memory->CreateImage(ColourFormat, picture, StorageUsage, Colour, 1, 1,
                                     vk::ImageCreateFlagBits::eMutableFormat);
    if (g_output.image) {
        // sRGB formats take no storage usage, which a view would otherwise have from its image.
        const vk::ImageViewUsageCreateInfo sampled{.usage = vk::ImageUsageFlagBits::eSampled};
        g_output_view = g_device->device
                            .createImageView(
                                {
                                    .pNext = &sampled,
                                    .image = g_output.image,
                                    .viewType = vk::ImageViewType::e2D,
                                    .format = vk::Format::eR8G8B8A8Srgb,
                                    .subresourceRange = {Colour, 0, 1, 0, 1},
                                },
                                nullptr, g_device->dispatch)
                            .value;
    }
    if (!g_depth.image || !g_motion.image || !g_hudless.image || !g_output_view) {
        LOG_ERROR(Render_Vulkan, "GRRport: frame generation: no images for a {}x{} picture",
                  picture.width, picture.height);
        Free();
        return false;
    }
    g_failure_logged = false;
    LOG_INFO(Render_Vulkan, "GRRport: frame generation: {} {}x{} -> {}x{}, made in {} ms",
             g_fsr316 ? "FSR 3.1.6" : "FSR 3.1.4", g_size.width, g_size.height, picture.width,
             picture.height,
             std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count());
    return true;
}

// Until the contexts are made again: a call that fails does so every frame.
void LogFailure(const char* what, u64 result) {
    if (!std::exchange(g_failure_logged, true)) {
        LOG_ERROR(Render_Vulkan, "GRRport: frame generation: {} failed ({:#x})", what, result);
    }
}

vk::ImageMemoryBarrier Barrier(vk::Image image, vk::ImageLayout from, vk::ImageLayout to,
                               vk::AccessFlags before, vk::AccessFlags after) {
    return {
        .srcAccessMask = before,
        .dstAccessMask = after,
        .oldLayout = from,
        .newLayout = to,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image,
        .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
    };
}

// The motion is in clip space, half the size in pixels per unit, y up.
std::array<float, 2> MotionScale() {
    return {0.5f * static_cast<float>(g_size.width), -0.5f * static_cast<float>(g_size.height)};
}

bool RecordFsr316(vk::CommandBuffer cmd, vk::Image picture, const Upscaler::View& view,
                  Upscaler::Offset jitter, bool reset) {
    const auto image = [](vk::Image image, vk::Format format, vk::Extent2D extent,
                          vk::ImageLayout layout, vk::ImageUsageFlags usage) {
        return FfxVkFsr3_3_1_6FrameGenerationImage{
            .image = static_cast<VkImage>(image),
            .format = static_cast<VkFormat>(format),
            .width = extent.width,
            .height = extent.height,
            .layout = static_cast<VkImageLayout>(layout),
            .usage = static_cast<VkImageUsageFlags>(usage),
        };
    };
    const FfxVkFsr3_3_1_6FrameGenerationImage color =
        image(picture, ColourFormat, g_picture, ReadOnly, PictureUsage);
    const auto [motion_x, motion_y] = MotionScale();
    const FfxVkFsr3_3_1_6FrameGenerationPrepareInfo prepare{
        .commandBuffer = static_cast<VkCommandBuffer>(cmd),
        .color = color,
        .hudlessColor = image(g_hudless.image, ColourFormat, g_picture, ReadOnly, HudlessUsage),
        .depth = image(g_depth.image, DepthColourFormat, g_size, ReadOnly, StorageUsage),
        .motionVectors = image(g_motion.image, MotionFormat, g_size, ReadOnly, StorageUsage),
        .renderWidth = g_size.width,
        .renderHeight = g_size.height,
        .jitterOffsetX = jitter.x,
        .jitterOffsetY = jitter.y,
        .motionVectorScaleX = motion_x,
        .motionVectorScaleY = motion_y,
        .frameTimeMilliseconds = view.frame_ms,
        .minLuminance = 0.0f,
        .maxLuminance = 1.0f,
        .transferFunction = FFX_VK_FSR3_3_1_6_FRAMEGEN_TRANSFER_SRGB,
        .cameraNear = view.near_plane,
        .cameraFar = view.far_plane,
        .viewSpaceToMeters = 1.0f,
        .cameraVerticalFovRadians = view.fov,
        // Frame interpolation 3.1.6 does not read the camera's place and axes.
        .frameId = g_frame_id,
        .reset = reset ? VK_TRUE : VK_FALSE,
    };
    // Without a distortion field, over the whole picture.
    const FfxVkFsr3_3_1_6FrameGenerationDispatchInfo dispatch{
        .commandBuffer = static_cast<VkCommandBuffer>(cmd),
        .color = color,
        .output =
            image(g_output.image, ColourFormat, g_picture, vk::ImageLayout::eGeneral, StorageUsage),
        .displayWidth = g_picture.width,
        .displayHeight = g_picture.height,
        .frameTimeMilliseconds = view.frame_ms,
        .cameraNear = view.near_plane,
        .cameraFar = view.far_plane,
        .viewSpaceToMeters = 1.0f,
        .cameraVerticalFovRadians = view.fov,
        .minLuminance = 0.0f,
        .maxLuminance = 1.0f,
        .transferFunction = FFX_VK_FSR3_3_1_6_FRAMEGEN_TRANSFER_SRGB,
        .frameId = g_frame_id,
        .reset = reset ? VK_TRUE : VK_FALSE,
    };
    if (const FfxVkFsr3_3_1_6FrameGenerationResult prepared =
            ffxVkFsr3_3_1_6FrameGenerationContextRecordPrepare(g_context_316, &prepare);
        prepared != FFX_VK_FSR3_3_1_6_FRAMEGEN_OK) {
        LogFailure("FSR 3.1.6's prepare", static_cast<u32>(prepared));
        return false;
    }
    if (const FfxVkFsr3_3_1_6FrameGenerationResult dispatched =
            ffxVkFsr3_3_1_6FrameGenerationContextRecordDispatch(g_context_316, &dispatch);
        dispatched != FFX_VK_FSR3_3_1_6_FRAMEGEN_OK) {
        LogFailure("FSR 3.1.6's dispatch", static_cast<u32>(dispatched));
        return false;
    }
    return true;
}

bool RecordFsr314(vk::CommandBuffer cmd, vk::Image picture, const Upscaler::View& view,
                  Upscaler::Offset jitter, bool reset) {
    const auto image = [](vk::Image image, vk::Format format, vk::Extent2D extent,
                          vk::ImageUsageFlags usage, FfxVkPortableResourceState state) {
        return FfxVkPortableImage{
            .structSize = sizeof(FfxVkPortableImage),
            .image = static_cast<VkImage>(image),
            .format = static_cast<VkFormat>(format),
            .extent = {extent.width, extent.height},
            .mipCount = 1,
            .arrayLayers = 1,
            .usage = static_cast<VkImageUsageFlags>(usage),
            .aspect = VK_IMAGE_ASPECT_COLOR_BIT,
            .state = state,
        };
    };
    constexpr auto Read = FFX_VK_PORTABLE_RESOURCE_STATE_COMPUTE_READ;
    const FfxVkPortableImage hudless =
        image(g_hudless.image, ColourFormat, g_picture, HudlessUsage, Read);
    const auto [motion_x, motion_y] = MotionScale();
    const FfxVkPortableFrameGenerationPrepareInfo prepare{
        .structSize = sizeof(FfxVkPortableFrameGenerationPrepareInfo),
        .commandBuffer = static_cast<VkCommandBuffer>(cmd),
        .depth = image(g_depth.image, DepthColourFormat, g_size, StorageUsage, Read),
        .motionVectors = image(g_motion.image, MotionFormat, g_size, StorageUsage, Read),
        .renderSize = {g_size.width, g_size.height},
        .jitterOffset = {jitter.x, jitter.y},
        .motionVectorScale = {motion_x, motion_y},
        .frameTimeMilliseconds = view.frame_ms,
        .cameraNear = view.near_plane,
        .cameraFar = view.far_plane,
        .cameraVerticalFovRadians = view.fov,
        .viewSpaceToMeters = 1.0f,
        .minLuminance = 0.0f,
        .maxLuminance = 1.0f,
        .transferFunction = FFX_VK_PORTABLE_TRANSFER_FUNCTION_SRGB,
        .reset = reset ? VK_TRUE : VK_FALSE,
        .frameId = g_frame_id,
    };
    const FfxVkPortableFrameGenerationDispatchInfo dispatch{
        .structSize = sizeof(FfxVkPortableFrameGenerationDispatchInfo),
        .commandBuffer = static_cast<VkCommandBuffer>(cmd),
        .currentColor = image(picture, ColourFormat, g_picture, PictureUsage, Read),
        .hudlessColor = hudless,
        // Absent images still carry their size.
        .distortionField = {.structSize = sizeof(FfxVkPortableImage)},
        .output = image(g_output.image, ColourFormat, g_picture, StorageUsage,
                        FFX_VK_PORTABLE_RESOURCE_STATE_UNORDERED_ACCESS),
        .displaySize = {g_picture.width, g_picture.height},
        .interpolationRect = {0, 0, g_picture.width, g_picture.height},
        .frameTimeMilliseconds = view.frame_ms,
        .cameraNear = view.near_plane,
        .cameraFar = view.far_plane,
        .cameraVerticalFovRadians = view.fov,
        .viewSpaceToMeters = 1.0f,
        .minLuminance = 0.0f,
        .maxLuminance = 1.0f,
        .transferFunction = FFX_VK_PORTABLE_TRANSFER_FUNCTION_SRGB,
        .reset = reset ? VK_TRUE : VK_FALSE,
        .frameId = g_frame_id,
    };
    if (const u64 issues = ffxVkPortableValidateFrameGenerationPrepareInfo(&g_create, &prepare) |
                           ffxVkPortableValidateFrameGenerationDispatchInfo(&g_create, &dispatch);
        issues != FFX_VK_PORTABLE_VALIDATION_NONE) {
        LogFailure("FSR 3.1.4's check of the frame", issues);
        return false;
    }
    if (const FfxVkPortableResult prepared =
            ffxVkPortableFrameGenerationContextPrepare(g_context, &prepare, &hudless);
        prepared != FFX_VK_PORTABLE_OK) {
        LogFailure("FSR 3.1.4's prepare", static_cast<u32>(prepared));
        return false;
    }
    if (const FfxVkPortableResult dispatched =
            ffxVkPortableFrameGenerationContextRecordDispatch(g_context, &dispatch);
        dispatched != FFX_VK_PORTABLE_OK) {
        LogFailure("FSR 3.1.4's dispatch", static_cast<u32>(dispatched));
        return false;
    }
    return true;
}

// Takes the time of a generated frame's present into the game's frame time. A sample counts at
// most twice or half the time so far, so that a pause or a hitch moves it only a little.
void ObserveFrame(Clock::time_point presented) {
    if (g_last_present != Clock::time_point{}) {
        const Clock::duration frame =
            std::chrono::duration_cast<Clock::duration>(std::chrono::seconds{1}) / g_frame_rate;
        const Clock::duration sample =
            std::clamp(presented - g_last_present, g_interval / 2, g_interval * 2);
        g_interval = std::max(g_interval + (sample - g_interval) / 8, frame);
    }
    g_last_present = presented;
}

void PresentPaced() {
    Common::SetCurrentThreadName("GRRport Paced");
    for (;;) {
        PacedFrame frame;
        {
            std::unique_lock lock{g_paced_mutex};
            g_paced_moved.wait(lock, [] { return !g_paced.empty(); });
            frame = g_paced.front();
        }
        // On a lost device it returns at once, and the render thread's next submit fails.
        (void)g_device->device.waitForFences(frame.done, true, UINT64_MAX, g_device->dispatch);
        const Clock::time_point shown = Clock::now();
        {
            std::scoped_lock lock{g_paced_mutex};
            g_paced.front().waited = true;
        }
        g_paced_moved.notify_all();
        LowLatency::BeforePresent(frame.input);
        frame.swapchain->PresentPaced(frame.generated, LowLatency::PresentId(frame.input));
        LowLatency::AfterPresent(frame.input);
        WaitHalfFrame(shown);
        frame.swapchain->PresentPaced(frame.image);
        {
            std::scoped_lock lock{g_paced_mutex};
            g_paced.pop_front();
        }
        g_paced_moved.notify_all();
    }
}

} // namespace

void Start(const Device& device, Memory& memory) {
    g_device = &device;
    g_memory = &memory;
    const Settings::FrameGeneration chosen = Settings::Get().graphics.frame_generation;
    if (chosen == Settings::FrameGeneration::Off) {
        return;
    }
    // The FidelityFX libraries call Vulkan through this dispatcher.
    GrrFsr3::SetDispatcher(device.dispatch);
    GrrFsr3::SetPipelineCache(static_cast<VkPipelineCache>(device.pipeline_cache));
    const vk::PhysicalDeviceFeatures features = device.gpu.getFeatures(device.dispatch);
    FfxVkPortableDeviceCapabilities caps{.structSize = sizeof(caps)};
    if (ffxVkPortableQueryDeviceCapabilities(static_cast<VkPhysicalDevice>(device.gpu), &caps) !=
            FFX_VK_PORTABLE_OK ||
        caps.fsr3FrameGenerationPrerequisites != VK_TRUE ||
        features.shaderStorageImageReadWithoutFormat == VK_FALSE ||
        features.shaderStorageImageExtendedFormats == VK_FALSE) {
        LOG_WARNING(Render_Vulkan, "GRRport: frame generation: the GPU cannot run FSR 3.1's; it "
                                   "stays off");
        return;
    }
    g_subgroup_size_control = caps.subgroupSizeControl == VK_TRUE;
    g_fsr316 = chosen == Settings::FrameGeneration::Fsr316 && Upscaler::ComputeDerivatives();
    if (chosen == Settings::FrameGeneration::Fsr316 && !g_fsr316) {
        LOG_INFO(Render_Vulkan, "GRRport: frame generation: the device takes no derivatives in "
                                "compute shaders, which FSR 3.1.6 needs; FSR 3.1.4 runs");
    }
    if (!MakeInputsPass()) {
        LOG_ERROR(Render_Vulkan, "GRRport: frame generation: no pass for its inputs; it stays off");
        return;
    }
    g_frame_rate = std::max(Settings::Get().game.frame_rate, 1u);
    g_interval =
        std::chrono::duration_cast<Clock::duration>(std::chrono::seconds{1}) / g_frame_rate;
    g_active = true;
}

bool Active() {
    return g_active;
}

void Resize(vk::Extent2D render, vk::Extent2D picture, vk::Image, vk::ImageView depth_view,
            vk::Image, vk::ImageView motion_view) {
    if (!g_active ||
        ((!Made() || render != g_render || picture != g_picture) && !Make(render, picture))) {
        return;
    }
    g_reset = true;
    const std::array infos{
        vk::DescriptorImageInfo{g_sampler, depth_view,
                                vk::ImageLayout::eDepthStencilReadOnlyOptimal},
        vk::DescriptorImageInfo{g_sampler, motion_view, vk::ImageLayout::eGeneral},
        vk::DescriptorImageInfo{{}, g_depth.view, vk::ImageLayout::eGeneral},
        vk::DescriptorImageInfo{{}, g_motion.view, vk::ImageLayout::eGeneral},
    };
    const std::array writes{
        vk::WriteDescriptorSet{
            .dstSet = g_set,
            .dstBinding = 0,
            .descriptorCount = 1,
            .descriptorType = vk::DescriptorType::eCombinedImageSampler,
            .pImageInfo = &infos[0],
        },
        vk::WriteDescriptorSet{
            .dstSet = g_set,
            .dstBinding = 1,
            .descriptorCount = 1,
            .descriptorType = vk::DescriptorType::eCombinedImageSampler,
            .pImageInfo = &infos[1],
        },
        vk::WriteDescriptorSet{
            .dstSet = g_set,
            .dstBinding = 2,
            .descriptorCount = 1,
            .descriptorType = vk::DescriptorType::eStorageImage,
            .pImageInfo = &infos[2],
        },
        vk::WriteDescriptorSet{
            .dstSet = g_set,
            .dstBinding = 3,
            .descriptorCount = 1,
            .descriptorType = vk::DescriptorType::eStorageImage,
            .pImageInfo = &infos[3],
        },
    };
    g_device->device.updateDescriptorSets(writes, {}, g_device->dispatch);
}

bool Presents(const Swapchain& swapchain) {
    if (!Made()) {
        return false;
    }
    const char* paused = nullptr;
    if (swapchain.Hdr()) {
        paused = "the window is HDR";
    } else if (!swapchain.TakesTwo()) {
        paused = "the window has too few images";
    } else if (!Vblank::ShowsMoreThan(g_frame_rate * 2 - g_frame_rate / 20)) {
        // Each image takes a refresh. A monitor just short of twice the rate still counts.
        paused = "with VSync the monitor shows too few frames for the generated ones";
    }
    static const char* logged = "";
    if (std::exchange(logged, paused) != paused) {
        if (paused == nullptr) {
            LOG_INFO(Render_Vulkan,
                     "GRRport: frame generation: on, a generated frame before each of the game's "
                     "{} fps, {}",
                     g_frame_rate,
                     swapchain.Paced() ? "presented by a thread of their own"
                                       : "presented by the render thread");
        } else {
            LOG_INFO(Render_Vulkan, "GRRport: frame generation: paused, {}", paused);
        }
    }
    return paused == nullptr;
}

void Reset() {
    g_reset = true;
}

void CopyHudless(vk::CommandBuffer cmd, vk::Image picture) {
    const auto& dl = g_device->dispatch;
    constexpr auto Source = vk::ImageLayout::eTransferSrcOptimal;
    constexpr auto Target = vk::ImageLayout::eTransferDstOptimal;
    constexpr vk::PipelineStageFlags Drawing = vk::PipelineStageFlagBits::eColorAttachmentOutput |
                                               vk::PipelineStageFlagBits::eFragmentShader;
    constexpr auto Transfer = vk::PipelineStageFlagBits::eTransfer;
    constexpr auto Compute = vk::PipelineStageFlagBits::eComputeShader;
    // After the passes that drew the scene, and the last frame's reads of the copy.
    const std::array before{
        Barrier(picture, ReadOnly, Source, vk::AccessFlagBits::eColorAttachmentWrite,
                vk::AccessFlagBits::eTransferRead),
        Barrier(g_hudless.image, vk::ImageLayout::eUndefined, Target, {},
                vk::AccessFlagBits::eTransferWrite),
    };
    cmd.pipelineBarrier(Drawing | Compute | Transfer, Transfer, {}, {}, {}, before, dl);
    const vk::ImageSubresourceLayers layers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
    cmd.copyImage(picture, Source, g_hudless.image, Target,
                  vk::ImageCopy{.srcSubresource = layers,
                                .dstSubresource = layers,
                                .extent = {g_picture.width, g_picture.height, 1}},
                  dl);
    // Before the 2D pass draws over the picture, and FSR 3.1 reads the copy.
    const std::array after{
        Barrier(picture, Source, ReadOnly, {},
                vk::AccessFlagBits::eColorAttachmentRead |
                    vk::AccessFlagBits::eColorAttachmentWrite | vk::AccessFlagBits::eShaderRead),
        Barrier(g_hudless.image, Target, ReadOnly, vk::AccessFlagBits::eTransferWrite,
                vk::AccessFlagBits::eShaderRead),
    };
    cmd.pipelineBarrier(Transfer, Drawing | Compute, {}, {}, {}, after, dl);
}

bool Record(vk::CommandBuffer cmd, u64 frame, u64 completed, vk::Image picture,
            const Upscaler::View& view) {
    const auto& dl = g_device->dispatch;
    while (!g_kept.empty() && g_kept.front().second <= completed) {
        ffxVkFsr3_3_1_6FrameGenerationContextRetireFrame(g_context_316, g_kept.front().first);
        g_kept.pop_front();
    }
    const bool reset = g_reset || view.cut;
    constexpr auto Undefined = vk::ImageLayout::eUndefined;
    constexpr auto General = vk::ImageLayout::eGeneral;
    constexpr auto ShaderRead = vk::AccessFlagBits::eShaderRead;
    constexpr auto ShaderWrite = vk::AccessFlagBits::eShaderWrite;
    constexpr auto Compute = vk::PipelineStageFlagBits::eComputeShader;
    constexpr auto Transfer = vk::PipelineStageFlagBits::eTransfer;
    constexpr auto Fragment = vk::PipelineStageFlagBits::eFragmentShader;
    constexpr auto ColourOutput = vk::PipelineStageFlagBits::eColorAttachmentOutput;
    constexpr vk::PipelineStageFlags DepthTests = vk::PipelineStageFlagBits::eEarlyFragmentTests |
                                                  vk::PipelineStageFlagBits::eLateFragmentTests;
    // After the passes that wrote the scene's depth and motion, and the last frame's reads of the
    // two copies.
    const vk::MemoryBarrier scene{
        .srcAccessMask = vk::AccessFlagBits::eDepthStencilAttachmentWrite |
                         vk::AccessFlagBits::eColorAttachmentWrite | ShaderWrite,
        .dstAccessMask = ShaderRead,
    };
    const std::array to_write{
        Barrier(g_depth.image, Undefined, General, {}, ShaderWrite),
        Barrier(g_motion.image, Undefined, General, {}, ShaderWrite),
    };
    cmd.pipelineBarrier(DepthTests | ColourOutput | Fragment | Compute, Compute, {}, scene, {},
                        to_write, dl);
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, g_pipeline, dl);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, g_layout, 0, g_set, {}, dl);
    cmd.dispatch((g_size.width + GroupPixels - 1) / GroupPixels,
                 (g_size.height + GroupPixels - 1) / GroupPixels, 1, dl);
    // After them, the 2D pass, and the last frame's present, which read the output.
    const std::array to_generate{
        Barrier(g_depth.image, General, ReadOnly, ShaderWrite, ShaderRead),
        Barrier(g_motion.image, General, ReadOnly, ShaderWrite, ShaderRead),
        Barrier(picture, ReadOnly, ReadOnly, vk::AccessFlagBits::eColorAttachmentWrite, ShaderRead),
        Barrier(g_output.image, Undefined, General, {}, ShaderWrite),
    };
    cmd.pipelineBarrier(Compute | ColourOutput | Fragment, Compute, {}, {}, {}, to_generate, dl);
    // The jitter is in pixels of the scene.
    Upscaler::Offset jitter = Upscaler::Jitter();
    jitter.x *= static_cast<float>(g_size.width) / static_cast<float>(g_render.width);
    jitter.y *= static_cast<float>(g_size.height) / static_cast<float>(g_render.height);
    const bool made = g_context_316 != nullptr ? RecordFsr316(cmd, picture, view, jitter, reset)
                                               : RecordFsr314(cmd, picture, view, jitter, reset);
    if (g_context_316 != nullptr) {
        g_kept.emplace_back(g_frame_id, frame);
    }
    g_frame_id++;
    // Before the presents read the output, and the next frame writes the scene's images and the
    // picture.
    cmd.pipelineBarrier(Compute | Transfer, Fragment | DepthTests | ColourOutput | Compute, {}, {},
                        {}, Barrier(g_output.image, General, ReadOnly, ShaderWrite, ShaderRead),
                        dl);
    g_reset = !made;
    return made && !reset;
}

vk::ImageView GeneratedView() {
    return g_output_view;
}

void HandPresents(Swapchain& swapchain, vk::Fence done, u32 generated, u32 image,
                  const LowLatency::Frame& input) {
    static std::once_flag started;
    std::call_once(started, [] { std::thread(PresentPaced).detach(); });
    {
        std::scoped_lock lock{g_paced_mutex};
        g_paced.push_back({.swapchain = &swapchain,
                           .done = done,
                           .generated = generated,
                           .image = image,
                           .input = input});
    }
    g_paced_moved.notify_all();
}

void WaitHalfFrame(Clock::time_point presented) {
    ObserveFrame(presented);
    const Clock::duration wait = presented + std::min(g_interval / 2, MaxHalfFrame) - Clock::now();
    if (wait > Clock::duration::zero()) {
        Common::AccurateSleep(std::chrono::duration_cast<std::chrono::nanoseconds>(wait), nullptr,
                              false);
    }
}

void WaitPresents(vk::Fence done) {
    std::unique_lock lock{g_paced_mutex};
    g_paced_moved.wait(lock, [done] {
        return std::ranges::none_of(g_paced, [done](const PacedFrame& frame) {
            return !done || (frame.done == done && !frame.waited);
        });
    });
}

} // namespace GrrPort::Grr::FrameGeneration
