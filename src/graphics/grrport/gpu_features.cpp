// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <span>
#include <string_view>

#include "graphics/grr_fsr3/dlss_ngx.h"
#include "graphics/grr_fsr3/fsr4_assets.h"
#include "graphics/grr_fsr3/xess_vulkan.h"
#include "graphics/grrport/gpu_features.h"
#ifdef _WIN32
#include "graphics/grrport/held_space.h"
#endif

namespace GrrPort {

namespace {

// The subgroup operations FSR 3.1 asks of compute shaders.
constexpr vk::SubgroupFeatureFlags SubgroupOperations =
    vk::SubgroupFeatureFlagBits::eBasic | vk::SubgroupFeatureFlagBits::eVote |
    vk::SubgroupFeatureFlagBits::eArithmetic | vk::SubgroupFeatureFlagBits::eBallot |
    vk::SubgroupFeatureFlagBits::eShuffle | vk::SubgroupFeatureFlagBits::eQuad;

bool Has(std::span<const vk::ExtensionProperties> extensions, std::string_view name) {
    return std::ranges::any_of(extensions, [name](const vk::ExtensionProperties& extension) {
        return name == extension.extensionName.data();
    });
}

// The features of the GPU that PickGpu of grr/device.cpp takes, as far as it can be told without
// a window: the first discrete one, else the first.
GpuFeatures Detect() {
#ifdef _WIN32
    // The launcher asks before the game's memory is reserved, in the same process.
    const HeldSpace held{1ull << 40};
#endif
    // The loader itself, not SDL's: the Windows launcher runs before SDL's video starts.
    const vk::detail::DynamicLoader loader;
    if (!loader.success()) {
        return {};
    }
    vk::detail::DispatchLoaderDynamic dispatch;
    dispatch.init(loader);
    const vk::ApplicationInfo application{
        .pApplicationName = "GRRport",
        .apiVersion = VK_API_VERSION_1_2,
    };
    const char* const layer = AntiLagLayer(dispatch);
    const vk::InstanceCreateInfo info{
        .pApplicationInfo = &application,
        .enabledLayerCount = layer != nullptr ? 1u : 0u,
        .ppEnabledLayerNames = &layer,
    };
    const auto [result, instance] = vk::createInstance(info, nullptr, dispatch);
    if (result != vk::Result::eSuccess) {
        return {};
    }
    dispatch.init(instance);
    vk::PhysicalDevice picked;
    const auto [listed, gpus] = instance.enumeratePhysicalDevices(dispatch);
    for (const vk::PhysicalDevice gpu : gpus) {
        const auto properties = gpu.getProperties(dispatch);
        if (properties.apiVersion < VK_API_VERSION_1_2) {
            continue;
        }
        const bool discrete = properties.deviceType == vk::PhysicalDeviceType::eDiscreteGpu;
        if (!picked || discrete) {
            picked = gpu;
        }
        if (discrete) {
            break;
        }
    }
    const GpuFeatures features = picked ? FeaturesOf(picked, dispatch) : GpuFeatures{};
    instance.destroy(nullptr, dispatch);
    return features;
}

} // namespace

bool GpuFeatures::Runs(Settings::Upscaler upscaler) const {
    switch (upscaler) {
    case Settings::Upscaler::Fsr3:
        return fsr3;
    case Settings::Upscaler::Fsr4:
        return fsr4;
    case Settings::Upscaler::Dlss:
        return dlss;
    case Settings::Upscaler::Xess:
        return xess;
    default:
        return true;
    }
}

bool GpuFeatures::Runs(Settings::FrameGeneration generation) const {
    switch (generation) {
    case Settings::FrameGeneration::Fsr314:
        return fsr314;
    case Settings::FrameGeneration::Fsr316:
        return fsr316;
    default:
        return true;
    }
}

bool GpuFeatures::Runs(Settings::LowLatency mode) const {
    switch (mode) {
    case Settings::LowLatency::Reflex:
        return reflex;
    case Settings::LowLatency::AntiLag2:
        return anti_lag;
    default:
        return true;
    }
}

bool RunsLowLatency(vk::PhysicalDevice gpu, const vk::detail::DispatchLoaderDynamic& dispatch,
                    Settings::LowLatency mode) {
    if (mode == Settings::LowLatency::Off || mode == Settings::LowLatency::Universal) {
        return true;
    }
    const auto [result, extensions] = gpu.enumerateDeviceExtensionProperties(nullptr, dispatch);
    const auto supported =
        gpu.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceVulkan12Features,
                         vk::PhysicalDevicePresentIdFeaturesKHR,
                         vk::PhysicalDeviceAntiLagFeaturesAMD>(dispatch);
    if (mode == Settings::LowLatency::AntiLag2) {
        return Has(extensions, VK_AMD_ANTI_LAG_EXTENSION_NAME) &&
               supported.get<vk::PhysicalDeviceAntiLagFeaturesAMD>().antiLag;
    }
    // Reflex's markers name presents by their ids, and its sleep signals a timeline semaphore.
    return Has(extensions, VK_NV_LOW_LATENCY_2_EXTENSION_NAME) &&
           Has(extensions, VK_KHR_PRESENT_ID_EXTENSION_NAME) &&
           supported.get<vk::PhysicalDevicePresentIdFeaturesKHR>().presentId &&
           supported.get<vk::PhysicalDeviceVulkan12Features>().timelineSemaphore;
}

const char* AntiLagLayer(const vk::detail::DispatchLoaderDynamic& dispatch) {
    static constexpr const char* Name = "VK_LAYER_MESA_anti_lag";
    const auto [result, layers] = vk::enumerateInstanceLayerProperties(dispatch);
    const bool found = std::ranges::any_of(layers, [](const vk::LayerProperties& layer) {
        return std::string_view{layer.layerName.data()} == Name;
    });
    return found ? Name : nullptr;
}

GpuFeatures FeaturesOf(vk::PhysicalDevice gpu, const vk::detail::DispatchLoaderDynamic& dispatch) {
    const auto [result, extensions] = gpu.enumerateDeviceExtensionProperties(nullptr, dispatch);
    // A structure of an extension the GPU lacks stays zero.
    const auto supported =
        gpu.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceVulkan12Features,
                         vk::PhysicalDeviceComputeShaderDerivativesFeaturesKHR,
                         vk::PhysicalDeviceShaderIntegerDotProductFeatures,
                         vk::PhysicalDeviceSubgroupSizeControlFeatures>(dispatch);
    const vk::PhysicalDeviceFeatures& core = supported.get().features;
    const auto properties =
        gpu.getProperties2<vk::PhysicalDeviceProperties2, vk::PhysicalDeviceVulkan11Properties>(
            dispatch);
    const auto& subgroups = properties.get<vk::PhysicalDeviceVulkan11Properties>();
    // The renderer's device is one of Vulkan 1.2, so what later versions hold needs its extension.
    const bool derivatives = Has(extensions, VK_KHR_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME) &&
                             supported.get<vk::PhysicalDeviceComputeShaderDerivativesFeaturesKHR>()
                                 .computeDerivativeGroupLinear;
    const bool dot_products =
        Has(extensions, VK_KHR_SHADER_INTEGER_DOT_PRODUCT_EXTENSION_NAME) &&
        supported.get<vk::PhysicalDeviceShaderIntegerDotProductFeatures>().shaderIntegerDotProduct;
    const bool subgroup_sizes =
        Has(extensions, VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME) &&
        supported.get<vk::PhysicalDeviceSubgroupSizeControlFeatures>().subgroupSizeControl;
    // The storage images of every version of FSR.
    const bool images =
        core.shaderStorageImageWriteWithoutFormat && core.shaderStorageImageExtendedFormats;
    GpuFeatures features;
    features.fsr3 =
        images && (subgroups.subgroupSupportedStages & vk::ShaderStageFlagBits::eCompute) &&
        (subgroups.subgroupSupportedOperations & SubgroupOperations) == SubgroupOperations;
    features.fsr314 = features.fsr3 && core.shaderStorageImageReadWithoutFormat;
    features.fsr316 = features.fsr314 && derivatives;
    features.fsr4 = images && derivatives && dot_products && subgroup_sizes &&
                    supported.get<vk::PhysicalDeviceVulkan12Features>().shaderFloat16 &&
                    GrrFsr3::Fsr4AssetsPresent();
    features.dlss = GrrFsr3::DlssAvailable(gpu, dispatch);
    features.xess =
        properties.get().properties.apiVersion >= VK_API_VERSION_1_3 && GrrFsr3::XessAvailable();
    features.reflex = RunsLowLatency(gpu, dispatch, Settings::LowLatency::Reflex);
    features.anti_lag = RunsLowLatency(gpu, dispatch, Settings::LowLatency::AntiLag2);
    return features;
}

const GpuFeatures& DetectedGpu() {
    static const GpuFeatures features = [] {
        // A driver may throw; the launcher still opens, and the game's start names the error.
        try {
            return Detect();
        } catch (...) {
            return GpuFeatures{};
        }
    }();
    return features;
}

} // namespace GrrPort
