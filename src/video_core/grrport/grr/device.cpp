// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <SDL3/SDL_vulkan.h>
#include <fmt/format.h>

#include "common/logging/log.h"
#include "common/path_util.h"
#include "video_core/grrport/grr/device.h"
#include "video_core/grrport/grr/textures.h"
#include "video_core/grrport/settings.h"

namespace GrrPort::Grr {

namespace {

constexpr u32 ApiVersion = VK_API_VERSION_1_2;

// A module's sum and words under its handle. A handle the driver gives out again takes its entry
// over.
struct NotedModule {
    vk::ShaderModule module;
    u64 sum;
    u32 words;
};
std::mutex g_modules_mutex;
std::vector<NotedModule> g_modules;
// The modules of the pipeline the thread is building.
thread_local std::vector<NotedModule> t_building;
constexpr const char* ValidationLayer = "VK_LAYER_KHRONOS_validation";

template <typename Features>
struct Need {
    const char* name;
    vk::Bool32 Features::* member;
};

using Features10 = vk::PhysicalDeviceFeatures;
using Features11 = vk::PhysicalDeviceVulkan11Features;
using Features12 = vk::PhysicalDeviceVulkan12Features;

// The features the renderer cannot run without, for multi-draw indirect, bindless textures and
// buffer addresses held as two 32-bit halves. The device enables these, and a GPU without one of
// them is not picked.
constexpr std::array Needs10{
    Need<Features10>{"multiDrawIndirect", &Features10::multiDrawIndirect},
    Need<Features10>{"drawIndirectFirstInstance", &Features10::drawIndirectFirstInstance},
    Need<Features10>{"samplerAnisotropy", &Features10::samplerAnisotropy},
    Need<Features10>{"textureCompressionBC", &Features10::textureCompressionBC},
};
constexpr std::array Needs11{
    Need<Features11>{"shaderDrawParameters", &Features11::shaderDrawParameters},
};
constexpr std::array Needs12{
    Need<Features12>{"shaderSampledImageArrayNonUniformIndexing",
                     &Features12::shaderSampledImageArrayNonUniformIndexing},
    Need<Features12>{"descriptorBindingSampledImageUpdateAfterBind",
                     &Features12::descriptorBindingSampledImageUpdateAfterBind},
    Need<Features12>{"descriptorBindingUpdateUnusedWhilePending",
                     &Features12::descriptorBindingUpdateUnusedWhilePending},
    Need<Features12>{"descriptorBindingPartiallyBound",
                     &Features12::descriptorBindingPartiallyBound},
    Need<Features12>{"runtimeDescriptorArray", &Features12::runtimeDescriptorArray},
    Need<Features12>{"descriptorBindingVariableDescriptorCount",
                     &Features12::descriptorBindingVariableDescriptorCount},
    Need<Features12>{"bufferDeviceAddress", &Features12::bufferDeviceAddress},
};

constexpr std::array NeededExtensions{VK_KHR_SWAPCHAIN_EXTENSION_NAME};

template <typename Features, std::size_t Count>
void Enable(Features& features, const std::array<Need<Features>, Count>& needs) {
    for (const Need<Features>& need : needs) {
        features.*need.member = VK_TRUE;
    }
}

void Append(std::string& list, std::string_view name) {
    if (!list.empty()) {
        list += ", ";
    }
    list += name;
}

template <typename Features, std::size_t Count>
void AppendMissing(std::string& list, const Features& supported,
                   const std::array<Need<Features>, Count>& needs) {
    for (const Need<Features>& need : needs) {
        if (supported.*need.member == VK_FALSE) {
            Append(list, need.name);
        }
    }
}

// The needed features and extensions the GPU lacks, or empty when it has them all.
std::string Missing(const Device& d, vk::PhysicalDevice gpu) {
    const auto chain =
        gpu.getFeatures2<vk::PhysicalDeviceFeatures2, Features11, Features12>(d.dispatch);
    std::string missing;
    AppendMissing(missing, chain.get<vk::PhysicalDeviceFeatures2>().features, Needs10);
    AppendMissing(missing, chain.get<Features11>(), Needs11);
    AppendMissing(missing, chain.get<Features12>(), Needs12);
    const vk::FormatProperties depth = gpu.getFormatProperties(DepthFormat, d.dispatch);
    if (!(depth.optimalTilingFeatures & vk::FormatFeatureFlagBits::eDepthStencilAttachment)) {
        Append(missing, "D32_SFLOAT depth attachments");
    }
    // mesh.frag's stage holds the bindless array and the shadow map, both counted by these limits.
    const auto properties =
        gpu.getProperties2<vk::PhysicalDeviceProperties2, vk::PhysicalDeviceVulkan12Properties>(
            d.dispatch);
    const auto& limits12 = properties.get<vk::PhysicalDeviceVulkan12Properties>();
    constexpr u32 SampledImages = Textures::FirstDescriptors + 1;
    if (limits12.maxPerStageDescriptorUpdateAfterBindSampledImages < SampledImages ||
        limits12.maxDescriptorSetUpdateAfterBindSampledImages < SampledImages) {
        Append(missing, "16385 sampled images per stage after bind");
    }
    const auto [result, available] = gpu.enumerateDeviceExtensionProperties(nullptr, d.dispatch);
    for (const char* extension : NeededExtensions) {
        const bool found =
            std::ranges::any_of(available, [extension](const vk::ExtensionProperties& property) {
                return std::string_view{property.extensionName.data()} == extension;
            });
        if (!found) {
            Append(missing, extension);
        }
    }
    return missing;
}

// The validation layer checks the renderer's own instance only in runs that set
// GRRPORT_VALIDATION, and only when the loader finds it.
bool HasValidation(const Device& d) {
    if (std::getenv("GRRPORT_VALIDATION") == nullptr) {
        return false;
    }
    const auto [result, layers] = vk::enumerateInstanceLayerProperties(d.dispatch);
    if (result != vk::Result::eSuccess) {
        return false;
    }
    return std::ranges::any_of(layers, [](const vk::LayerProperties& layer) {
        return std::strcmp(layer.layerName, ValidationLayer) == 0;
    });
}

bool CreateInstance(Device& d) {
    const auto get_proc =
        reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_Vulkan_GetVkGetInstanceProcAddr());
    if (get_proc == nullptr) {
        LOG_ERROR(Render_Vulkan, "GRRport: no Vulkan loader: {}", SDL_GetError());
        return false;
    }
    d.dispatch.init(get_proc);
    Uint32 count = 0;
    const char* const* surface_extensions = SDL_Vulkan_GetInstanceExtensions(&count);
    if (surface_extensions == nullptr) {
        LOG_ERROR(Render_Vulkan, "GRRport: no surface extensions: {}", SDL_GetError());
        return false;
    }
    std::vector<const char*> extensions{surface_extensions, surface_extensions + count};
    // Surfaces offer HDR colour spaces with it.
    if (Settings::Get().display.hdr) {
        const auto [listed, available] =
            vk::enumerateInstanceExtensionProperties(nullptr, d.dispatch);
        if (std::ranges::any_of(available, [](const vk::ExtensionProperties& extension) {
                return std::string_view{extension.extensionName.data()} ==
                       VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME;
            })) {
            extensions.push_back(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);
        }
    }
    const vk::ApplicationInfo application{
        .pApplicationName = "GRRport",
        .apiVersion = ApiVersion,
    };
    const bool validation = HasValidation(d);
    const vk::InstanceCreateInfo info{
        .pApplicationInfo = &application,
        .enabledLayerCount = validation ? 1u : 0u,
        .ppEnabledLayerNames = &ValidationLayer,
        .enabledExtensionCount = static_cast<u32>(extensions.size()),
        .ppEnabledExtensionNames = extensions.data(),
    };
    const auto [result, instance] = vk::createInstance(info, nullptr, d.dispatch);
    if (result != vk::Result::eSuccess) {
        LOG_ERROR(Render_Vulkan, "GRRport: no Vulkan instance: {}", vk::to_string(result));
        return false;
    }
    d.instance = instance;
    d.dispatch.init(instance);
    if (validation) {
        LOG_INFO(Render_Vulkan, "GRRport: the validation layer checks the renderer");
    }
    return true;
}

std::optional<u32> PresentFamily(const Device& d, vk::PhysicalDevice gpu) {
    const auto families = gpu.getQueueFamilyProperties(d.dispatch);
    for (u32 i = 0; i < families.size(); i++) {
        if (!(families[i].queueFlags & vk::QueueFlagBits::eGraphics)) {
            continue;
        }
        const auto [result, present] = gpu.getSurfaceSupportKHR(i, d.surface, d.dispatch);
        if (result == vk::Result::eSuccess && present) {
            return i;
        }
    }
    return std::nullopt;
}

bool PickGpu(Device& d) {
    const auto [result, gpus] = d.instance.enumeratePhysicalDevices(d.dispatch);
    if (result != vk::Result::eSuccess) {
        return false;
    }
    bool found = false;
    for (const vk::PhysicalDevice gpu : gpus) {
        const auto properties = gpu.getProperties(d.dispatch);
        const std::string_view name{properties.deviceName.data()};
        if (properties.apiVersion < ApiVersion) {
            LOG_INFO(Render_Vulkan, "GRRport: {} has Vulkan {}.{}; the renderer needs 1.2", name,
                     VK_API_VERSION_MAJOR(properties.apiVersion),
                     VK_API_VERSION_MINOR(properties.apiVersion));
            continue;
        }
        const std::optional<u32> family = PresentFamily(d, gpu);
        if (!family) {
            LOG_INFO(Render_Vulkan, "GRRport: {} cannot present to the window", name);
            continue;
        }
        if (const std::string missing = Missing(d, gpu); !missing.empty()) {
            LOG_INFO(Render_Vulkan, "GRRport: {} lacks {}", name, missing);
            continue;
        }
        const bool discrete = properties.deviceType == vk::PhysicalDeviceType::eDiscreteGpu;
        if (!found || discrete) {
            d.gpu = gpu;
            d.queue_family = *family;
            found = true;
        }
        if (discrete) {
            break;
        }
    }
    return found;
}

} // namespace

namespace {

std::filesystem::path PipelineCachePath() {
    return Common::FS::GetUserPath(Common::FS::PathType::UserDir) / "pipelines.bin";
}

// The bytes the cache was made from. The driver's data grows with each pipeline it adds.
std::size_t g_cache_bytes = 0;

void LoadPipelineCache(Device& d) {
    std::vector<char> data;
    if (std::ifstream in{PipelineCachePath(), std::ios::binary | std::ios::ate}; in.good()) {
        data.resize(static_cast<std::size_t>(in.tellg()));
        in.seekg(0);
        if (!in.read(data.data(), static_cast<std::streamsize>(data.size()))) {
            data.clear();
        }
    }
    // The driver ignores what another driver or GPU wrote.
    const auto [result, cache] = d.device.createPipelineCache(
        {.initialDataSize = data.size(), .pInitialData = data.data()}, nullptr, d.dispatch);
    if (result == vk::Result::eSuccess) {
        d.pipeline_cache = cache;
        g_cache_bytes = data.size();
    }
    LOG_INFO(Render_Vulkan, "GRRport: pipeline cache of {} bytes", g_cache_bytes);
}

} // namespace

void SavePipelineCache(const Device& d) {
    if (!d.pipeline_cache) {
        return;
    }
    const auto [result, data] = d.device.getPipelineCacheData(d.pipeline_cache, d.dispatch);
    if (result != vk::Result::eSuccess || data.empty() || data.size() == g_cache_bytes) {
        return;
    }
    // Written beside the last file and renamed over it, so that a quit mid-write keeps that one.
    const std::filesystem::path path = PipelineCachePath();
    std::filesystem::path written = path;
    written += ".new";
    std::error_code error;
    {
        std::ofstream out{written, std::ios::binary | std::ios::trunc};
        out.write(reinterpret_cast<const char*>(data.data()),
                  static_cast<std::streamsize>(data.size()));
        out.flush();
        if (!out.good()) {
            error = std::make_error_code(std::errc::io_error);
        }
    }
    if (!error) {
        std::filesystem::rename(written, path, error);
    }
    if (error) {
        LOG_ERROR(Render_Vulkan, "GRRport: could not write the pipeline cache: {}",
                  error.message());
    } else {
        LOG_INFO(Render_Vulkan, "GRRport: pipeline cache of {} bytes written", data.size());
    }
}

bool CreateDevice(SDL_Window* window, Device& d) {
    if (!CreateInstance(d)) {
        return false;
    }
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    if (!SDL_Vulkan_CreateSurface(window, d.instance, nullptr, &surface)) {
        LOG_ERROR(Render_Vulkan, "GRRport: no surface: {}", SDL_GetError());
        return false;
    }
    d.surface = surface;
    if (!PickGpu(d)) {
        LOG_ERROR(Render_Vulkan, "GRRport: no GPU has what the renderer needs");
        return false;
    }

    vk::PhysicalDeviceVulkan12Features features12;
    vk::PhysicalDeviceVulkan11Features features11{.pNext = &features12};
    vk::PhysicalDeviceFeatures2 features{.pNext = &features11};
    Enable(features.features, Needs10);
    Enable(features11, Needs11);
    Enable(features12, Needs12);
    // Geometry shaders where the GPU has them: the enemies' triangles are split by one, as the
    // game splits them; without, they are drawn as the meshes hold them.
    d.geometry_shaders = d.gpu.getFeatures(d.dispatch).geometryShader != VK_FALSE;
    features.features.geometryShader = d.geometry_shaders;

    const float priority = 1.0f;
    const vk::DeviceQueueCreateInfo queue_info{
        .queueFamilyIndex = d.queue_family,
        .queueCount = 1,
        .pQueuePriorities = &priority,
    };
    std::vector<const char*> extensions{NeededExtensions.begin(), NeededExtensions.end()};
    const auto [extensions_result, available] =
        d.gpu.enumerateDeviceExtensionProperties(nullptr, d.dispatch);
    d.memory_budget = std::ranges::any_of(available, [](const vk::ExtensionProperties& extension) {
        return std::string_view{extension.extensionName.data()} ==
               VK_EXT_MEMORY_BUDGET_EXTENSION_NAME;
    });
    if (d.memory_budget) {
        extensions.push_back(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
    }
    d.hdr_metadata = Settings::Get().display.hdr &&
                     std::ranges::any_of(available, [](const vk::ExtensionProperties& extension) {
                         return std::string_view{extension.extensionName.data()} ==
                                VK_EXT_HDR_METADATA_EXTENSION_NAME;
                     });
    if (d.hdr_metadata) {
        extensions.push_back(VK_EXT_HDR_METADATA_EXTENSION_NAME);
    }
    const vk::DeviceCreateInfo info{
        .pNext = &features,
        .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queue_info,
        .enabledExtensionCount = static_cast<u32>(extensions.size()),
        .ppEnabledExtensionNames = extensions.data(),
    };
    const auto [result, device] = d.gpu.createDevice(info, nullptr, d.dispatch);
    if (result != vk::Result::eSuccess) {
        LOG_ERROR(Render_Vulkan, "GRRport: no device: {}", vk::to_string(result));
        return false;
    }
    d.device = device;
    d.dispatch.init(device);
    d.queue = device.getQueue(d.queue_family, 0, d.dispatch);

    const auto properties = d.gpu.getProperties(d.dispatch);
    const auto families = d.gpu.getQueueFamilyProperties(d.dispatch);
    if (families[d.queue_family].timestampValidBits != 0) {
        d.timestamp_period = properties.limits.timestampPeriod;
    }
    // The driver's name and version text tell its shader compilers apart (AMD's Windows driver
    // has two).
    const auto driver =
        d.gpu
            .getProperties2<vk::PhysicalDeviceProperties2, vk::PhysicalDeviceDriverProperties>(
                d.dispatch)
            .get<vk::PhysicalDeviceDriverProperties>();
    LOG_INFO(Render_Vulkan,
             "GRRport: renderer device {} with Vulkan {}.{} (queue family {}), driver {} {}",
             properties.deviceName.data(), VK_API_VERSION_MAJOR(properties.apiVersion),
             VK_API_VERSION_MINOR(properties.apiVersion), d.queue_family, driver.driverName.data(),
             driver.driverInfo.data());
    LoadPipelineCache(d);
    return true;
}

vk::ShaderModule CreateModule(const Device& d, std::span<const u32> code) {
    const vk::ShaderModule module =
        d.device
            .createShaderModule({.codeSize = code.size_bytes(), .pCode = code.data()}, nullptr,
                                d.dispatch)
            .value;
    if (!module) {
        return module;
    }
    u64 sum = 0xcbf29ce484222325;
    for (const std::byte byte : std::as_bytes(code)) {
        sum = (sum ^ std::to_integer<u64>(byte)) * 0x100000001b3;
    }
    const NotedModule noted{module, sum, static_cast<u32>(code.size())};
    std::scoped_lock lock{g_modules_mutex};
    const auto at = std::ranges::find(g_modules, module, &NotedModule::module);
    if (at != g_modules.end()) {
        *at = noted;
    } else {
        g_modules.push_back(noted);
    }
    return module;
}

BuildNote::BuildNote(std::initializer_list<vk::ShaderModule> modules) {
    std::scoped_lock lock{g_modules_mutex};
    t_building.clear();
    for (const vk::ShaderModule module : modules) {
        const auto at = std::ranges::find(g_modules, module, &NotedModule::module);
        if (at != g_modules.end()) {
            t_building.push_back(*at);
        }
    }
}

BuildNote::~BuildNote() {
    t_building.clear();
}

std::string BeingBuilt() {
    std::string text;
    for (const NotedModule& noted : t_building) {
        text +=
            fmt::format("{}{:016x} of {} words", text.empty() ? "" : ", ", noted.sum, noted.words);
    }
    return text;
}

void LogNoPipeline(vk::Result result) {
    LOG_ERROR(Render_Vulkan, "GRRport: no pipeline: {}; modules {}", vk::to_string(result),
              BeingBuilt());
}

} // namespace GrrPort::Grr
