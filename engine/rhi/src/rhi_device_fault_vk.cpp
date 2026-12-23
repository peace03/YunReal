// ECR-R01: what a lost device was doing. VK_EXT_device_fault (when the driver has it) names the
// faulting GPU addresses; they are matched against the acceleration structures this device
// created (live and recently destroyed), the resource class whose lifetime is hardest to see
// from the CPU (a TLAS keeps raw BLAS addresses until it is rebuilt).
#include "rhi_device_vk.hpp"
#include "rhi_pipeline_cache_vk.hpp"

#include "yunreal/core/log.hpp"

#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace yr::rhi {

namespace {

constexpr usize kMaxDestroyedAccelRanges = 512;

const char* fault_type_name(VkDeviceFaultAddressTypeEXT t) noexcept {
    switch (t) {
    case VK_DEVICE_FAULT_ADDRESS_TYPE_NONE_EXT: return "none";
    case VK_DEVICE_FAULT_ADDRESS_TYPE_READ_INVALID_EXT: return "read_invalid";
    case VK_DEVICE_FAULT_ADDRESS_TYPE_WRITE_INVALID_EXT: return "write_invalid";
    case VK_DEVICE_FAULT_ADDRESS_TYPE_EXECUTE_INVALID_EXT: return "execute_invalid";
    case VK_DEVICE_FAULT_ADDRESS_TYPE_INSTRUCTION_POINTER_UNKNOWN_EXT: return "ip_unknown";
    case VK_DEVICE_FAULT_ADDRESS_TYPE_INSTRUCTION_POINTER_INVALID_EXT: return "ip_invalid";
    case VK_DEVICE_FAULT_ADDRESS_TYPE_INSTRUCTION_POINTER_FAULT_EXT: return "ip_fault";
    default: return "unknown";
    }
}

std::string hex(u64 v) {
    char buf[24];
    std::snprintf(buf, sizeof(buf), "0x%llx", static_cast<unsigned long long>(v));
    return buf;
}

} // namespace

void RhiDeviceVk::note_accel_struct(const nvrhi::rt::IAccelStruct& as, bool top_level, std::string_view name) {
    const u64 address = as.getDeviceAddress();
    if (address == 0) return;
    std::scoped_lock lock(accel_range_mutex_);
    accel_ranges_.push_back({.address = address, .name = std::string(name), .top_level = top_level});
}

void RhiDeviceVk::note_accel_struct_destroyed(u64 address) {
    if (address == 0) return;
    std::scoped_lock lock(accel_range_mutex_);
    for (auto& r : accel_ranges_) {
        if (r.address == address && r.destroyed_after_submission == 0) {
            r.destroyed_after_submission = last_graphics_submission_id_ + 1;
            ++destroyed_accel_ranges_;
            break;
        }
    }
    if (destroyed_accel_ranges_ > kMaxDestroyedAccelRanges) {
        // Forget the oldest destroyed entries; live ones are always kept.
        const auto it = std::ranges::find_if(accel_ranges_, [](const AccelRange& r) {
            return r.destroyed_after_submission != 0;
        });
        if (it != accel_ranges_.end()) {
            accel_ranges_.erase(it);
            --destroyed_accel_ranges_;
        }
    }
}

std::string RhiDeviceVk::describe_device_fault() {
    if (!device_fault_supported_) {
        return "VK_EXT_device_fault is not available on this device";
    }
    const VkDevice dev = vkb_device_.device;
    const auto fn = reinterpret_cast<PFN_vkGetDeviceFaultInfoEXT>(vkGetDeviceProcAddr(dev, "vkGetDeviceFaultInfoEXT"));
    if (fn == nullptr) return "vkGetDeviceFaultInfoEXT not found";
    VkDeviceFaultCountsEXT counts{VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT};
    if (fn(dev, &counts, nullptr) != VK_SUCCESS) return "vkGetDeviceFaultInfoEXT (counts) failed";
    std::vector<VkDeviceFaultAddressInfoEXT> addrs(counts.addressInfoCount);
    std::vector<VkDeviceFaultVendorInfoEXT> vendor(counts.vendorInfoCount);
    VkDeviceFaultInfoEXT info{VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT};
    info.pAddressInfos = addrs.data();
    info.pVendorInfos = vendor.data();
    std::string binary;
    if (gpu_diag_ && gpu_diag_->vendor_binary_supported()) {
        binary.resize(static_cast<usize>(counts.vendorBinarySize));
        info.pVendorBinaryData = binary.data();
    } else {
        counts.vendorBinarySize = 0; // no vendor crash dump
    }
    const VkResult r = fn(dev, &counts, &info);
    if (r != VK_SUCCESS && r != VK_INCOMPLETE) return "vkGetDeviceFaultInfoEXT failed";
    addrs.resize(counts.addressInfoCount);
    vendor.resize(counts.vendorInfoCount);
    binary.resize(static_cast<usize>((std::min)(counts.vendorBinarySize, static_cast<VkDeviceSize>(binary.size()))));
    fault_vendor_binary_ = std::move(binary);
    fault_addresses_.clear();
    for (const auto& a : addrs) {
        fault_addresses_.push_back({.address = a.reportedAddress,
                                    .precision = a.addressPrecision > 0 ? a.addressPrecision : 1,
                                    .type = fault_type_name(a.addressType)});
    }

    std::string out = std::string("device fault: \"") + info.description + "\"";
    for (const auto& v : vendor) {
        out += "; vendor \"" + std::string(v.description) + "\" code " + hex(v.vendorFaultCode) + " data " +
               hex(v.vendorFaultData);
    }
    std::scoped_lock lock(accel_range_mutex_);
    for (const auto& a : addrs) {
        const u64 precision = a.addressPrecision > 0 ? a.addressPrecision : 1;
        out += "; address " + hex(a.reportedAddress) + " (" + fault_type_name(a.addressType) + ", +/-" +
               hex(precision) + ")";
        // Closest acceleration structure starting at or below the fault (live or destroyed).
        const AccelRange* best = nullptr;
        for (const auto& range : accel_ranges_) {
            if (range.address <= a.reportedAddress + precision && (!best || range.address > best->address)) {
                best = &range;
            }
        }
        if (best) {
            out += " nearest AS below: " + std::string(best->top_level ? "TLAS '" : "BLAS '") + best->name + "' at " +
                   hex(best->address) + " (+" + hex(a.reportedAddress - (std::min)(best->address, a.reportedAddress)) +
                   ", " +
                   (best->destroyed_after_submission != 0
                        ? "DESTROYED before submission " + std::to_string(best->destroyed_after_submission)
                        : std::string("live")) +
                   ")";
        }
    }
    return out;
}

void RhiDeviceVk::report_device_lost(std::string_view where) noexcept {
    if (device_lost_reported_) return;
    device_lost_reported_ = true;
    try {
        const std::string fault = describe_device_fault();
        const std::string header = std::string(where) + ", last submission " +
                                   std::to_string(last_graphics_submission_id_) + ", completed epoch " +
                                   std::to_string(completed_epoch_);
        log_error("Vulkan device lost (" + header + "): " + fault);
        if (gpu_diag_) {
            gpu_diag_->report_lost(header, fault, fault_addresses_, std::move(fault_vendor_binary_), graphics_queue_);
        }
    } catch (...) {
        // Logging must not turn a device loss into a second failure.
    }
}

} // namespace yr::rhi

namespace yr::rhi {

// Phase B1 soak: live handles per pool + process VRAM (leaks show up as monotonic growth here).
RhiResourceStats RhiDeviceVk::resource_stats() const {
    RhiResourceStats s{};
    s.textures = textures_.live_count();
    s.buffers = buffers_.live_count();
    s.pipelines = pipelines_.live_count() + compute_pipelines_.live_count() + meshlet_pipelines_.live_count();
    s.accel_structs = accel_structs_.live_count();
    s.cached_binding_sets = static_cast<u32>(binding_set_cache_.size());
    s.pipelines_created = pipelines_created_.load(std::memory_order_relaxed);
    s.pipeline_create_ms = static_cast<f64>(pipeline_create_ns_.load(std::memory_order_relaxed)) * 1e-6;
    s.pipeline_create_max_ms = static_cast<f64>(pipeline_create_max_ns_.load(std::memory_order_relaxed)) * 1e-6;
    s.pipeline_cache_enabled = vk_pipeline_cache_ != VK_NULL_HANDLE && !pipeline_cache_file_.empty();
    s.pipeline_cache_loaded_bytes = pipeline_cache_initial_bytes_;
    s.pipeline_cache_saved_bytes = pipeline_cache_saved_bytes_;
    if (memory_budget_supported_ && vk_physical_device_ != VK_NULL_HANDLE) {
        VkPhysicalDeviceMemoryBudgetPropertiesEXT budget{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT};
        VkPhysicalDeviceMemoryProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2};
        props.pNext = &budget;
        vkGetPhysicalDeviceMemoryProperties2(vk_physical_device_, &props);
        for (u32 i = 0; i < props.memoryProperties.memoryHeapCount; ++i) {
            if ((props.memoryProperties.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0) {
                s.vram_usage_bytes += budget.heapUsage[i];
                s.vram_budget_bytes += budget.heapBudget[i];
            }
        }
    }
    return s;
}

Result<u64> RhiDeviceVk::save_pipeline_cache() {
    if (vk_pipeline_cache_ == VK_NULL_HANDLE || pipeline_cache_file_.empty()) {
        return u64{0};
    }
    const u64 created = pipelines_created_.load(std::memory_order_relaxed);
    auto saved = detail::save_pipeline_cache_file(pipeline_cache_file_, vkb_device_.device, vk_pipeline_cache_);
    if (!saved) {
        log_warn("Pipeline cache not saved: " + describe(saved.error()));
        return std::unexpected(saved.error());
    }
    pipeline_cache_saved_bytes_ = *saved;
    save_compute_journal(); // item 236: no-op unless RhiDeviceDesc::compute_pipeline_journal
    pipelines_at_last_save_ = created;
    return *saved;
}

} // namespace yr::rhi
