// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <exception>
#include <filesystem>
#include <mutex>
#include <span>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>
#include <fmt/format.h>

#include "common/io_file.h"
#include "common/logging/log.h"
#include "common/path_util.h"
#include "common/thread.h"
#include "video_core/grrport/pipelines.h"

namespace GrrPort::Pipelines {

namespace {

constexpr u32 MaxThreads = 16;
constexpr std::chrono::milliseconds TickPeriod{50};

std::filesystem::path g_path;
// Bytes in the file as last read or written. The driver's cache data grows with each pipeline it
// adds, so the same size means the file holds them all.
size_t g_file_size = 0;

std::mutex g_mutex;
std::condition_variable g_wake;
std::condition_variable g_done;
std::deque<std::function<void()>> g_builds;
std::vector<std::thread> g_threads;
u32 g_all = 0;
u32 g_made = 0;
bool g_closed = false;
std::exception_ptr g_error;

class Sum {
public:
    void Add(const void* bytes, size_t size) {
        for (const u8 byte : std::span{static_cast<const u8*>(bytes), size}) {
            hash = (hash ^ byte) * 0x100000001b3;
        }
    }
    // The features from the first to the last, which a struct holds next to each other.
    void AddFeatures(const vk::Bool32& first, const vk::Bool32& last) {
        Add(&first, reinterpret_cast<const u8*>(&last + 1) - reinterpret_cast<const u8*>(&first));
    }
    u64 Get() const {
        return hash;
    }

private:
    u64 hash = 0xcbf29ce484222325;
};

u64 Setup(const vk::PhysicalDeviceProperties& gpu, const vk::DeviceCreateInfo& info) {
    Sum sum;
    sum.Add(&gpu.vendorID, sizeof(gpu.vendorID));
    sum.Add(&gpu.deviceID, sizeof(gpu.deviceID));
    std::vector<std::string_view> names(info.ppEnabledExtensionNames,
                                        info.ppEnabledExtensionNames + info.enabledExtensionCount);
    std::ranges::sort(names);
    for (const std::string_view name : names) {
        sum.Add(name.data(), name.size());
        sum.Add("", 1);
    }
    for (auto* next = static_cast<const vk::BaseInStructure*>(info.pNext); next != nullptr;
         next = next->pNext) {
        sum.Add(&next->sType, sizeof(next->sType));
        switch (next->sType) {
        case vk::StructureType::ePhysicalDeviceFeatures2: {
            const auto& f = reinterpret_cast<const vk::PhysicalDeviceFeatures2*>(next)->features;
            sum.AddFeatures(f.robustBufferAccess, f.inheritedQueries);
            break;
        }
        case vk::StructureType::ePhysicalDeviceVulkan11Features: {
            const auto& f = *reinterpret_cast<const vk::PhysicalDeviceVulkan11Features*>(next);
            sum.AddFeatures(f.storageBuffer16BitAccess, f.shaderDrawParameters);
            break;
        }
        case vk::StructureType::ePhysicalDeviceVulkan12Features: {
            const auto& f = *reinterpret_cast<const vk::PhysicalDeviceVulkan12Features*>(next);
            sum.AddFeatures(f.samplerMirrorClampToEdge, f.subgroupBroadcastDynamicId);
            break;
        }
        default:
            break;
        }
    }
    return sum.Get();
}

// Whether the driver that made the data is the one in use. Drivers check this too, not all well.
bool Fits(std::span<const u8> data, const vk::PhysicalDeviceProperties& gpu) {
    vk::PipelineCacheHeaderVersionOne header;
    if (data.size() < sizeof(header)) {
        return false;
    }
    std::memcpy(&header, data.data(), sizeof(header));
    return header.headerVersion == vk::PipelineCacheHeaderVersion::eOne &&
           header.vendorID == gpu.vendorID && header.deviceID == gpu.deviceID &&
           header.pipelineCacheUUID == gpu.pipelineCacheUUID;
}

void Work() {
    Common::SetCurrentThreadName("GRRport Pipelines");
    std::unique_lock lock{g_mutex};
    for (;;) {
        g_wake.wait(lock, [] { return !g_builds.empty() || g_closed; });
        if (g_builds.empty()) {
            return;
        }
        const std::function<void()> build = std::move(g_builds.front());
        g_builds.pop_front();
        lock.unlock();
        std::exception_ptr error;
        try {
            build();
        } catch (...) {
            error = std::current_exception();
        }
        lock.lock();
        if (error != nullptr && g_error == nullptr) {
            g_error = error;
        }
        if (++g_made == g_all) {
            g_done.notify_one();
        }
    }
}

} // namespace

void LoadCache(Device& d, const vk::DeviceCreateInfo& info) {
    const auto gpu = d.gpu.getProperties(d.dispatch);
    g_path = Common::FS::GetUserPath(Common::FS::PathType::ShaderDir) /
             fmt::format("pipelines_{:016x}.bin", Setup(gpu, info));
    std::vector<u8> data;
    if (const Common::FS::IOFile file{g_path, Common::FS::FileAccessMode::Read}; file.IsOpen()) {
        data.resize(file.GetSize());
        if (file.ReadRaw<u8>(data.data(), data.size()) != data.size() || !Fits(data, gpu)) {
            data.clear();
        }
    }
    const auto [result, cache] = d.device.createPipelineCache(
        {.initialDataSize = data.size(), .pInitialData = data.data()}, nullptr, d.dispatch);
    if (result != vk::Result::eSuccess) {
        LOG_ERROR(Render_Vulkan, "GRRport: no pipeline cache: {}", vk::to_string(result));
        return;
    }
    d.pipeline_cache = cache;
    g_file_size = data.size();
    LOG_INFO(Render_Vulkan, "GRRport: pipeline cache of {} bytes from {}", data.size(),
             Common::FS::PathToUTF8String(g_path));
}

void SaveCache(const Device& d) {
    if (!d.pipeline_cache) {
        return;
    }
    const auto [result, data] = d.device.getPipelineCacheData(d.pipeline_cache, d.dispatch);
    if (result != vk::Result::eSuccess || data.size() == g_file_size) {
        return;
    }
    if (Common::FS::WriteWholeFile(g_path,
                                   {reinterpret_cast<const char*>(data.data()), data.size()})) {
        g_file_size = data.size();
        LOG_INFO(Render_Vulkan, "GRRport: saved the pipeline cache, {} bytes", data.size());
    }
}

void Later(std::function<void()> build) {
    std::scoped_lock lock{g_mutex};
    g_closed = false;
    g_builds.push_back(std::move(build));
    g_all++;
    // A thread for each build up to the CPU's own number, less the render thread's.
    const u32 most = std::clamp(std::thread::hardware_concurrency(), 2u, MaxThreads + 1) - 1;
    if (g_threads.size() < most) {
        g_threads.emplace_back(Work);
    }
    g_wake.notify_one();
}

void Wait(const std::function<void(u32 made, u32 all)>& tick) {
    std::unique_lock lock{g_mutex};
    while (!g_done.wait_for(lock, TickPeriod, [] { return g_made == g_all; })) {
        if (tick) {
            const u32 made = g_made;
            const u32 all = g_all;
            lock.unlock();
            tick(made, all);
            lock.lock();
        }
    }
    g_closed = true;
    g_wake.notify_all();
    lock.unlock();
    for (std::thread& thread : g_threads) {
        thread.join();
    }
    g_threads.clear();
    g_made = g_all = 0;
    if (const std::exception_ptr error = std::exchange(g_error, nullptr); error != nullptr) {
        std::rethrow_exception(error);
    }
}

} // namespace GrrPort::Pipelines
