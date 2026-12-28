// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cstring>
#include <string>
#include <string_view>
#include <fmt/format.h>

#include "common/logging/log.h"
#include "graphics/grrport/crash_catcher.h"
#include "graphics/grrport/settings.h"

namespace GrrPort::CrashCatcher {

namespace {

constexpr std::array<std::string_view, static_cast<u32>(Part::Count)> PartNames{
    "the uploads",   "the depth",     "the culling", "the shadows", "the sky",
    "the scene",     "the occlusion", "the overlay", "the bloom",   "the composite",
    "the late pass", "the 2D pass",   "the windows", "the present", "its end",
};
static_assert(!PartNames.back().empty());

// A note holds the frame above the part.
constexpr u32 PartBits = 8;

enum class Notes {
    None,
    // VK_NV_device_diagnostic_checkpoints: the driver keeps them.
    Checkpoints,
    // VK_AMD_buffer_marker: the GPU writes them to g_notes, the part begun and the part ended.
    Markers,
};

Notes g_kind = Notes::None;
bool g_fault = false;
u32 g_frame = 0;
Buffer g_notes;

std::string Told(u32 note) {
    const u32 part = note & ((1u << PartBits) - 1);
    return note == 0 ? std::string{"nothing"}
                     : fmt::format("frame {}, {}", note >> PartBits,
                                   part < PartNames.size() ? PartNames[part] : "no known part");
}

void ReportNotes(const Device& d) {
    if (g_kind == Notes::Checkpoints) {
        u32 count = 0;
        d.dispatch.vkGetQueueCheckpointDataNV(d.queue, &count, nullptr);
        std::vector<VkCheckpointDataNV> points(count, {VK_STRUCTURE_TYPE_CHECKPOINT_DATA_NV});
        d.dispatch.vkGetQueueCheckpointDataNV(d.queue, &count, points.data());
        for (const VkCheckpointDataNV& point : points) {
            LOG_ERROR(Render_Vulkan, "GRRport: the GPU's stage {} was at {}",
                      vk::to_string(static_cast<vk::PipelineStageFlagBits>(point.stage)),
                      Told(static_cast<u32>(reinterpret_cast<u64>(point.pCheckpointMarker))));
        }
    } else if (g_kind == Notes::Markers && g_notes.mapped != nullptr) {
        std::array<u32, 2> notes;
        std::memcpy(notes.data(), g_notes.mapped, sizeof(notes));
        LOG_ERROR(Render_Vulkan, "GRRport: the GPU had begun {} and had ended all before {}",
                  Told(notes[0]), Told(notes[1]));
    }
}

void ReportFault(const Device& d) {
    VkDeviceFaultCountsEXT counts{.sType = VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT};
    if (d.dispatch.vkGetDeviceFaultInfoEXT(d.device, &counts, nullptr) != VK_SUCCESS) {
        LOG_ERROR(Render_Vulkan, "GRRport: the driver tells nothing of the fault");
        return;
    }
    std::vector<VkDeviceFaultAddressInfoEXT> addresses(counts.addressInfoCount);
    std::vector<VkDeviceFaultVendorInfoEXT> vendors(counts.vendorInfoCount);
    VkDeviceFaultInfoEXT info{
        .sType = VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT,
        .pAddressInfos = addresses.data(),
        .pVendorInfos = vendors.data(),
    };
    // A driver with a binary of its own, which is not asked for, answers incomplete and still
    // fills in the rest.
    counts.vendorBinarySize = 0;
    if (const VkResult result = d.dispatch.vkGetDeviceFaultInfoEXT(d.device, &counts, &info);
        result != VK_SUCCESS && result != VK_INCOMPLETE) {
        LOG_ERROR(Render_Vulkan, "GRRport: the fault's information failed: {}",
                  vk::to_string(static_cast<vk::Result>(result)));
        return;
    }
    addresses.resize(std::min<size_t>(addresses.size(), counts.addressInfoCount));
    vendors.resize(std::min<size_t>(vendors.size(), counts.vendorInfoCount));
    LOG_ERROR(Render_Vulkan, "GRRport: the driver calls the fault \"{}\"", info.description);
    for (const VkDeviceFaultAddressInfoEXT& address : addresses) {
        LOG_ERROR(Render_Vulkan, "GRRport: fault address {:#x}, within {:#x}, {}",
                  address.reportedAddress, address.addressPrecision,
                  vk::to_string(static_cast<vk::DeviceFaultAddressTypeEXT>(address.addressType)));
    }
    for (const VkDeviceFaultVendorInfoEXT& vendor : vendors) {
        LOG_ERROR(Render_Vulkan, "GRRport: fault record \"{}\", code {:#x}, data {:#x}",
                  vendor.description, vendor.vendorFaultCode, vendor.vendorFaultData);
    }
}

} // namespace

std::string_view Name(Part part) {
    return PartNames[static_cast<u32>(part)];
}

void Extend(const Device& d, const std::vector<vk::ExtensionProperties>& available,
            std::vector<const char*>& extensions, vk::PhysicalDeviceFeatures2& features) {
    if (!Settings::Get().display.gpu_crash_catcher) {
        return;
    }
    const auto add = [&](const char* name) {
        const bool has =
            std::ranges::any_of(available, [name](const vk::ExtensionProperties& extension) {
                return std::string_view{extension.extensionName.data()} == name;
            });
        if (has) {
            extensions.push_back(name);
        }
        return has;
    };
    if (add(VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS_EXTENSION_NAME)) {
        g_kind = Notes::Checkpoints;
    } else if (add(VK_AMD_BUFFER_MARKER_EXTENSION_NAME)) {
        g_kind = Notes::Markers;
    }
    static vk::PhysicalDeviceFaultFeaturesEXT fault;
    vk::PhysicalDeviceFeatures2 query{.pNext = &fault};
    if (add(VK_EXT_DEVICE_FAULT_EXTENSION_NAME)) {
        d.gpu.getFeatures2(&query, d.dispatch);
        g_fault = fault.deviceFault != VK_FALSE;
        fault.deviceFaultVendorBinary = false;
        fault.pNext = features.pNext;
        features.pNext = &fault;
    }
    LOG_INFO(Render_Vulkan, "GRRport: GPU Crash Catcher on, with {} and {}",
             g_kind == Notes::Checkpoints ? "checkpoints"
             : g_kind == Notes::Markers   ? "markers"
                                          : "no notes of the GPU's progress",
             g_fault ? "the driver's fault information" : "no fault information");
}

void Create(const Device& d, Memory& memory) {
    if (g_kind == Notes::Markers) {
        g_notes = memory.CreateBuffer(2 * sizeof(u32), vk::BufferUsageFlagBits::eTransferDst,
                                      Placement::Staging);
        if (g_notes.mapped != nullptr) {
            std::memset(g_notes.mapped, 0, 2 * sizeof(u32));
        }
    }
}

void Mark(const Device& d, vk::CommandBuffer cmd, Part part) {
    if (part == Part::Uploads) {
        g_frame++;
    }
    const u32 note = (g_frame << PartBits) | static_cast<u32>(part);
    if (g_kind == Notes::Checkpoints) {
        cmd.setCheckpointNV(reinterpret_cast<const void*>(u64{note}), d.dispatch);
    } else if (g_kind == Notes::Markers && g_notes.buffer) {
        cmd.writeBufferMarkerAMD(vk::PipelineStageFlagBits::eTopOfPipe, g_notes.buffer, 0, note,
                                 d.dispatch);
        cmd.writeBufferMarkerAMD(vk::PipelineStageFlagBits::eBottomOfPipe, g_notes.buffer,
                                 sizeof(u32), note, d.dispatch);
    }
}

void Report(const Device& d) {
    ReportNotes(d);
    if (g_fault) {
        ReportFault(d);
    }
}

} // namespace GrrPort::CrashCatcher
