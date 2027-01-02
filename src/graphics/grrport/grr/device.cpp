// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_vulkan.h>
#include <fmt/format.h>
#ifdef _WIN32
#include <windows.h>
#endif

#include "common/logging/log.h"
#include "graphics/grrport/crash_catcher.h"
#include "graphics/grrport/gpu_features.h"
#include "graphics/grrport/grr/device.h"
#include "graphics/grrport/grr/low_latency.h"
#include "graphics/grrport/grr/textures.h"
#include "graphics/grrport/grr/upscaler.h"
#include "graphics/grrport/pipelines.h"
#include "graphics/grrport/settings.h"
#include "graphics/grrport/splash.h"

namespace GrrPort::Grr {

namespace {

constexpr u32 ApiVersion = VK_API_VERSION_1_2;

#ifdef __APPLE__
// A window's surface to make, and whether it was made.
struct SurfaceRequest {
    SDL_Window* window;
    VkInstance instance;
    VkSurfaceKHR surface;
    bool made;
};

void SDLCALL CreateSurfaceOnMainThread(void* data) {
    auto* request = static_cast<SurfaceRequest*>(data);
    request->made =
        SDL_Vulkan_CreateSurface(request->window, request->instance, nullptr, &request->surface);
}
#endif

#ifdef _WIN32
// A number under Windows' settings for graphics drivers, for the log.
std::string GraphicsDriversValue(const std::wstring& key, const wchar_t* name) {
    DWORD value = 0;
    DWORD size = sizeof(value);
    const LSTATUS status =
        RegGetValueW(HKEY_LOCAL_MACHINE,
                     (L"SYSTEM\\CurrentControlSet\\Control\\GraphicsDrivers\\" + key).c_str(), name,
                     RRF_RT_REG_DWORD, nullptr, &value, &size);
    return status == ERROR_SUCCESS ? std::to_string(value) : "not set";
}
#endif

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
    // Only XeSS needs a newer Vulkan than the renderer.
    const u32 version = Settings::Get().graphics.upscaler == Settings::Upscaler::Xess
                            ? std::min(vk::enumerateInstanceVersion(d.dispatch).value,
                                       static_cast<u32>(VK_API_VERSION_1_3))
                            : ApiVersion;
    Upscaler::ExtendInstance(extensions, version, d.dispatch);
    const vk::ApplicationInfo application{
        .pApplicationName = "GRRport",
        .apiVersion = version,
    };
    const bool validation = HasValidation(d);
    std::vector<const char*> layers;
    if (validation) {
        layers.push_back(ValidationLayer);
    }
    if (Settings::Get().graphics.low_latency == Settings::LowLatency::AntiLag2) {
        if (const char* const layer = AntiLagLayer(d.dispatch)) {
            layers.push_back(layer);
        }
    }
    const vk::InstanceCreateInfo info{
        .pApplicationInfo = &application,
        .enabledLayerCount = static_cast<u32>(layers.size()),
        .ppEnabledLayerNames = layers.data(),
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

bool CreateDevice(SDL_Window* window, Device& d) {
    if (!CreateInstance(d)) {
        return false;
    }
    VkSurfaceKHR surface = VK_NULL_HANDLE;
#ifdef __APPLE__
    // macOS shows the surface's Metal layer only when the main thread makes it: with one from a
    // thread without a run loop the window stays black.
    SurfaceRequest request{window, d.instance, VK_NULL_HANDLE, false};
    const bool made =
        SDL_RunOnMainThread(&CreateSurfaceOnMainThread, &request, true) && request.made;
    surface = request.surface;
#else
    const bool made = SDL_Vulkan_CreateSurface(window, d.instance, nullptr, &surface);
#endif
    if (!made) {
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
    d.draw_indirect_count = d.gpu.getFeatures2<vk::PhysicalDeviceFeatures2, Features12>(d.dispatch)
                                .get<Features12>()
                                .drawIndirectCount != VK_FALSE;
    features12.drawIndirectCount = d.draw_indirect_count;

    const auto families = d.gpu.getQueueFamilyProperties(d.dispatch);
    // A present waits for the work submitted to its queue before it, so frame generation's take a
    // queue of their own: another of the graphics family, where overlays draw as they do without
    // it, else one of a family that presents. The copies take one of a compute family if there is
    // one: the queues of the graphics family may share the hardware that draws the next frame.
    std::optional<u32> present_family;
    std::optional<u32> copy_family;
    if (Settings::Get().graphics.frame_generation != Settings::FrameGeneration::Off) {
        if (families[d.queue_family].queueCount > 1) {
            present_family = d.queue_family;
        }
        constexpr auto Graphics = vk::QueueFlagBits::eGraphics;
        constexpr auto Compute = vk::QueueFlagBits::eCompute;
        for (u32 i = 0; !present_family && i < families.size(); i++) {
            const auto [result, presents] = d.gpu.getSurfaceSupportKHR(i, d.surface, d.dispatch);
            const bool copies = static_cast<bool>(
                families[i].queueFlags & (Graphics | Compute | vk::QueueFlagBits::eTransfer));
            if (i != d.queue_family && result == vk::Result::eSuccess && presents && copies) {
                present_family = i;
            }
        }
        copy_family = present_family;
        for (u32 i = 0; present_family == d.queue_family && i < families.size(); i++) {
            if ((families[i].queueFlags & (Graphics | Compute)) == Compute) {
                copy_family = i;
                break;
            }
        }
    }
    const bool present_in_family = present_family == d.queue_family;
    constexpr std::array Priorities{1.0f, 1.0f};
    std::vector<vk::DeviceQueueCreateInfo> queue_infos{{
        .queueFamilyIndex = d.queue_family,
        .queueCount = present_in_family ? 2u : 1u,
        .pQueuePriorities = Priorities.data(),
    }};
    if (copy_family && copy_family != d.queue_family) {
        queue_infos.push_back({
            .queueFamilyIndex = *copy_family,
            .queueCount = 1,
            .pQueuePriorities = Priorities.data(),
        });
    }
    std::vector<const char*> extensions{NeededExtensions.begin(), NeededExtensions.end()};
    const auto [extensions_result, available] =
        d.gpu.enumerateDeviceExtensionProperties(nullptr, d.dispatch);
    const auto has = [&available](std::string_view name) {
        return std::ranges::any_of(available, [name](const vk::ExtensionProperties& extension) {
            return std::string_view{extension.extensionName.data()} == name;
        });
    };
    d.memory_budget = has(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
    if (d.memory_budget) {
        extensions.push_back(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
    }
    d.hdr_metadata = Settings::Get().display.hdr && has(VK_EXT_HDR_METADATA_EXTENSION_NAME);
    if (d.hdr_metadata) {
        extensions.push_back(VK_EXT_HDR_METADATA_EXTENSION_NAME);
    }
    d.mutable_swapchains = has(VK_KHR_SWAPCHAIN_MUTABLE_FORMAT_EXTENSION_NAME);
    if (d.mutable_swapchains) {
        extensions.push_back(VK_KHR_SWAPCHAIN_MUTABLE_FORMAT_EXTENSION_NAME);
    }
    CrashCatcher::Extend(d, available, extensions, features);
    LowLatency::ExtendDevice(d, extensions, features, features12);
    vk::DeviceCreateInfo info{
        .pNext = &features,
        .queueCreateInfoCount = static_cast<u32>(queue_infos.size()),
        .pQueueCreateInfos = queue_infos.data(),
        .enabledExtensionCount = static_cast<u32>(extensions.size()),
        .ppEnabledExtensionNames = extensions.data(),
    };
    Upscaler::ExtendDevice(d.instance, d.gpu, d.dispatch, info, features, features11, features12);
    const auto [result, device] = d.gpu.createDevice(info, nullptr, d.dispatch);
    if (result != vk::Result::eSuccess) {
        LOG_ERROR(Render_Vulkan, "GRRport: no device: {}", vk::to_string(result));
        return false;
    }
    d.device = device;
    d.dispatch.init(device);
    d.queue = device.getQueue(d.queue_family, 0, d.dispatch);
    if (present_family) {
        d.present_family = *present_family;
        d.present_queue = device.getQueue(*present_family, present_in_family ? 1 : 0, d.dispatch);
        d.copy_family = *copy_family;
        d.copy_queue = copy_family == present_family ? d.present_queue
                                                     : device.getQueue(*copy_family, 0, d.dispatch);
        LOG_INFO(Render_Vulkan,
                 "GRRport: frame generation copies through queue family {} and presents through {}",
                 d.copy_family, d.present_family);
    }
    Pipelines::LoadCache(d, info);
    Upscaler::OnDeviceCreated(d);

    const auto properties = d.gpu.getProperties(d.dispatch);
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
    d.driver_id = driver.driverID;
    // KosmicKrisp ends the render pass at each draw with a geometry stage and loads the whole
    // picture again behind it.
    d.vertex_splits = d.driver_id == vk::DriverId::eMesaKosmickrisp;
    LOG_INFO(Render_Vulkan,
             "GRRport: renderer device {} with Vulkan {}.{} (queue family {}), driver {} {}",
             properties.deviceName.data(), VK_API_VERSION_MAJOR(properties.apiVersion),
             VK_API_VERSION_MINOR(properties.apiVersion), d.queue_family, driver.driverName.data(),
             driver.driverInfo.data());
#ifdef _WIN32
    if (d.driver_id == vk::DriverId::eIntelProprietaryWindows) {
        // With Windows' GPU preemption on, Ice Lake GPUs are lost in the world.
        LOG_INFO(Render_Vulkan, "GRRport: Windows' EnablePreemption is {}, its TdrDelay {}",
                 GraphicsDriversValue(L"Scheduler", L"EnablePreemption"),
                 GraphicsDriversValue(L"", L"TdrDelay"));
    }
#endif
    return true;
}

vk::DescriptorBindingFlags SamplerArrayFlags(const Device& d) {
    return d.driver_id == vk::DriverId::eIntelOpenSourceMESA
               ? vk::DescriptorBindingFlagBits::ePartiallyBound
               : vk::DescriptorBindingFlags{};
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
    Splash::Step();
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
