// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <fmt/format.h>
#include <openssl/evp.h>

#include "common/logging/log.h"
#include "common/path_util.h"
#include "graphics/grr_fsr3/dlss_ngx.h"
#include "graphics/grr_fsr3/fsr4_assets.h"
#include "graphics/grr_fsr3/fsr4_lite_bridge.h"
#include "graphics/grr_fsr3/shaders/fsr4_main_1080_pass0_comp.h"
#include "graphics/grr_fsr3/shaders/fsr4_main_1080_pass2_comp.h"
#include "graphics/grr_fsr3/shaders/fsr4_main_1080_pass2_fma_comp.h"
#include "graphics/grr_fsr3/shaders/fsr4_main_1080_pass5_comp.h"
#include "graphics/grr_fsr3/shaders/fsr4_main_1080_pass5_fma_comp.h"
#include "graphics/grr_fsr3/shaders/fsr4_main_1080_pass7_comp.h"
#include "graphics/grr_fsr3/shaders/fsr4_main_1080_pass7_fma_comp.h"
#include "graphics/grr_fsr3/shaders/fsr4_main_1080_pass9_comp.h"
#include "graphics/grr_fsr3/shaders/fsr4_main_1080_pass9_fma_comp.h"
#include "graphics/grr_fsr3/vk_trampolines.h"
#include "graphics/grr_fsr3/xess_vulkan.h"
#include "graphics/grrport/grr/device.h"
#include "graphics/grrport/grr/upscale_passes.h"
#include "graphics/grrport/grr/upscaler.h"
#include "graphics/grrport/settings.h"

// <vulkan/vulkan.h> must first be included through vk_common.h, which configures it.
#include <ffx_vk_portable.h>

namespace GrrPort::Grr::Upscaler {

namespace {

using Clock = std::chrono::steady_clock;

constexpr vk::Format OutputFormat = vk::Format::eR16G16B16A16Sfloat;
constexpr vk::Format ColourFormat = vk::Format::eR8G8B8A8Srgb;
constexpr vk::Format MotionFormat = vk::Format::eR16G16Sfloat;
// The frame times the upscalers take, in milliseconds.
constexpr float MinFrameMs = 0.1f;
constexpr float MaxFrameMs = 200.0f;
// The SHA-256 of AMD's FSR 4 modules whose results the FSR4_MAIN_1080 modules reproduce, and of
// fsr4_lite_main_initializer.bin, which holds the weights that passes 2, 5 and 9 have compiled in.
constexpr std::array<u8, 32> MainPass0Sha256{
    0xa2, 0x63, 0xf2, 0x09, 0xcc, 0x51, 0x42, 0xcd, 0xd4, 0x69, 0x9a, 0x5e, 0x78, 0x27, 0x8a, 0x90,
    0x3a, 0x7d, 0x79, 0x6f, 0x58, 0x17, 0x7e, 0x06, 0x1e, 0x63, 0xb9, 0xc5, 0xd2, 0xe3, 0xc8, 0xaf,
};
constexpr std::array<u8, 32> MainPass2Sha256{
    0xde, 0x1b, 0x1b, 0x63, 0x5c, 0x54, 0xb8, 0xb2, 0xe3, 0x79, 0x43, 0x18, 0x98, 0xd2, 0x16, 0xf4,
    0xb0, 0xf4, 0xa5, 0xdd, 0x3a, 0xee, 0xbf, 0x61, 0x9a, 0x48, 0x6d, 0x93, 0x03, 0x14, 0x05, 0x9c,
};
constexpr std::array<u8, 32> MainPass5Sha256{
    0x8f, 0x36, 0xeb, 0xe7, 0xc1, 0x45, 0x54, 0xa1, 0xe3, 0x89, 0x06, 0xba, 0x84, 0xe6, 0xf8, 0x1b,
    0xda, 0xed, 0xe6, 0xa1, 0x99, 0xcf, 0xfb, 0xff, 0xbe, 0xb1, 0xa8, 0xee, 0x05, 0xad, 0x18, 0x18,
};
constexpr std::array<u8, 32> MainPass7Sha256{
    0xc3, 0x07, 0x1c, 0x31, 0x30, 0x16, 0x41, 0xcd, 0x57, 0x8d, 0xb5, 0x4d, 0xd6, 0xbb, 0x73, 0x9c,
    0x05, 0x6f, 0x95, 0xe4, 0x13, 0xb8, 0x06, 0x7c, 0x65, 0x24, 0xdf, 0x10, 0x8b, 0xd4, 0xc4, 0x49,
};
constexpr std::array<u8, 32> MainPass9Sha256{
    0xed, 0x47, 0xf0, 0x18, 0x77, 0xa9, 0x5c, 0x55, 0x69, 0x73, 0x70, 0xae, 0x84, 0x85, 0xd3, 0xa1,
    0xdf, 0x60, 0x8d, 0x3e, 0x52, 0x6e, 0xae, 0x85, 0xe4, 0x7d, 0x21, 0xb6, 0x01, 0x25, 0x5c, 0x56,
};
constexpr std::array<u8, 32> MainInitializerSha256{
    0x4b, 0x98, 0x98, 0xda, 0x71, 0x9d, 0xc2, 0xdc, 0xa5, 0xdc, 0x45, 0xfd, 0x71, 0xde, 0xc5, 0xf8,
    0x0b, 0xdb, 0x98, 0x86, 0xa5, 0x80, 0xfe, 0x30, 0x38, 0xaf, 0x59, 0xef, 0xe6, 0x37, 0xd5, 0x5e,
};
// The passes, by AMD's module, that run in 64-wide subgroups where RADV runs them faster.
constexpr std::array<std::pair<std::size_t, const std::array<u8, 32>*>, 5> WideSubgroupPasses{{
    {0, &MainPass0Sha256},
    {2, &MainPass2Sha256},
    {5, &MainPass5Sha256},
    {7, &MainPass7Sha256},
    {9, &MainPass9Sha256},
}};
// DLSS's convolutional model, preset E, in every mode; NGX's default picks the transformer model.
constexpr GrrFsr3::DlssPreset DlssModel = GrrFsr3::DlssPreset::E;

// An FSR 4 dispatch the GPU may still run, with the renderer's frame that recorded it.
struct Fsr4Frame {
    u64 id;
    u64 frame;
};

const Device* g_device = nullptr;
Memory* g_memory = nullptr;
// The running upscaler: the chosen one, or Off when it cannot run.
Settings::Upscaler g_upscaler = Settings::Upscaler::Off;
Settings::UpscaleQuality g_quality = Settings::UpscaleQuality::Quality;
vk::Extent2D g_render;
vk::Extent2D g_output;
Inputs g_inputs;
// The picture, and with sharpening the upscaler's output that it is made from.
Image g_picture;
Image g_upscaled;
s32 g_phase = 0;
s32 g_phase_count = 1;
Offset g_jitter;
View g_view;
bool g_reset = true;
u64 g_frame = 0;
u64 g_completed = 0;
// The number of the next dispatch to FSR 3.1 and FSR 4.
u64 g_dispatch = 0;
bool g_failed_logged = false;

FfxVkPortableUpscaleContext* g_fsr3 = nullptr;
// What the context was made with, which each dispatch is checked against.
FfxVkPortableUpscaleCreateInfo g_fsr3_create{};

// What the device was made with, which lives as long as the process: its create info points at it.
std::vector<const char*> g_extensions;
vk::PhysicalDeviceSubgroupSizeControlFeatures g_subgroup_size{};
vk::PhysicalDeviceShaderIntegerDotProductFeatures g_dot_product{};
vk::PhysicalDeviceComputeShaderDerivativesFeaturesKHR g_derivatives{};
vk::PhysicalDeviceCooperativeVectorFeaturesNV g_cooperative_vector{};

GrrFsr3::Fsr4DeviceFeatures g_fsr4_features{};
GrrFsr4Context* g_fsr4 = nullptr;
std::deque<Fsr4Frame> g_fsr4_frames;

// DLSS: the commands NGX recorded when it made its feature, which run before its first evaluation.
// They wait for a frame: the splash has the queue while the targets are made.
vk::CommandPool g_start_pool;
vk::CommandBuffer g_start_commands;
bool g_start_pending = false;

const char* Name(Settings::Upscaler upscaler) {
    switch (upscaler) {
    case Settings::Upscaler::Fsr3:
        return "FSR 3.1";
    case Settings::Upscaler::Fsr4:
        return "FSR 4";
    case Settings::Upscaler::Dlss:
        return "DLSS";
    case Settings::Upscaler::Xess:
        return "XeSS";
    case Settings::Upscaler::Sgsr2:
        return "SGSR 2";
    case Settings::Upscaler::Fsr1:
        return "FSR 1";
    default:
        return "off";
    }
}

// The radical inverse of index in base: the Halton sequence the jitter follows.
float Halton(s32 index, s32 base) {
    float fraction = 1.0f;
    float result = 0.0f;
    for (s32 i = index; i > 0; i /= base) {
        fraction /= static_cast<float>(base);
        result += fraction * static_cast<float>(i % base);
    }
    return result;
}

// The jitter sequence's length: 8 times the square of the output over render width, as FSR 3.1
// and the FSR 4 provider compute it, and at least 16 for DLSS.
s32 PhaseCount(vk::Extent2D render, vk::Extent2D output) {
    const float scale = static_cast<float>(output.width) / static_cast<float>(render.width);
    const s32 count = std::clamp(static_cast<s32>(std::ceil(8.0f * scale * scale)), 1, 256);
    return g_upscaler == Settings::Upscaler::Dlss ? std::max(count, 16) : count;
}

u32 Fsr4Preset(Settings::UpscaleQuality quality) {
    switch (quality) {
    case Settings::UpscaleQuality::Native:
        return GRR_FSR4_PRESET_NATIVE;
    case Settings::UpscaleQuality::Balanced:
        return GRR_FSR4_PRESET_BALANCED;
    case Settings::UpscaleQuality::Performance:
        return GRR_FSR4_PRESET_PERFORMANCE;
    case Settings::UpscaleQuality::UltraPerformance:
        return GRR_FSR4_PRESET_ULTRA_PERFORMANCE;
    default:
        return GRR_FSR4_PRESET_QUALITY;
    }
}

GrrFsr3::DlssMode DlssModeOf(Settings::UpscaleQuality quality) {
    switch (quality) {
    case Settings::UpscaleQuality::Native:
        return GrrFsr3::DlssMode::Dlaa;
    case Settings::UpscaleQuality::Balanced:
        return GrrFsr3::DlssMode::Balanced;
    case Settings::UpscaleQuality::Performance:
        return GrrFsr3::DlssMode::Performance;
    case Settings::UpscaleQuality::UltraPerformance:
        return GrrFsr3::DlssMode::UltraPerformance;
    default:
        return GrrFsr3::DlssMode::Quality;
    }
}

// The XeSS setting that renders at the quality's ratio.
GrrFsr3::XessQuality XessQualityOf(Settings::UpscaleQuality quality) {
    switch (quality) {
    case Settings::UpscaleQuality::Native:
        return GrrFsr3::XessQuality::Aa;
    case Settings::UpscaleQuality::Balanced:
        return GrrFsr3::XessQuality::Quality;
    case Settings::UpscaleQuality::Performance:
        return GrrFsr3::XessQuality::Balanced;
    case Settings::UpscaleQuality::UltraPerformance:
        return GrrFsr3::XessQuality::UltraPerformance;
    default:
        return GrrFsr3::XessQuality::UltraQuality;
    }
}

// With the GPU idle: frees the running upscaler's context and the images.
void FreeContexts() {
    if (g_fsr3 != nullptr) {
        ffxVkPortableUpscaleContextDestroy(g_fsr3);
        g_fsr3 = nullptr;
    }
    if (g_fsr4 != nullptr) {
        GrrFsr4Destroy(g_fsr4);
        g_fsr4 = nullptr;
        g_fsr4_frames.clear();
    }
    GrrFsr3::DlssFree();
    // Commands never run that name the freed feature's images.
    g_start_pending = false;
    UpscalePasses::Free();
    g_memory->Destroy(g_picture);
    g_memory->Destroy(g_upscaled);
}

// The scene draws at the picture's size from now on.
void TurnOff(std::string_view why) {
    LOG_ERROR(Render_Vulkan, "GRRport: the upscaler is off: {}", why);
    FreeContexts();
    g_upscaler = Settings::Upscaler::Off;
    g_jitter = {};
}

void LogFailureOnce(std::string_view what) {
    if (!g_failed_logged) {
        g_failed_logged = true;
        LOG_ERROR(Render_Vulkan, "GRRport: upscaler: {}", what);
    }
}

bool CreateFsr3(vk::Extent2D render, vk::Extent2D output) {
    const FfxVkPortableDeviceInfo device_info{
        .structSize = sizeof(FfxVkPortableDeviceInfo),
        .instance = static_cast<VkInstance>(g_device->instance),
        .physicalDevice = static_cast<VkPhysicalDevice>(g_device->gpu),
        .device = static_cast<VkDevice>(g_device->device),
        .getDeviceProcAddr = GrrFsr3::DeviceProcAddr(),
        .queue = static_cast<VkQueue>(g_device->queue),
        .queueFamilyIndex = g_device->queue_family,
        .shaderStorageImageWriteWithoutFormatEnabled = VK_TRUE,
    };
    g_fsr3_create = {
        .structSize = sizeof(FfxVkPortableUpscaleCreateInfo),
        .maxRenderSize = {render.width, render.height},
        .maxOutputSize = {output.width, output.height},
    };
    const FfxVkPortableResult result =
        ffxVkPortableUpscaleContextCreate(&device_info, &g_fsr3_create, &g_fsr3);
    if (result != FFX_VK_PORTABLE_OK) {
        g_fsr3 = nullptr;
        TurnOff(fmt::format("the FSR 3.1 context was not made ({})", static_cast<s32>(result)));
        return false;
    }
    return true;
}

bool HasSha256(const void* data, std::size_t size, const std::array<u8, 32>& expected) {
    std::array<u8, EVP_MAX_MD_SIZE> digest{};
    return EVP_Digest(data, size, digest.data(), nullptr, EVP_sha256(), nullptr) == 1 &&
           std::equal(expected.begin(), expected.end(), digest.begin());
}

// Row-major copies of the weights that the cooperative vector modules read after AMD's model data,
// per output channel the 16 input channel bytes of each tap in turn: pass 2's 3x3 and stride-2
// weights, then the 3x3 weights of passes 5 and 7.
std::vector<u8> VectorMatrices(const std::vector<u8>& model) {
    std::vector<u8> matrices;
    const auto add = [&](std::size_t base, u32 outputs, u32 taps, std::size_t tap_bytes) {
        for (u32 output = 0; output < outputs; ++output) {
            for (u32 tap = 0; tap < taps; ++tap) {
                const auto row = model.begin() + base + tap_bytes * tap + 16 * output;
                matrices.insert(matrices.end(), row, row + 16);
            }
        }
    };
    add(1152, 16, 9, 256);
    add(4864, 32, 4, 512);
    add(7040, 16, 9, 256);
    add(13952, 16, 9, 256);
    return matrices;
}

// The weights that the float modules read after AMD's model data, a region per pass in the order
// 5, 7, 2, 9. Each layer's weights and biases are divided by the power of two its results keep,
// and its biases take back the 128 the modules add to the bytes they read from the scratch buffer.
std::vector<float> FloatWeights(const std::vector<u8>& model) {
    std::vector<float> floats;
    const auto weight = [&model](std::size_t offset) {
        return static_cast<double>(static_cast<s8>(model[offset]));
    };
    const auto bias = [&model](std::size_t offset) {
        s32 value;
        std::memcpy(&value, model.data() + offset, sizeof(value));
        return static_cast<double>(value);
    };
    const auto add = [&floats](double value) { floats.push_back(static_cast<float>(value)); };
    // Channels 0-15 are a tensor's first plane and 16-31 its second.
    const auto planes = [](double first, double second) {
        return [=](u32 channel) { return channel < 16 ? first : second; };
    };
    // A 3x3 layer, 16 to 16 channels, [tap][output][input] at base + 256 tap + 16 output + input.
    const auto three_by_three = [&](std::size_t base, std::size_t biases, double divisor) {
        for (u32 tap = 0; tap < 9; ++tap) {
            for (u32 output = 0; output < 16; ++output) {
                for (u32 input = 0; input < 16; ++input) {
                    add(weight(base + 256 * tap + 16 * output + input) / divisor);
                }
            }
        }
        for (u32 output = 0; output < 16; ++output) {
            double sum = 0.0;
            for (u32 tap = 0; tap < 9; ++tap) {
                for (u32 input = 0; input < 16; ++input) {
                    sum += weight(base + 256 * tap + 16 * output + input);
                }
            }
            add((bias(biases + 4 * output) - 128.0 * sum) / divisor);
        }
    };
    // A 1x1 layer, [output][input] at base + inputs * output + input. The inputs from scratch on
    // come from the scratch buffer, and residual(output) is what the input added to the output's
    // results gains from the modules' offset.
    const auto one_by_one = [&](std::size_t base, u32 outputs, u32 inputs, std::size_t biases,
                                u32 scratch, const auto& divisor, const auto& residual) {
        for (u32 output = 0; output < outputs; ++output) {
            for (u32 input = 0; input < inputs; ++input) {
                add(weight(base + inputs * output + input) / divisor(output));
            }
        }
        for (u32 output = 0; output < outputs; ++output) {
            double sum = 0.0;
            for (u32 input = scratch; input < inputs; ++input) {
                sum += weight(base + inputs * output + input);
            }
            add((bias(biases + 4 * output) - 128.0 * sum) / divisor(output) - residual(output));
        }
    };
    three_by_three(7040, 9344, 256.0);
    one_by_one(9472, 64, 32, 11520, 16, planes(256.0, 256.0), planes(0.0, 0.0));
    one_by_one(11776, 32, 64, 13824, 64, planes(64.0, 128.0), planes(64.0, 64.0));

    three_by_three(13952, 16256, 256.0);
    one_by_one(16384, 64, 32, 18432, 16, planes(128.0, 128.0), planes(0.0, 0.0));
    one_by_one(18688, 32, 64, 20736, 64, planes(64.0, 64.0), planes(128.0, 256.0));
    for (u32 index = 0; index < 64 * 32; ++index) {
        add(weight(20864 + index) / 256.0);
    }
    for (u32 output = 0; output < 16; ++output) {
        add(bias(22912 + 4 * output) / 256.0 - 128.0);
    }

    three_by_three(1152, 3456, 128.0);
    one_by_one(3584, 32, 16, 4096, 16, planes(512.0, 512.0), planes(0.0, 0.0));
    one_by_one(4224, 16, 32, 4736, 32, planes(64.0, 64.0), planes(64.0, 64.0));
    // The stride-2 layer, [output][block pixel][input] at 4864 + 512 pixel + 16 output + input.
    const auto stride_divisor = planes(64.0, 128.0);
    for (u32 output = 0; output < 32; ++output) {
        for (u32 index = 0; index < 64; ++index) {
            add(weight(4864 + 512 * (index / 16) + 16 * output + index % 16) /
                stride_divisor(output));
        }
    }
    for (u32 output = 0; output < 32; ++output) {
        add(bias(6912 + 4 * output) / stride_divisor(output));
    }

    three_by_three(23040, 25344, 256.0);
    one_by_one(25472, 32, 16, 25984, 16, planes(256.0, 256.0), planes(0.0, 0.0));
    one_by_one(26112, 16, 32, 26624, 32, planes(64.0, 64.0), planes(64.0, 64.0));
    for (u32 index = 0; index < 512; ++index) {
        add(weight(26752 + index) / 1024.0);
    }
    for (u32 index = 0; index < 8; ++index) {
        add(bias(27264 + 4 * index) / 1024.0);
    }
    return floats;
}

bool CreateFsr4(vk::Extent2D render, vk::Extent2D output) {
    const auto properties = g_device->gpu.getProperties2<
        vk::PhysicalDeviceProperties2, vk::PhysicalDeviceVulkan11Properties,
        vk::PhysicalDeviceShaderIntegerDotProductProperties, vk::PhysicalDeviceDriverProperties>(
        g_device->dispatch);
    const auto& vk11 = properties.get<vk::PhysicalDeviceVulkan11Properties>();
    const bool compute_subgroups =
        static_cast<bool>(vk11.subgroupSupportedStages & vk::ShaderStageFlagBits::eCompute);
    const GrrFsr3::Fsr4DeviceLimits limits{
        .features = g_fsr4_features,
        .subgroup_operations =
            compute_subgroups ? static_cast<u32>(vk11.subgroupSupportedOperations) : 0u,
        .max_storage_buffer_range = properties.get().properties.limits.maxStorageBufferRange,
        .max_allocation_size = vk11.maxMemoryAllocationSize,
    };
    const std::filesystem::path folder = GrrFsr3::Fsr4Dir();
    const GrrFsr3::Fsr4LoadResult loaded =
        GrrFsr3::LoadFsr4Assets(folder, Fsr4Preset(g_quality), output, limits);
    if (!loaded.assets) {
        TurnOff(fmt::format("FSR 4 has no usable files in {}: {}",
                            Common::FS::PathToUTF8String(folder), loaded.notice));
        return false;
    }
    const GrrFsr3::Fsr4Assets& assets = *loaded.assets;
    // Passes 2, 5 and 7 have the same results on cooperative vectors, which run on NVIDIA's
    // tensor cores.
    const bool vectors = g_cooperative_vector.cooperativeVector == VK_TRUE;
    const auto matches = [&assets](std::size_t pass, const std::array<u8, 32>& sha256) {
        const std::vector<u32>& words = assets.shaders[pass];
        return HasSha256(words.data(), words.size() * sizeof(u32), sha256);
    };
    const bool main_weights =
        HasSha256(assets.initializer.data(), assets.initializer.size(), MainInitializerSha256);
    const bool vector_pass2 = vectors && main_weights && matches(2, MainPass2Sha256);
    const bool vector_pass5 = vectors && main_weights && matches(5, MainPass5Sha256);
    const bool vector_pass7 = vectors && matches(7, MainPass7Sha256);
    // Passes 2, 5, 7 and 9 also have the same results from float multiply-adds of weights made
    // from this initializer, which GPUs without 8-bit dot product instructions run faster.
    const auto& dot_products =
        properties.get<vk::PhysicalDeviceShaderIntegerDotProductProperties>();
    const bool signed_products =
        dot_products.integerDotProduct4x8BitPackedSignedAccelerated == VK_TRUE;
    const bool float_products = !vectors && main_weights && !signed_products;
    const bool float_pass2 = float_products && matches(2, MainPass2Sha256);
    const bool float_pass5 = float_products && matches(5, MainPass5Sha256);
    const bool float_pass7 = float_products && matches(7, MainPass7Sha256);
    const bool float_pass9 = float_products && matches(9, MainPass9Sha256);
    const bool radv =
        properties.get<vk::PhysicalDeviceDriverProperties>().driverID == vk::DriverId::eMesaRadv;
    // Pass 0 has the same results with its weights read as 16-bit floats, which RADV runs faster on
    // the GPUs that do not take the float passes.
    const bool half_pass0 = radv && signed_products && matches(0, MainPass0Sha256);
    // RDNA3 and later, the GPUs RADV reports mixed-sign 8-bit dot products on, run the passes in
    // WideSubgroupPasses faster in 64-wide subgroups.
    const bool wide_subgroups =
        radv && dot_products.integerDotProduct4x8BitPackedMixedSignednessAccelerated == VK_TRUE;
    // Pass 9 has the same results with the log of each input colour texel taken once for the four
    // pixels a thread makes, which RADV runs faster than AMD's module in 32-wide subgroups.
    const bool shared_pass9 =
        radv && signed_products && main_weights && matches(9, MainPass9Sha256) && !wide_subgroups;
    std::vector<u8> initializer = assets.initializer;
    if (vector_pass2 || vector_pass5 || vector_pass7) {
        const std::vector<u8> matrices = VectorMatrices(assets.initializer);
        initializer.insert(initializer.end(), matrices.begin(), matrices.end());
    }
    if (float_pass2 || float_pass5 || float_pass7 || float_pass9) {
        const std::vector<float> floats = FloatWeights(assets.initializer);
        const auto* bytes = reinterpret_cast<const u8*>(floats.data());
        initializer.insert(initializer.end(), bytes, bytes + floats.size() * sizeof(float));
    }
    GrrFsr4CreateInfo info{
        .device = static_cast<VkDevice>(g_device->device),
        .physical_device = static_cast<VkPhysicalDevice>(g_device->gpu),
        .initializer = initializer.data(),
        .initializer_size = initializer.size(),
        .max_render_width = render.width,
        .max_render_height = render.height,
        .max_output_width = output.width,
        .max_output_height = output.height,
    };
    for (std::size_t pass = 0; pass < GrrFsr3::Fsr4ShaderCount; ++pass) {
        info.shaders[pass] = GrrFsr4Shader{
            .words = assets.shaders[pass].data(),
            .size_bytes = assets.shaders[pass].size() * sizeof(u32),
            .entry_point = assets.entry_points[pass].c_str(),
        };
    }
    std::string replaced_passes;
    const auto replace = [&](std::size_t pass, const u32* words, std::size_t size_bytes) {
        info.shaders[pass] =
            GrrFsr4Shader{.words = words, .size_bytes = size_bytes, .entry_point = "main"};
        replaced_passes += fmt::format(" {}", pass);
    };
    if (half_pass0) {
        replace(0, FSR4_MAIN_1080_PASS0_COMP, sizeof(FSR4_MAIN_1080_PASS0_COMP));
    }
    if (vector_pass2) {
        replace(2, FSR4_MAIN_1080_PASS2_COMP, sizeof(FSR4_MAIN_1080_PASS2_COMP));
    }
    if (vector_pass5) {
        replace(5, FSR4_MAIN_1080_PASS5_COMP, sizeof(FSR4_MAIN_1080_PASS5_COMP));
    }
    if (vector_pass7) {
        replace(7, FSR4_MAIN_1080_PASS7_COMP, sizeof(FSR4_MAIN_1080_PASS7_COMP));
    }
    if (float_pass2) {
        replace(2, FSR4_MAIN_1080_PASS2_FMA_COMP, sizeof(FSR4_MAIN_1080_PASS2_FMA_COMP));
    }
    if (float_pass5) {
        replace(5, FSR4_MAIN_1080_PASS5_FMA_COMP, sizeof(FSR4_MAIN_1080_PASS5_FMA_COMP));
    }
    if (float_pass7) {
        replace(7, FSR4_MAIN_1080_PASS7_FMA_COMP, sizeof(FSR4_MAIN_1080_PASS7_FMA_COMP));
    }
    if (float_pass9) {
        replace(9, FSR4_MAIN_1080_PASS9_FMA_COMP, sizeof(FSR4_MAIN_1080_PASS9_FMA_COMP));
    }
    if (shared_pass9) {
        replace(9, FSR4_MAIN_1080_PASS9_COMP, sizeof(FSR4_MAIN_1080_PASS9_COMP));
    }
    if (!replaced_passes.empty()) {
        LOG_INFO(Render_Vulkan, "GRRport: upscaler: FSR 4 passes{} run on {}", replaced_passes,
                 vectors          ? "cooperative vectors"
                 : float_products ? "float multiply-adds"
                                  : "GRRport's modules");
    }
    // These passes have the same results in 64-wide subgroups.
    if (wide_subgroups) {
        std::string wide_passes;
        for (const auto& [pass, sha256] : WideSubgroupPasses) {
            if (matches(pass, *sha256)) {
                info.shaders[pass].subgroup_size = 64;
                wide_passes += fmt::format(" {}", pass);
            }
        }
        if (!wide_passes.empty()) {
            LOG_INFO(Render_Vulkan, "GRRport: upscaler: FSR 4 passes{} run in 64-wide subgroups",
                     wide_passes);
        }
    }
    const GrrFsr4Status status = GrrFsr4Create(&info, &g_fsr4);
    if (status.stage != GRR_FSR4_STAGE_NONE) {
        g_fsr4 = nullptr;
        TurnOff(fmt::format("the FSR 4 context was not made (stage {}, Vulkan {}, provider {})",
                            status.stage, status.vk_result, status.api_result));
        return false;
    }
    LOG_INFO(Render_Vulkan, "GRRport: upscaler: FSR 4 files: {}", loaded.summary);
    return true;
}

bool CreateDlss(vk::Extent2D render, vk::Extent2D output) {
    const GrrFsr3::DlssMode mode = DlssModeOf(g_quality);
    std::string notice;
    const std::optional<GrrFsr3::DlssRange> range =
        GrrFsr3::DlssOptimalRange(mode, DlssModel, output, notice);
    if (!range) {
        TurnOff(notice);
        return false;
    }
    if (render.width < range->min.width || render.height < range->min.height ||
        render.width > range->max.width || render.height > range->max.height) {
        TurnOff(fmt::format("DLSS {} takes {}x{} to {}x{} for {}x{}, not {}x{}",
                            GrrFsr3::DlssModeName(mode), range->min.width, range->min.height,
                            range->max.width, range->max.height, output.width, output.height,
                            render.width, render.height));
        return false;
    }
    GrrFsr3::DlssSetOptions(mode, DlssModel);
    const auto& dl = g_device->dispatch;
    if (g_device->device.resetCommandPool(g_start_pool, {}, dl) != vk::Result::eSuccess ||
        g_start_commands.begin({.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit}, dl) !=
            vk::Result::eSuccess) {
        TurnOff("DLSS has no command buffer for its start-up commands");
        return false;
    }
    const std::string failed = GrrFsr3::DlssCreate(g_start_commands, render, output);
    // Everything after them on the queue sees what NGX's start-up commands wrote.
    constexpr auto All = vk::PipelineStageFlagBits::eAllCommands;
    const vk::MemoryBarrier written{
        .srcAccessMask = vk::AccessFlagBits::eMemoryWrite,
        .dstAccessMask = vk::AccessFlagBits::eMemoryRead | vk::AccessFlagBits::eMemoryWrite,
    };
    g_start_commands.pipelineBarrier(All, All, {}, written, {}, {}, dl);
    if (g_start_commands.end(dl) != vk::Result::eSuccess || !failed.empty()) {
        TurnOff(failed.empty() ? "DLSS's start-up commands were not recorded" : failed);
        return false;
    }
    g_start_pending = true;
    return true;
}

bool CreateXess(vk::Extent2D render, vk::Extent2D output) {
    if (const std::string rejected = GrrFsr3::XessInit(XessQualityOf(g_quality), render, output,
                                                       0.5f * static_cast<float>(render.width),
                                                       -0.5f * static_cast<float>(render.height));
        !rejected.empty()) {
        TurnOff(rejected);
        return false;
    }
    return true;
}

// The commands DLSS's feature records when NGX makes it.
bool CreateStartCommands() {
    const auto& dl = g_device->dispatch;
    g_start_pool = g_device->device
                       .createCommandPool({.flags = vk::CommandPoolCreateFlagBits::eTransient,
                                           .queueFamilyIndex = g_device->queue_family},
                                          nullptr, dl)
                       .value;
    if (!g_start_pool) {
        return false;
    }
    const auto [result, buffers] =
        g_device->device.allocateCommandBuffers({.commandPool = g_start_pool,
                                                 .level = vk::CommandBufferLevel::ePrimary,
                                                 .commandBufferCount = 1},
                                                dl);
    if (result != vk::Result::eSuccess) {
        return false;
    }
    g_start_commands = buffers[0];
    return true;
}

// An image as the FidelityFX portable interface takes it: one mip level, one layer.
FfxVkPortableImage PortableImage(vk::Image image, vk::Format format, vk::Extent2D extent,
                                 vk::ImageUsageFlags usage, vk::ImageAspectFlags aspect,
                                 FfxVkPortableResourceState state) {
    return {
        .structSize = sizeof(FfxVkPortableImage),
        .image = static_cast<VkImage>(image),
        .format = static_cast<VkFormat>(format),
        .extent = {extent.width, extent.height},
        .mipCount = 1,
        .arrayLayers = 1,
        .usage = static_cast<VkImageUsageFlags>(usage),
        .aspect = static_cast<VkImageAspectFlags>(aspect),
        .state = state,
    };
}

void RecordFsr3(vk::CommandBuffer cmd, const Image& target) {
    constexpr auto Sampled = vk::ImageUsageFlagBits::eSampled;
    constexpr auto Colour = vk::ImageAspectFlagBits::eColor;
    const FfxVkPortableUpscaleDispatchInfo info{
        .structSize = sizeof(FfxVkPortableUpscaleDispatchInfo),
        .commandBuffer = static_cast<VkCommandBuffer>(cmd),
        // Read through a view of its own format, which decodes it to linear light.
        .color = PortableImage(g_inputs.colour, ColourFormat, g_render, Sampled, Colour,
                               FFX_VK_PORTABLE_RESOURCE_STATE_COMPUTE_READ),
        .depth = PortableImage(g_inputs.depth, DepthFormat, g_render, Sampled,
                               vk::ImageAspectFlagBits::eDepth,
                               FFX_VK_PORTABLE_RESOURCE_STATE_COMPUTE_READ),
        .motionVectors = PortableImage(g_inputs.motion, MotionFormat, g_render, Sampled, Colour,
                                       FFX_VK_PORTABLE_RESOURCE_STATE_GENERIC_READ),
        // Absent images still carry their size.
        .exposure = {.structSize = sizeof(FfxVkPortableImage)},
        .reactiveMask = {.structSize = sizeof(FfxVkPortableImage)},
        .transparencyAndCompositionMask = {.structSize = sizeof(FfxVkPortableImage)},
        .output = PortableImage(target.image, OutputFormat, g_output,
                                vk::ImageUsageFlagBits::eStorage | Sampled, Colour,
                                FFX_VK_PORTABLE_RESOURCE_STATE_UNORDERED_ACCESS),
        .jitterOffset = {g_jitter.x, g_jitter.y},
        // The motion is in clip space: half the size in pixels per unit, y up.
        .motionVectorScale = {0.5f * static_cast<float>(g_render.width),
                              -0.5f * static_cast<float>(g_render.height)},
        .renderSize = {g_render.width, g_render.height},
        .outputSize = {g_output.width, g_output.height},
        .frameTimeMilliseconds = std::clamp(g_view.frame_ms, MinFrameMs, MaxFrameMs),
        .preExposure = 1.0f,
        .cameraNear = g_view.near_plane,
        .cameraFar = g_view.far_plane,
        .cameraVerticalFovRadians = g_view.fov,
        .viewSpaceToMeters = 1.0f,
        .reset = g_reset ? VK_TRUE : VK_FALSE,
        .frameId = g_dispatch++,
    };
    if (const u64 issues = ffxVkPortableValidateUpscaleDispatchInfo(&g_fsr3_create, &info);
        issues != FFX_VK_PORTABLE_VALIDATION_NONE) {
        LogFailureOnce(fmt::format("FSR 3.1 rejects the frame ({:#x})", issues));
    } else if (const FfxVkPortableResult result =
                   ffxVkPortableUpscaleContextRecordDispatch(g_fsr3, &info);
               result != FFX_VK_PORTABLE_OK) {
        LogFailureOnce(fmt::format("FSR 3.1 dispatch failed ({})", static_cast<s32>(result)));
    }
}

void RecordFsr4(vk::CommandBuffer cmd, const Image& target) {
    // The dispatches of frames the GPU has finished go back to the provider.
    std::optional<u64> finished;
    while (!g_fsr4_frames.empty() && g_fsr4_frames.front().frame <= g_completed) {
        finished = g_fsr4_frames.front().id;
        g_fsr4_frames.pop_front();
    }
    if (finished) {
        if (const s32 result = GrrFsr4Retire(g_fsr4, *finished); result != VK_SUCCESS) {
            LogFailureOnce(fmt::format("FSR 4 cannot release frame {} ({})", *finished, result));
        }
    }
    const auto image = [](vk::Image source, vk::ImageView view, vk::Extent2D extent,
                          vk::ImageLayout layout) {
        return GrrFsr4Image{
            .image = static_cast<VkImage>(source),
            .view = static_cast<VkImageView>(view),
            .width = extent.width,
            .height = extent.height,
            .layout = static_cast<VkImageLayout>(layout),
        };
    };
    constexpr auto Read = vk::ImageLayout::eShaderReadOnlyOptimal;
    constexpr auto General = vk::ImageLayout::eGeneral;
    const GrrFsr4DispatchInfo info{
        .command_buffer = static_cast<VkCommandBuffer>(cmd),
        .frame_id = g_dispatch,
        .color = image(g_inputs.colour, g_inputs.colour_view, g_render, Read),
        .depth = image(g_inputs.depth, g_inputs.depth_view, g_render, Read),
        .motion_vectors = image(g_inputs.motion, g_inputs.motion_view, g_render, General),
        .output = image(target.image, target.view, g_output, General),
        .jitter_x = g_jitter.x,
        .jitter_y = g_jitter.y,
        .motion_vector_scale_x = 0.5f * static_cast<float>(g_render.width),
        .motion_vector_scale_y = -0.5f * static_cast<float>(g_render.height),
        .render_width = g_render.width,
        .render_height = g_render.height,
        .output_width = g_output.width,
        .output_height = g_output.height,
        .reset = g_reset ? 1u : 0u,
    };
    const GrrFsr4Status status = GrrFsr4Dispatch(g_fsr4, &info);
    if (status.stage != GRR_FSR4_STAGE_NONE) {
        LogFailureOnce(fmt::format("FSR 4 rejected the dispatch (stage {}, Vulkan {}, provider {})",
                                   status.stage, status.vk_result, status.api_result));
        return;
    }
    g_fsr4_frames.push_back({.id = g_dispatch++, .frame = g_frame});
}

// The copies of the scene and the target, as DLSS and XeSS take them.
GrrFsr3::Fsr4Images CopiedImages(const Image& target) {
    const auto image = [](const Image& source) {
        return GrrFsr3::Fsr4Image{.image = source.image, .view = source.view};
    };
    const UpscalePasses::Copies& copies = UpscalePasses::SceneCopies();
    return {
        .color = image(copies.colour),
        .motion_vectors = image(copies.motion),
        .depth = image(copies.depth),
        .output = image(target),
    };
}

void RecordDlss(vk::CommandBuffer cmd, const Image& target) {
    const GrrFsr3::DlssEvaluateInfo info{
        .images = CopiedImages(target),
        .render_size = g_render,
        .output_size = g_output,
        .jitter_x = g_jitter.x,
        .jitter_y = g_jitter.y,
        // NGX takes the motion in render pixels: half the width or height per clip-space unit.
        .motion_vector_scale_x = 0.5f * static_cast<float>(g_render.width),
        .motion_vector_scale_y = -0.5f * static_cast<float>(g_render.height),
        .reset = g_reset,
    };
    if (const std::string failed = GrrFsr3::DlssEvaluate(cmd, info); !failed.empty()) {
        LogFailureOnce(failed);
    }
}

void RecordXess(vk::CommandBuffer cmd, const Image& target) {
    const GrrFsr3::XessExecuteInfo info{
        .images = CopiedImages(target),
        .render_size = g_render,
        .output_size = g_output,
        .jitter_x = g_jitter.x,
        .jitter_y = g_jitter.y,
        .reset = g_reset,
    };
    if (const std::string failed = GrrFsr3::XessExecute(cmd, info); !failed.empty()) {
        LogFailureOnce(failed);
    }
}

// Why the device does not run upscaler, or an empty string.
std::string Missing(Settings::Upscaler upscaler) {
    const Device& device = *g_device;
    switch (upscaler) {
    case Settings::Upscaler::Fsr3: {
        FfxVkPortableDeviceCapabilities caps{.structSize = sizeof(caps)};
        const vk::PhysicalDeviceFeatures features = device.gpu.getFeatures(device.dispatch);
        if (ffxVkPortableQueryDeviceCapabilities(static_cast<VkPhysicalDevice>(device.gpu),
                                                 &caps) != FFX_VK_PORTABLE_OK ||
            caps.fsr3ComputePrerequisites != VK_TRUE ||
            features.shaderStorageImageWriteWithoutFormat == VK_FALSE ||
            features.shaderStorageImageExtendedFormats == VK_FALSE) {
            return "the GPU cannot run FSR 3.1";
        }
        return {};
    }
    case Settings::Upscaler::Fsr4:
        if (!g_fsr4_features.shader_integer_dot_product ||
            !g_fsr4_features.storage_image_extended_formats ||
            !g_fsr4_features.subgroup_size_control) {
            return "the GPU lacks integer dot products, extended storage formats or subgroup size "
                   "control for FSR 4";
        }
        return {};
    case Settings::Upscaler::Dlss:
        if (!GrrFsr3::DlssRunning()) {
            return GrrFsr3::DlssBootNotice();
        }
        return CreateStartCommands() ? "" : "DLSS has no command buffer for its start-up commands";
    case Settings::Upscaler::Xess:
        return GrrFsr3::XessCreate(device.instance, device.gpu, device.device,
                                   device.pipeline_cache);
    default:
        return {};
    }
}

// Whether Settings hold an upscaler or a frame generation that needs more of the device than the
// renderer does.
bool NeedsFeatures(const Settings::Graphics& graphics) {
    return graphics.frame_generation != Settings::FrameGeneration::Off ||
           graphics.upscaler == Settings::Upscaler::Fsr3 ||
           graphics.upscaler == Settings::Upscaler::Fsr4 ||
           graphics.upscaler == Settings::Upscaler::Dlss ||
           graphics.upscaler == Settings::Upscaler::Xess;
}

template <typename Features>
void Chain(vk::PhysicalDeviceFeatures2& features, Features& added) {
    added.pNext = features.pNext;
    features.pNext = &added;
}

} // namespace

void ExtendInstance(std::vector<const char*>& extensions, u32 api_version,
                    const vk::detail::DispatchLoaderDynamic& dispatch) {
    GrrFsr3::ExtendInstance(extensions, dispatch);
    if (Settings::Get().graphics.upscaler == Settings::Upscaler::Xess) {
        GrrFsr3::ExtendInstanceForXess(extensions, api_version);
    }
}

void ExtendDevice(vk::Instance instance, vk::PhysicalDevice gpu,
                  const vk::detail::DispatchLoaderDynamic& dispatch, vk::DeviceCreateInfo& info,
                  vk::PhysicalDeviceFeatures2& features,
                  vk::PhysicalDeviceVulkan11Features& features11,
                  vk::PhysicalDeviceVulkan12Features& features12) {
    const Settings::Graphics graphics = Settings::Get().graphics;
    if (!NeedsFeatures(graphics)) {
        return;
    }
    const bool fsr4 = graphics.upscaler == Settings::Upscaler::Fsr4;
    const bool generation = graphics.frame_generation != Settings::FrameGeneration::Off;
    const auto offered = gpu.enumerateDeviceExtensionProperties(nullptr, dispatch);
    g_extensions.assign(info.ppEnabledExtensionNames,
                        info.ppEnabledExtensionNames + info.enabledExtensionCount);
    const auto offers = [&offered](const char* name) {
        return std::ranges::any_of(offered.value, [name](const vk::ExtensionProperties& extension) {
            return std::string_view{extension.extensionName.data()} == name;
        });
    };
    // Lists an extension if the GPU offers it.
    const auto enable = [&offers](const char* name) {
        const bool found = offers(name);
        if (found) {
            g_extensions.push_back(name);
        }
        return found;
    };
    const auto supported =
        gpu.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceVulkan11Features,
                         vk::PhysicalDeviceVulkan12Features,
                         vk::PhysicalDeviceSubgroupSizeControlFeatures,
                         vk::PhysicalDeviceShaderIntegerDotProductFeatures,
                         vk::PhysicalDeviceComputeShaderDerivativesFeaturesKHR,
                         vk::PhysicalDeviceCooperativeVectorFeaturesNV>(dispatch);
    const vk::PhysicalDeviceFeatures& has = supported.get().features;
    vk::PhysicalDeviceFeatures& enabled = features.features;
    // The upscalers' shaders write storage images declared without a format, and in formats such as
    // the motion's.
    enabled.shaderStorageImageWriteWithoutFormat = has.shaderStorageImageWriteWithoutFormat;
    enabled.shaderStorageImageExtendedFormats = has.shaderStorageImageExtendedFormats;
    if (generation || fsr4) {
        enabled.shaderStorageImageReadWithoutFormat = has.shaderStorageImageReadWithoutFormat;
        // Every pass of FSR 4 runs in 32-wide subgroups, and the optical flow on GPUs that also
        // run narrower ones.
        const auto& subgroups = supported.get<vk::PhysicalDeviceSubgroupSizeControlFeatures>();
        if (subgroups.subgroupSizeControl == VK_TRUE &&
            enable(VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME)) {
            g_subgroup_size.subgroupSizeControl = VK_TRUE;
            Chain(features, g_subgroup_size);
        }
    }
    // FSR 3.1.6's frame generation and FSR 4 Lite take derivatives in compute shaders.
    if (graphics.frame_generation == Settings::FrameGeneration::Fsr316 || fsr4) {
        const auto& derivatives =
            supported.get<vk::PhysicalDeviceComputeShaderDerivativesFeaturesKHR>();
        if (derivatives.computeDerivativeGroupLinear == VK_TRUE &&
            enable(VK_KHR_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME)) {
            g_derivatives.computeDerivativeGroupLinear = VK_TRUE;
            g_derivatives.computeDerivativeGroupQuads = derivatives.computeDerivativeGroupQuads;
            Chain(features, g_derivatives);
        }
    }
    if (fsr4) {
        // What the FSR 4 Lite shaders can declare, as far as the GPU has it.
        const auto& has11 = supported.get<vk::PhysicalDeviceVulkan11Features>();
        const auto& has12 = supported.get<vk::PhysicalDeviceVulkan12Features>();
        enabled.shaderImageGatherExtended = has.shaderImageGatherExtended;
        enabled.shaderInt16 = has.shaderInt16;
        enabled.shaderFloat64 = has.shaderFloat64;
        features11.storageBuffer16BitAccess = has11.storageBuffer16BitAccess;
        features11.uniformAndStorageBuffer16BitAccess = has11.uniformAndStorageBuffer16BitAccess;
        features12.shaderFloat16 = has12.shaderFloat16;
        features12.shaderInt8 = has12.shaderInt8;
        features12.storageBuffer8BitAccess = has12.storageBuffer8BitAccess;
        features12.uniformAndStorageBuffer8BitAccess = has12.uniformAndStorageBuffer8BitAccess;
        const auto& products = supported.get<vk::PhysicalDeviceShaderIntegerDotProductFeatures>();
        if (products.shaderIntegerDotProduct == VK_TRUE &&
            enable(VK_KHR_SHADER_INTEGER_DOT_PRODUCT_EXTENSION_NAME)) {
            g_dot_product.shaderIntegerDotProduct = VK_TRUE;
            Chain(features, g_dot_product);
        }
        // Cooperative vector modules use the Vulkan memory model, and products of signed bytes.
        // AMD's Windows driver reports the feature without the extension, and Vulkan's loader ends
        // the process at the query below when the driver does not have it.
        const auto& vectors = supported.get<vk::PhysicalDeviceCooperativeVectorFeaturesNV>();
        if (offers(VK_NV_COOPERATIVE_VECTOR_EXTENSION_NAME) &&
            vectors.cooperativeVector == VK_TRUE && has12.vulkanMemoryModel == VK_TRUE &&
            has12.vulkanMemoryModelDeviceScope == VK_TRUE) {
            const auto combinations = gpu.getCooperativeVectorPropertiesNV(dispatch);
            const bool bytes = std::ranges::any_of(
                combinations.value, [](const vk::CooperativeVectorPropertiesNV& types) {
                    return types.inputType == vk::ComponentTypeKHR::eUint32 &&
                           types.inputInterpretation == vk::ComponentTypeKHR::eSint8PackedNV &&
                           types.matrixInterpretation == vk::ComponentTypeKHR::eSint8 &&
                           types.biasInterpretation == vk::ComponentTypeKHR::eSint32 &&
                           types.resultType == vk::ComponentTypeKHR::eSint32;
                });
            if (bytes) {
                g_extensions.push_back(VK_NV_COOPERATIVE_VECTOR_EXTENSION_NAME);
                g_cooperative_vector.cooperativeVector = VK_TRUE;
                Chain(features, g_cooperative_vector);
                features12.vulkanMemoryModel = VK_TRUE;
                features12.vulkanMemoryModelDeviceScope = VK_TRUE;
            }
        }
        g_fsr4_features = GrrFsr3::Fsr4DeviceFeatures{
            .shader_float16 = features12.shaderFloat16 == VK_TRUE,
            .shader_float64 = enabled.shaderFloat64 == VK_TRUE,
            .shader_int8 = features12.shaderInt8 == VK_TRUE,
            .shader_int16 = enabled.shaderInt16 == VK_TRUE,
            .shader_int64 = enabled.shaderInt64 == VK_TRUE,
            .shader_integer_dot_product = g_dot_product.shaderIntegerDotProduct == VK_TRUE,
            .subgroup_size_control = g_subgroup_size.subgroupSizeControl == VK_TRUE,
            .storage_buffer_8bit = features12.storageBuffer8BitAccess == VK_TRUE,
            .uniform_storage_buffer_8bit = features12.uniformAndStorageBuffer8BitAccess == VK_TRUE,
            .storage_buffer_16bit = features11.storageBuffer16BitAccess == VK_TRUE,
            .uniform_storage_buffer_16bit =
                features11.uniformAndStorageBuffer16BitAccess == VK_TRUE,
            .image_gather_extended = enabled.shaderImageGatherExtended == VK_TRUE,
            .storage_image_extended_formats = enabled.shaderStorageImageExtendedFormats == VK_TRUE,
            .storage_image_read_without_format =
                enabled.shaderStorageImageReadWithoutFormat == VK_TRUE,
            .storage_image_write_without_format =
                enabled.shaderStorageImageWriteWithoutFormat == VK_TRUE,
            .compute_shader_derivatives = ComputeDerivatives(),
            .derivative_group_linear = ComputeDerivatives(),
            .derivative_group_quads = g_derivatives.computeDerivativeGroupQuads == VK_TRUE,
        };
    }
    info.enabledExtensionCount = static_cast<u32>(g_extensions.size());
    info.ppEnabledExtensionNames = g_extensions.data();
    if (graphics.upscaler == Settings::Upscaler::Dlss) {
        GrrFsr3::ExtendDeviceForDlss(instance, gpu, info, dispatch);
    } else if (graphics.upscaler == Settings::Upscaler::Xess) {
        GrrFsr3::ExtendDeviceForXess(instance, gpu, info);
    }
}

bool ComputeDerivatives() {
    return g_derivatives.computeDerivativeGroupLinear == VK_TRUE;
}

void OnDeviceCreated(const Device& device) {
    // The FidelityFX libraries call Vulkan through these; frame generation runs without an upscaler
    // too.
    if (NeedsFeatures(Settings::Get().graphics)) {
        GrrFsr3::SetDispatcher(device.dispatch);
        GrrFsr3::SetPipelineCache(static_cast<VkPipelineCache>(device.pipeline_cache));
    }
    if (Settings::Get().graphics.upscaler == Settings::Upscaler::Dlss) {
        GrrFsr3::OnDeviceCreated(device.instance, device.gpu, device.device, device.dispatch);
    }
}

void Start(const Device& device, Memory& memory) {
    g_device = &device;
    g_memory = &memory;
    const Settings::Graphics graphics = Settings::Get().graphics;
    if (graphics.upscaler == Settings::Upscaler::Off) {
        return;
    }
    std::string missing = Missing(graphics.upscaler);
    if (missing.empty() && !UpscalePasses::Create(device, memory, graphics.upscaler)) {
        missing = "its pipelines were not made";
    }
    if (!missing.empty()) {
        LOG_WARNING(Render_Vulkan, "GRRport: the upscaler {} is off: {}", Name(graphics.upscaler),
                    missing);
        return;
    }
    g_upscaler = graphics.upscaler;
    g_quality = graphics.upscale_quality;
}

bool Active() {
    return g_upscaler != Settings::Upscaler::Off;
}

bool Spatial() {
    return g_upscaler == Settings::Upscaler::Fsr1;
}

vk::Extent2D RenderExtent(vk::Extent2D output) {
    if (!Active()) {
        return output;
    }
    // Another quality is another size, which makes the targets and the upscaler's context again.
    g_quality = Settings::LiveGraphics().upscale_quality;
    const float ratio = Settings::UpscaleRatio(g_quality);
    // XeSS's smallest render size is rounded up.
    const bool round_up = g_upscaler == Settings::Upscaler::Xess;
    return {Settings::SceneSize(output.width, ratio, round_up),
            Settings::SceneSize(output.height, ratio, round_up)};
}

float LodBias() {
    // AMD's bias: that of the size ratio, and one level more for the samples of several frames.
    return Active() ? -std::log2(Settings::UpscaleRatio(g_quality)) - (Spatial() ? 0.0f : 1.0f)
                    : 0.0f;
}

void Resize(vk::Extent2D render, vk::Extent2D output, const Inputs& inputs) {
    if (!Active()) {
        return;
    }
    g_inputs = inputs;
    g_phase = 0;
    g_reset = true;
    g_failed_logged = false;
    // The FSR 4 provider keeps the views it has seen, 8 at most, so new inputs take a new context.
    const bool same = g_picture.image && render == g_render && output == g_output &&
                      g_upscaler != Settings::Upscaler::Fsr4;
    const auto start = Clock::now();
    if (!same) {
        FreeContexts();
        g_render = render;
        g_output = output;
        // The transfer usage is for DLSS, which clears the image it writes.
        constexpr auto Usage = vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled |
                               vk::ImageUsageFlagBits::eTransferDst;
        for (Image* image : {&g_picture, &g_upscaled}) {
            *image =
                g_memory->CreateImage(OutputFormat, output, Usage, vk::ImageAspectFlagBits::eColor);
        }
    }
    // The passes' own images and sets name the inputs, which are new even at the same size.
    if (!g_picture.image || !g_upscaled.image ||
        !UpscalePasses::Resize(render, output, inputs, g_picture.view, g_upscaled.view)) {
        TurnOff(fmt::format("no room for the images of {}", Name(g_upscaler)));
        return;
    }
    if (same) {
        return;
    }
    bool made = true;
    switch (g_upscaler) {
    case Settings::Upscaler::Fsr3:
        made = CreateFsr3(render, output);
        break;
    case Settings::Upscaler::Fsr4:
        made = CreateFsr4(render, output);
        break;
    case Settings::Upscaler::Dlss:
        made = CreateDlss(render, output);
        break;
    case Settings::Upscaler::Xess:
        made = CreateXess(render, output);
        break;
    default:
        break;
    }
    if (!made) {
        return;
    }
    g_phase_count = PhaseCount(render, output);
    LOG_INFO(Render_Vulkan, "GRRport: upscaler: {} {}x{} -> {}x{}, {} jitter phases, made in {} ms",
             Name(g_upscaler), render.width, render.height, output.width, output.height,
             g_phase_count,
             std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count());
}

void BeginFrame(u64 frame, u64 completed, const View& view) {
    g_frame = frame;
    g_completed = completed;
    g_view = view;
    g_reset = g_reset || view.cut;
    if (!Active() || Spatial()) {
        return;
    }
    g_phase = (g_phase + 1) % g_phase_count;
    g_jitter = {Halton(g_phase + 1, 2) - 0.5f, Halton(g_phase + 1, 3) - 0.5f};
    if (std::exchange(g_start_pending, false)) {
        const vk::SubmitInfo submit{.commandBufferCount = 1, .pCommandBuffers = &g_start_commands};
        if (g_device->queue.submit(submit, {}, g_device->dispatch) != vk::Result::eSuccess) {
            LogFailureOnce("DLSS's start-up commands did not run");
        }
    }
}

Offset Jitter() {
    return g_jitter;
}

float Sharpening() {
    return static_cast<float>(Settings::LiveGraphics().upscale_sharpening) / 100.0f;
}

void Record(vk::CommandBuffer cmd, float sharpening, bool leaves_last) {
    const bool sharpened = sharpening > 0.0f;
    // FSR 1's enlarging alone reads the finished scene as it is.
    if (!Active() || !g_picture.image || (leaves_last && !sharpened)) {
        return;
    }
    const auto& dl = g_device->dispatch;
    constexpr auto Compute = vk::PipelineStageFlagBits::eComputeShader;
    constexpr auto Tests = vk::PipelineStageFlagBits::eEarlyFragmentTests |
                           vk::PipelineStageFlagBits::eLateFragmentTests;
    constexpr auto Fragment = vk::PipelineStageFlagBits::eFragmentShader;
    constexpr auto Transfer = vk::PipelineStageFlagBits::eTransfer;
    constexpr auto Read = vk::AccessFlagBits::eShaderRead;
    constexpr auto Write = vk::AccessFlagBits::eShaderWrite;
    constexpr auto Cleared = vk::AccessFlagBits::eTransferWrite;
    const auto move = [](vk::Image image, vk::ImageAspectFlags aspect, vk::ImageLayout from,
                         vk::ImageLayout to, vk::AccessFlags written, vk::AccessFlags used) {
        return vk::ImageMemoryBarrier{
            .srcAccessMask = written,
            .dstAccessMask = used,
            .oldLayout = from,
            .newLayout = to,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = image,
            .subresourceRange = {aspect, 0, 1, 0, 1},
        };
    };
    constexpr auto Colour = vk::ImageAspectFlagBits::eColor;
    constexpr auto Depth = vk::ImageAspectFlagBits::eDepth;
    constexpr auto DepthRead = vk::ImageLayout::eDepthStencilReadOnlyOptimal;
    constexpr auto ShaderRead = vk::ImageLayout::eShaderReadOnlyOptimal;
    constexpr auto General = vk::ImageLayout::eGeneral;
    const Image& target = sharpened ? g_upscaled : g_picture;

    // The scene's passes come first, and the last frame's reads of the target, which DLSS may have
    // cleared and may clear again. The upscalers read the depth as a sampled image.
    const vk::MemoryBarrier scene{
        .srcAccessMask = vk::AccessFlagBits::eColorAttachmentWrite | Write,
        .dstAccessMask = Read,
    };
    const std::array before{
        move(target.image, Colour, vk::ImageLayout::eUndefined, General, Cleared, Write | Cleared),
        move(g_inputs.depth, Depth, DepthRead, ShaderRead,
             vk::AccessFlagBits::eDepthStencilAttachmentWrite, Read),
    };
    const u32 moved = Spatial() ? 1 : 2;
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eColorAttachmentOutput | Tests | Fragment |
                            Compute | Transfer,
                        Compute | Transfer, {}, 1, &scene, 0, nullptr, moved, before.data(), dl);
    switch (g_upscaler) {
    case Settings::Upscaler::Fsr3:
        RecordFsr3(cmd, target);
        break;
    case Settings::Upscaler::Fsr4:
        RecordFsr4(cmd, target);
        break;
    case Settings::Upscaler::Dlss:
        UpscalePasses::RecordCopies(cmd);
        RecordDlss(cmd, target);
        break;
    case Settings::Upscaler::Xess:
        UpscalePasses::RecordCopies(cmd);
        RecordXess(cmd, target);
        break;
    case Settings::Upscaler::Sgsr2:
        UpscalePasses::RecordSgsr2(cmd, g_jitter, g_view.fov, g_reset, sharpened);
        break;
    default:
        UpscalePasses::RecordEasu(cmd, sharpened);
        break;
    }
    g_reset = false;
    if (sharpened && !leaves_last) {
        const std::array ready{
            move(g_upscaled.image, Colour, General, General, Write, Read),
            move(g_picture.image, Colour, vk::ImageLayout::eUndefined, General, {}, Write),
        };
        cmd.pipelineBarrier(Compute | Fragment, Compute, {}, {}, {}, ready, dl);
        UpscalePasses::RecordSharpen(cmd, sharpening);
    }
    const std::array after{
        move(leaves_last ? target.image : g_picture.image, Colour, General, ShaderRead, Write,
             Read),
        move(g_inputs.depth, Depth, ShaderRead, DepthRead, {},
             vk::AccessFlagBits::eDepthStencilAttachmentRead | Read),
    };
    cmd.pipelineBarrier(Compute, Compute | Fragment | Tests, {}, 0, nullptr, 0, nullptr, moved,
                        after.data(), dl);
}

vk::Image OutputImage() {
    return g_picture.image;
}

vk::ImageView OutputView() {
    return g_picture.view;
}

vk::ImageView UnsharpenedView() {
    return g_upscaled.view;
}

} // namespace GrrPort::Grr::Upscaler
