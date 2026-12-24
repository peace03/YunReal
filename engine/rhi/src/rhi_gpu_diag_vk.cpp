#include "rhi_gpu_diag_vk.hpp"

#include "yunreal/core/log.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <process.h>
#include <cstdlib>

namespace yr::rhi {
namespace {

std::string hex(u64 v) {
    char buf[24];
    std::snprintf(buf, sizeof(buf), "0x%llx", static_cast<unsigned long long>(v));
    return buf;
}

void set_env_default(const char* name, const std::string& value) {
    char* current = nullptr;
    std::size_t len = 0;
    const bool set = _dupenv_s(&current, &len, name) == 0 && current != nullptr;
    std::free(current);
    if (!set) _putenv_s(name, value.c_str());
}

const char* object_type_name(u32 type) noexcept {
    switch (type) {
    case VK_OBJECT_TYPE_BUFFER: return "buffer";
    case VK_OBJECT_TYPE_IMAGE: return "image";
    case VK_OBJECT_TYPE_DEVICE_MEMORY: return "memory";
    case VK_OBJECT_TYPE_PIPELINE: return "pipeline";
    case VK_OBJECT_TYPE_ACCELERATION_STRUCTURE_KHR: return "accel_struct";
    case VK_OBJECT_TYPE_DESCRIPTOR_POOL: return "descriptor_pool";
    case VK_OBJECT_TYPE_COMMAND_POOL: return "command_pool";
    case VK_OBJECT_TYPE_QUERY_POOL: return "query_pool";
    default: return "object";
    }
}

} // namespace

void GpuDiag::prepare_instance(vkb::InstanceBuilder& builder) {
    const auto system = vkb::SystemInfo::get_system_info();
    if (!system) return;
    if (system->is_extension_available(VK_EXT_DEBUG_UTILS_EXTENSION_NAME)) {
        builder.enable_extension(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    }
    if (mode_ != GpuDiagnostics::CrashLayer) return;
    constexpr const char* kLayer = "VK_LAYER_LUNARG_crash_diagnostic";
    if (!system->is_layer_available(kLayer)) {
        log_warn("GPU diagnostics: VK_LAYER_LUNARG_crash_diagnostic not found (dot-source scripts/vulkan_env.ps1); "
                 "continuing with markers only.");
        return;
    }
    // Layer settings; the user's environment wins. The 1.4.363 layer ignores the CDL_* names its
    // own manifest lists and reads the VK_LAYER_SETTINGS names. Watchdog default: 30000 ms
    // (VK_LUNARG_CRASH_DIAGNOSTIC_WATCHDOG_TIMEOUT_MS).
    cdl_dir_ = root_ / "cdl" / std::to_string(_getpid());
    const std::u8string out = cdl_dir_.u8string();
    set_env_default("VK_LUNARG_CRASH_DIAGNOSTIC_OUTPUT_PATH", std::string(out.begin(), out.end()));
    set_env_default("VK_LUNARG_CRASH_DIAGNOSTIC_DUMP_SHADERS", "on_crash");
    builder.enable_layer(kLayer);
}

void GpuDiag::enable_device_extensions(vkb::PhysicalDevice& physical) {
    if (physical.enable_extension_if_present(VK_EXT_DEVICE_ADDRESS_BINDING_REPORT_EXTENSION_NAME)) {
        VkPhysicalDeviceAddressBindingReportFeaturesEXT f{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ADDRESS_BINDING_REPORT_FEATURES_EXT};
        f.reportAddressBinding = VK_TRUE;
        binding_report_ = physical.enable_extension_features_if_present(f);
    }
    buffer_marker_ = physical.enable_extension_if_present(VK_AMD_BUFFER_MARKER_EXTENSION_NAME);
    if (physical.enable_extension_if_present(VK_AMD_DEVICE_COHERENT_MEMORY_EXTENSION_NAME)) {
        VkPhysicalDeviceCoherentMemoryFeaturesAMD f{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COHERENT_MEMORY_FEATURES_AMD};
        f.deviceCoherentMemory = VK_TRUE;
        coherent_memory_ = physical.enable_extension_features_if_present(f);
    }
    VkPhysicalDeviceFeatures int64{};
    int64.shaderInt64 = VK_TRUE; // shaders that take GPU pointers (the use-after-free injection)
    physical.enable_features_if_present(int64);
    checkpoints_ = physical.enable_extension_if_present(VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS_EXTENSION_NAME);
    if (physical.is_extension_present(VK_EXT_DEVICE_FAULT_EXTENSION_NAME)) {
        VkPhysicalDeviceFaultFeaturesEXT f{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_EXT};
        f.deviceFault = VK_TRUE;
        f.deviceFaultVendorBinary = VK_TRUE;
        vendor_binary_ = physical.enable_extension_features_if_present(f);
    }
}

void GpuDiag::start(VkInstance instance, VkPhysicalDevice physical, VkDevice device) {
    instance_ = instance;
    device_ = device;
    const auto load = [device](const char* name) { return vkGetDeviceProcAddr(device, name); };
    if (buffer_marker_) write_marker_ = reinterpret_cast<PFN_vkCmdWriteBufferMarkerAMD>(load("vkCmdWriteBufferMarkerAMD"));
    if (checkpoints_) {
        set_checkpoint_ = reinterpret_cast<PFN_vkCmdSetCheckpointNV>(load("vkCmdSetCheckpointNV"));
        get_checkpoints_ = reinterpret_cast<PFN_vkGetQueueCheckpointDataNV>(load("vkGetQueueCheckpointDataNV"));
    }
    begin_label_ = reinterpret_cast<PFN_vkCmdBeginDebugUtilsLabelEXT>(
        vkGetInstanceProcAddr(instance, "vkCmdBeginDebugUtilsLabelEXT"));
    end_label_ = reinterpret_cast<PFN_vkCmdEndDebugUtilsLabelEXT>(
        vkGetInstanceProcAddr(instance, "vkCmdEndDebugUtilsLabelEXT"));

    const auto create_messenger = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
        vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT"));
    if (binding_report_ && create_messenger != nullptr) {
        VkDebugUtilsMessengerCreateInfoEXT info{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
        info.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT;
        info.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_DEVICE_ADDRESS_BINDING_BIT_EXT;
        info.pfnUserCallback = &GpuDiag::on_binding;
        info.pUserData = this;
        if (create_messenger(instance, &info, nullptr, &messenger_) != VK_SUCCESS) binding_report_ = false;
    }

    // Host-visible memory the CPU can still read after the device is lost; device-coherent and
    // uncached where the GPU offers it (AMD).
    VkBufferCreateInfo buffer_info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    buffer_info.size = kSlots * 2 * sizeof(u32);
    buffer_info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (vkCreateBuffer(device, &buffer_info, nullptr, &marker_buffer_) != VK_SUCCESS) return;
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(device, marker_buffer_, &req);
    VkPhysicalDeviceMemoryProperties memory{};
    vkGetPhysicalDeviceMemoryProperties(physical, &memory);
    const VkMemoryPropertyFlags base = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    const VkMemoryPropertyFlags best =
        coherent_memory_ ? base | VK_MEMORY_PROPERTY_DEVICE_COHERENT_BIT_AMD | VK_MEMORY_PROPERTY_DEVICE_UNCACHED_BIT_AMD
                         : base;
    u32 type = UINT32_MAX;
    for (const VkMemoryPropertyFlags wanted : {best, base}) {
        for (u32 i = 0; i < memory.memoryTypeCount && type == UINT32_MAX; ++i) {
            if ((req.memoryTypeBits & (1u << i)) && (memory.memoryTypes[i].propertyFlags & wanted) == wanted) type = i;
        }
    }
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = type;
    void* mapped = nullptr;
    if (type == UINT32_MAX || vkAllocateMemory(device, &alloc, nullptr, &marker_memory_) != VK_SUCCESS ||
        vkBindBufferMemory(device, marker_buffer_, marker_memory_, 0) != VK_SUCCESS ||
        vkMapMemory(device, marker_memory_, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) {
        log_warn("GPU diagnostics: no marker buffer; unfinished commands will not be listed.");
        return;
    }
    std::memset(mapped, 0, buffer_info.size);
    markers_ = static_cast<const volatile u32*>(mapped);
    crash::record(std::string("gpu diagnostics: binding_report=") + (binding_report_ ? "1" : "0") +
                  " buffer_marker=" + (write_marker_ ? "1" : "0") + " nv_checkpoints=" + (set_checkpoint_ ? "1" : "0") +
                  " amd_coherent=" + (coherent_memory_ ? "1" : "0") + " vendor_binary=" + (vendor_binary_ ? "1" : "0"));
}

GpuDiag::~GpuDiag() {
    if (device_ != VK_NULL_HANDLE) {
        vkDestroyBuffer(device_, marker_buffer_, nullptr);
        vkFreeMemory(device_, marker_memory_, nullptr);
    }
    if (messenger_ != VK_NULL_HANDLE) {
        const auto destroy = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance_, "vkDestroyDebugUtilsMessengerEXT"));
        if (destroy) destroy(instance_, messenger_, nullptr);
    }
}

VKAPI_ATTR VkBool32 VKAPI_CALL GpuDiag::on_binding(VkDebugUtilsMessageSeverityFlagBitsEXT,
                                                   VkDebugUtilsMessageTypeFlagsEXT,
                                                   const VkDebugUtilsMessengerCallbackDataEXT* data, void* user) {
    auto* self = static_cast<GpuDiag*>(user);
    for (auto* next = data ? static_cast<const VkBaseInStructure*>(data->pNext) : nullptr; next; next = next->pNext) {
        if (next->sType != VK_STRUCTURE_TYPE_DEVICE_ADDRESS_BINDING_CALLBACK_DATA_EXT) continue;
        const auto& b = *reinterpret_cast<const VkDeviceAddressBindingCallbackDataEXT*>(next);
        const std::scoped_lock lock(self->mutex_);
        self->bindings_.push_back(Binding{
            .base = b.baseAddress,
            .size = b.size,
            .handle = data->objectCount ? data->pObjects[0].objectHandle : 0,
            .object_type = data->objectCount ? static_cast<u32>(data->pObjects[0].objectType) : 0u,
            .bound = b.bindingType == VK_DEVICE_ADDRESS_BINDING_TYPE_BIND_EXT,
            .sequence = ++self->binding_sequence_,
        });
        if (self->bindings_.size() > kMaxBindings) self->bindings_.pop_front();
    }
    return VK_FALSE;
}

void GpuDiag::note_object(u64 handle, std::string name) {
    const std::scoped_lock lock(mutex_);
    object_names_[handle] = std::move(name);
}

u64 GpuDiag::note_shader(const ShaderDesc& desc) {
    const std::scoped_lock lock(mutex_);
    // Called for every draw: hash each SPIR-V once (a shader keeps its buffer for its lifetime).
    auto& [size, hash] = hashes_[desc.spirv.data()];
    if (size == desc.spirv.size() && size != 0) return hash;
    size = desc.spirv.size();
    hash = 14695981039346656037ull; // FNV-1a
    for (const u8 byte : desc.spirv) hash = (hash ^ byte) * 1099511628211ull;
    shaders_.try_emplace(hash, Shader{.name = desc.debug_name, .entry = desc.entry_point, .spirv = desc.spirv});
    return hash;
}

std::string GpuDiag::shader_text(u64 hash) const {
    const std::scoped_lock lock(mutex_);
    const auto it = shaders_.find(hash);
    if (it == shaders_.end()) return "shader " + hex(hash);
    return "shader '" + it->second.name + "' entry " + it->second.entry + " spirv " + hex(hash);
}

const GpuDiag::CommandInfo* GpuDiag::find_info(u64 key) const {
    const std::scoped_lock lock(mutex_);
    const auto it = infos_.find(key);
    return it != infos_.end() ? &it->second : nullptr;
}

const GpuDiag::CommandInfo* GpuDiag::add_info(u64 key, CommandInfo info) {
    const std::scoped_lock lock(mutex_);
    return &infos_.try_emplace(key, std::move(info)).first->second;
}

u32 GpuDiag::add_command(const CommandInfo& info, u64 a, u64 b, u64 c) {
    crash::record(info.label);
    const std::scoped_lock lock(mutex_);
    const u32 id = ++next_id_;
    commands_[id % kSlots] = Command{.id = id, .info = &info, .args = {a, b, c}};
    return id;
}

void GpuDiag::begin_command(VkCommandBuffer cmd, u32 id) {
    if (begin_label_) {
        const char* label = "";
        {
            const std::scoped_lock lock(mutex_);
            if (const Command& c = commands_[id % kSlots]; c.info) label = c.info->label.c_str();
        }
        VkDebugUtilsLabelEXT info{VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT};
        info.pLabelName = label;
        begin_label_(cmd, &info);
    }
    if (write_marker_ && markers_) {
        write_marker_(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, marker_buffer_, (id % kSlots) * 8ull, id);
    }
    if (set_checkpoint_) set_checkpoint_(cmd, reinterpret_cast<const void*>(static_cast<std::uintptr_t>(id)));
}

void GpuDiag::end_command(VkCommandBuffer cmd, u32 id) {
    if (write_marker_ && markers_) {
        write_marker_(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, marker_buffer_, (id % kSlots) * 8ull + 4, id);
    }
    if (end_label_) end_label_(cmd);
}

std::string GpuDiag::unfinished_commands(VkQueue queue, std::vector<u64>& shaders) const {
    std::string out;
    const std::scoped_lock lock(mutex_);
    const auto text = [](const Command& c) {
        if (!c.info) return std::string();
        return c.info->label + " args=" + std::to_string(c.args[0]) + "," + std::to_string(c.args[1]) + "," +
               std::to_string(c.args[2]);
    };
    const auto add_shaders = [&](const Command& c) {
        if (c.info) shaders.insert(shaders.end(), c.info->shaders.begin(), c.info->shaders.end());
    };
    const auto describe = [&](const Command& c) {
        out += "  #" + std::to_string(c.id) + " " + text(c) + "\n";
        add_shaders(c);
    };
    const u32 first = next_id_ > kSlots ? next_id_ - kSlots + 1 : 1;
    if (markers_ && write_marker_) {
        out += "buffer markers, begun and not finished (oldest first):\n";
        u32 finished = 0;
        u32 not_started = 0;
        for (u32 id = first; id <= next_id_; ++id) {
            const u32 slot = id % kSlots;
            if (markers_[slot * 2 + 1] == id) ++finished;
            else if (markers_[slot * 2] == id) describe(commands_[slot]);
            else ++not_started;
        }
        out += "finished " + std::to_string(finished) + ", never started " + std::to_string(not_started) +
               " (of the last " + std::to_string(next_id_ - first + 1) + " recorded)\n";
    }
    if (get_checkpoints_ && queue != VK_NULL_HANDLE) {
        u32 count = 0;
        get_checkpoints_(queue, &count, nullptr);
        std::vector<VkCheckpointDataNV> data(count, VkCheckpointDataNV{VK_STRUCTURE_TYPE_CHECKPOINT_DATA_NV});
        get_checkpoints_(queue, &count, data.data());
        out += "NV checkpoints (last reached per pipeline stage):\n";
        for (u32 i = 0; i < count; ++i) {
            const u32 id = static_cast<u32>(reinterpret_cast<std::uintptr_t>(data[i].pCheckpointMarker));
            const Command& c = commands_[id % kSlots];
            out += "  stage " + hex(static_cast<u64>(data[i].stage)) + ": #" + std::to_string(id) +
                   (c.id == id ? " " + text(c) : "") + "\n";
            if (c.id == id) add_shaders(c);
        }
    }
    return out;
}

std::string GpuDiag::address_report(std::span<const FaultAddress> addresses) const {
    const std::scoped_lock lock(mutex_);
    std::string out = binding_report_ ? "" : "VK_EXT_device_address_binding_report unavailable\n";
    for (const auto& fault : addresses) {
        const u64 low = fault.address & ~(fault.precision - 1);
        const u64 high = low + fault.precision;
        out += "address " + hex(fault.address) + " (" + fault.type + ", precision " + hex(fault.precision) + ")\n";
        const Binding* last = nullptr;
        u32 shown = 0;
        for (auto it = bindings_.rbegin(); it != bindings_.rend() && shown < 8; ++it) {
            if (it->base >= high || it->base + it->size <= low) continue;
            if (!last) last = &*it;
            const auto name = object_names_.find(it->handle);
            out += std::string("  ") + (it->bound ? "bind  " : "unbind") + " event " + std::to_string(it->sequence) +
                   " " + object_type_name(it->object_type) + " " + hex(it->handle) + " '" +
                   (name != object_names_.end() ? name->second : std::string()) + "' range " + hex(it->base) + " +" +
                   hex(it->size) + "\n";
            ++shown;
        }
        if (!last) out += "  no binding ever reported for this address (wild pointer or out of range)\n";
        else if (!last->bound) out += "  => USE-AFTER-FREE: the range was released before the access\n";
        else out += "  => the range is still bound (out-of-range access or bad access type)\n";
    }
    if (addresses.empty()) out += "the driver reported no faulting address\n";
    return out;
}

void GpuDiag::report_lost(std::string_view where, const std::string& fault_text,
                          std::span<const FaultAddress> addresses, std::string vendor_binary, VkQueue queue) noexcept {
    try {
        std::vector<u64> shaders;
        const std::string commands = unfinished_commands(queue, shaders);
        std::string report = "YunReal GPU crash report\nwhere: " + std::string(where) + "\n\n[device fault]\n" +
                             fault_text + "\n\n[faulting addresses]\n" + address_report(addresses) +
                             "\n[unfinished commands]\n" + commands + "\n[shaders of those commands]\n";
        std::vector<crash::ReportFile> files;
        std::ranges::sort(shaders);
        shaders.erase(std::unique(shaders.begin(), shaders.end()), shaders.end());
        for (const u64 hash : shaders) {
            report += shader_text(hash) + "\n";
            const std::scoped_lock lock(mutex_);
            if (const auto it = shaders_.find(hash); it != shaders_.end()) {
                files.push_back({.name = "shader_" + hex(hash) + ".spv",
                                 .data = std::string(it->second.spirv.begin(), it->second.spirv.end())});
            }
        }
        log_error(report);
        files.push_back({.name = "gpu_report.txt", .data = std::move(report)});
        if (!vendor_binary.empty()) {
            files.push_back({.name = "device_fault_vendor.bin", .data = std::move(vendor_binary)});
        }
        auto bundle = crash::write_bundle("gpu-lost", files, cdl_dir_);
        if (bundle) {
            last_bundle_ = *bundle;
            const std::u8string path = bundle->u8string();
            log_error("GPU crash bundle: " + std::string(path.begin(), path.end()));
        } else {
            log_error(describe(bundle.error()));
        }
    } catch (const std::exception& e) {
        log_error(std::string("GPU crash report failed: ") + e.what());
    }
}

} // namespace yr::rhi
