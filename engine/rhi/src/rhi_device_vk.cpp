#define VULKAN_HPP_DISPATCH_LOADER_DYNAMIC 1
#include <vulkan/vulkan.hpp>

#ifdef DeviceCapabilities
#undef DeviceCapabilities
#endif
#ifdef MemoryBarrier
#undef MemoryBarrier
#endif
#ifdef CreateWindow
#undef CreateWindow
#endif
#ifdef ERROR
#undef ERROR
#endif
#ifdef near
#undef near
#endif
#ifdef far
#undef far
#endif

VULKAN_HPP_DEFAULT_DISPATCH_LOADER_DYNAMIC_STORAGE

#include "rhi_device_vk.hpp"
#include "rhi_command_list_vk.hpp"
#include "rhi_format_utils.hpp"
#include "rhi_pipeline_cache_vk.hpp"
#include "yunreal/core/log.hpp"

#include <nvrhi/vulkan.h>
#include <nvrhi/validation.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <limits>
#include <map>

namespace yr::rhi {

Result<std::vector<BindingSetLayoutInfo>> build_binding_layouts(
    nvrhi::IDevice* nvrhi_device,
    const std::vector<ResourceBindingDesc>& bindings,
    bool allow_volatile_cbs) {
    std::vector<BindingSetLayoutInfo> layout_infos;
    if (bindings.empty()) {
        return layout_infos;
    }

    std::map<u32, std::vector<ResourceBindingDesc>> sets;
    u32 constant_buffers = 0;
    for (const auto& item : bindings) {
        sets[item.set].push_back(item);
        constant_buffers += resolve_binding_kind(item) == BindingKind::ConstantBuffer ? 1u : 0u;
    }
    // Dynamic (volatile) constant buffers are limited: NVRHI allows 6 per layout and Vulkan
    // guarantees 8 per pipeline layout (maxDescriptorSetUniformBuffersDynamic). Pipelines with
    // more keep plain constant buffers (their binding set keys keep the ring offsets).
    const bool volatile_cbs =
        allow_volatile_cbs && constant_buffers <= nvrhi::c_MaxVolatileConstantBuffersPerLayout;

    for (auto& [set_idx, items] : sets) {
        std::sort(items.begin(), items.end(),
                  [](const ResourceBindingDesc& a, const ResourceBindingDesc& b) {
                      return a.binding < b.binding;
                  });

        nvrhi::BindingLayoutDesc layout_desc;
        layout_desc.setVisibility(nvrhi::ShaderType::All)
            .setRegisterSpaceAndDescriptorSet(set_idx)
            .setBindingOffsets(nvrhi::VulkanBindingOffsets{0, 0, 0, 0});

        for (const auto& item : items) {
            switch (resolve_binding_kind(item)) {
            case BindingKind::TextureSrv:
                layout_desc.addItem(nvrhi::BindingLayoutItem::Texture_SRV(item.binding));
                break;
            case BindingKind::TextureUav:
                layout_desc.addItem(nvrhi::BindingLayoutItem::Texture_UAV(item.binding));
                break;
            case BindingKind::Sampler:
                layout_desc.addItem(nvrhi::BindingLayoutItem::Sampler(item.binding));
                break;
            case BindingKind::StorageBufferSrv:
                layout_desc.addItem(nvrhi::BindingLayoutItem::RawBuffer_SRV(item.binding));
                break;
            case BindingKind::StorageBufferUav:
                layout_desc.addItem(nvrhi::BindingLayoutItem::RawBuffer_UAV(item.binding));
                break;
            case BindingKind::AccelStruct:
                layout_desc.addItem(nvrhi::BindingLayoutItem::RayTracingAccelStruct(item.binding));
                break;
            case BindingKind::ConstantBuffer:
            default:
                layout_desc.addItem(volatile_cbs
                                        ? nvrhi::BindingLayoutItem::VolatileConstantBuffer(item.binding)
                                        : nvrhi::BindingLayoutItem::ConstantBuffer(item.binding));
                break;
            }
        }

        nvrhi::BindingLayoutHandle layout = nvrhi_device->createBindingLayout(layout_desc);
        if (!layout) {
            return make_error(ErrorCode::RhiError, "Failed to create NVRHI binding layout.");
        }
        layout_infos.push_back(BindingSetLayoutInfo{
            .set = set_idx,
            .layout = std::move(layout),
            .items = std::move(items),
            .volatile_cbs = volatile_cbs,
        });
    }
    return layout_infos;
}

namespace {

VKAPI_ATTR VkBool32 VKAPI_CALL vk_debug_callback(
    VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT /*type*/,
    const VkDebugUtilsMessengerCallbackDataEXT* data,
    void* user_data) {
    auto* device = static_cast<RhiDeviceVk*>(user_data);
    const char* msg = (data && data->pMessage) ? data->pMessage : "Unknown";
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        if (device) {
            device->increment_validation_errors();
        }
        yr::log_error(std::string("Vulkan Validation: ") + msg);
    } else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
        yr::log_warn(std::string("Vulkan Validation: ") + msg);
    }
    return VK_FALSE;
}

} // namespace

void RhiDeviceVk::NvrhiMessageCallback::message(nvrhi::MessageSeverity severity,
                                              const char* message_text) {
    const char* msg = message_text ? message_text : "Unknown";
    if (severity == nvrhi::MessageSeverity::Error || severity == nvrhi::MessageSeverity::Fatal) {
        device_.increment_validation_errors();
        yr::log_error(std::string("NVRHI Error: ") + msg);
    } else if (severity == nvrhi::MessageSeverity::Warning) {
        yr::log_warn(std::string("NVRHI Warning: ") + msg);
    } else {
        yr::log_info(std::string("NVRHI: ") + msg);
    }
}

RhiDeviceVk::RhiDeviceVk(RhiDeviceDesc desc)
    : desc_(std::move(desc)) {
}

RhiDeviceVk::~RhiDeviceVk() {
    pending_uploads_.reset(); // never submitted: nothing to wait for
    (void)wait_idle_checked();
    if (pipeline_cache_dirty()) {
        (void)save_pipeline_cache(); // before NVRHI destroys its VkPipelineCache
    }
    free_command_lists_.clear();
    // Release every NVRHI object this class still owns while the NVRHI device is alive: they
    // would otherwise be destroyed as members *after* nvrhi_device_ is reset below (timer
    // queries of a frame whose timings were never taken, cached binding sets).
    binding_set_cache_.clear();
    volatile_cbs_.clear();
    pending_timers_.clear();
    resolved_timers_.clear();

    destroy_swapchain_resources();
    swapchain_present_cmd_ = nullptr;

    textures_.clear();
    buffers_.clear();
    shaders_.clear();
    pipelines_.clear();
    samplers_.clear();
    compute_pipelines_.clear();
    meshlet_pipelines_.clear();
    accel_structs_.clear();

    if (nvrhi_device_) {
        nvrhi_device_->runGarbageCollection();
    }
    nvrhi_device_ = nullptr;
    vk_nvrhi_device_ = nullptr;
    message_callback_.reset();

    gpu_diag_.reset(); // frees its marker buffer and messenger while device and instance live

    if (vkb_device_.device != VK_NULL_HANDLE) {
        vkb::destroy_device(vkb_device_);
        vkb_device_ = {};
    }

    if (vk_surface_ != VK_NULL_HANDLE) {
        vkb::destroy_surface(vkb_instance_, vk_surface_);
        vk_surface_ = VK_NULL_HANDLE;
    }

    if (vkb_instance_.instance != VK_NULL_HANDLE) {
        vkb::destroy_instance(vkb_instance_);
        vkb_instance_ = {};
    }
}

bool is_emulated_ray_tracing(u32 vendor_id, std::string_view adapter_name) noexcept {
    if (vendor_id != 0x10DEu || adapter_name.find("RTX") != std::string_view::npos) return false;
    constexpr std::string_view kNoRtUnits[] = {"GTX", "GeForce MX", "TITAN X", "TITAN V", "Quadro P", "Quadro GV"};
    return std::ranges::any_of(kNoRtUnits, [&](std::string_view n) { return adapter_name.find(n) != std::string_view::npos; });
}

Result<void> RhiDeviceVk::initialize() {
    if (desc_.enable_validation) {
        // vk-bootstrap silently drops a requested validation layer the loader cannot find (e.g. an
        // SDK unpacked to a user folder is not registered): say so, and report it.
        const auto sys = vkb::SystemInfo::get_system_info();
        validation_layer_active_ = sys && sys->validation_layers_available;
        if (!validation_layer_active_) {
            yr::log_warn("Vulkan validation was requested but VK_LAYER_KHRONOS_validation is not available: running "
                         "without it, so validation_errors stays 0 (not a pass). Put the SDK Bin folder on "
                         "VK_ADD_LAYER_PATH (dot-source scripts/vulkan_env.ps1).");
        }
    }
    // Phase G4-b: diagnostics (and minidumps) only when asked for.
    {
        std::string env;
        char* value = nullptr;
        std::size_t len = 0;
        if (_dupenv_s(&value, &len, "YR_GPU_DIAG") == 0 && value != nullptr) env = value;
        std::free(value);
        if (env == "cdl") desc_.gpu_diagnostics = GpuDiagnostics::CrashLayer;
        else if (env == "1" || env == "markers") desc_.gpu_diagnostics = GpuDiagnostics::Markers;
        value = nullptr;
        const bool env_dir = _dupenv_s(&value, &len, "YR_CRASH_DIR") == 0 && value != nullptr;
        std::free(value);
        if (desc_.gpu_diagnostics != GpuDiagnostics::Off || env_dir || !desc_.crash_dir.empty()) {
            const auto root = desc_.crash_dir.empty() ? crash::default_root() : desc_.crash_dir;
            if (auto started = crash::initialize(root); !started) {
                log_warn("Crash diagnostics: " + describe(started.error()));
            }
            if (desc_.gpu_diagnostics != GpuDiagnostics::Off) {
                gpu_diag_ = std::make_unique<GpuDiag>(desc_.gpu_diagnostics, root);
            }
        }
    }
    vkb::InstanceBuilder inst_builder;
    inst_builder.set_app_name("YunReal Engine")
        .request_validation_layers(desc_.enable_validation)
        .require_api_version(1, 3, 0);

    if (desc_.headless) {
        inst_builder.set_headless(true);
    } else {
        if (!desc_.window) {
            return make_error(ErrorCode::InvalidArgument, "Window cannot be null in non-headless mode.");
        }
        for (const auto& ext : desc_.window->required_vulkan_extensions()) {
            inst_builder.enable_extension(ext.c_str());
        }
    }

    if (gpu_diag_) gpu_diag_->prepare_instance(inst_builder);

    if (desc_.enable_validation) {
        inst_builder.set_debug_callback(vk_debug_callback);
        inst_builder.set_debug_callback_user_data_pointer(this);
    }

    auto inst_ret = inst_builder.build();
    if (!inst_ret) {
        return make_error(ErrorCode::RhiError, inst_ret.error().message());
    }
    vkb_instance_ = inst_ret.value();

    if (!desc_.headless) {
        auto surf_ret = desc_.window->create_vulkan_surface(vkb_instance_.instance);
        if (!surf_ret) {
            return std::unexpected(surf_ret.error());
        }
        vk_surface_ = reinterpret_cast<VkSurfaceKHR>(reinterpret_cast<void*>(static_cast<uintptr_t>(*surf_ret)));
    }

    vkb::PhysicalDeviceSelector selector{vkb_instance_};
    if (!desc_.headless) {
        selector.set_surface(vk_surface_);
    }

    VkPhysicalDeviceVulkan13Features vk13_features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    vk13_features.dynamicRendering = VK_TRUE;
    vk13_features.synchronization2 = VK_TRUE;
    // Slang lowers `discard` to OpDemoteToHelperInvocation (alpha-tested materials).
    vk13_features.shaderDemoteToHelperInvocation = VK_TRUE;

    VkPhysicalDeviceVulkan12Features vk12_features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    vk12_features.timelineSemaphore = VK_TRUE;
    vk12_features.bufferDeviceAddress = VK_TRUE;
    vk12_features.hostQueryReset = VK_TRUE;
    vk12_features.descriptorIndexing = VK_TRUE;

    // Slang emits the DrawParameters capability for SV_VertexID/SV_InstanceID.
    VkPhysicalDeviceVulkan11Features vk11_features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
    vk11_features.shaderDrawParameters = VK_TRUE;

    VkPhysicalDeviceFeatures vk10_features{};
    vk10_features.fillModeNonSolid = VK_TRUE;
    vk10_features.samplerAnisotropy = VK_TRUE; // material sampler uses 8x anisotropic filtering

    selector.set_required_features(vk10_features);
    selector.set_required_features_13(vk13_features);
    selector.set_required_features_12(vk12_features);
    selector.set_required_features_11(vk11_features);

    auto phys_ret = selector.select();
    if (!phys_ret) {
        return make_error(ErrorCode::RhiError, phys_ret.error().message());
    }
    vkb::PhysicalDevice phys_device = phys_ret.value();

    // Optional features: enabled one by one only when the device supports them.
    {
        VkPhysicalDeviceFeatures f{};
        f.shaderStorageImageWriteWithoutFormat = VK_TRUE;
        phys_device.enable_features_if_present(f);
        VkPhysicalDeviceFeatures m{};
        m.multiDrawIndirect = VK_TRUE;
        multi_draw_indirect_supported_ = phys_device.enable_features_if_present(m);
        VkPhysicalDeviceFeatures b{};
        b.independentBlend = VK_TRUE;
        caps_.independent_blend_supported = phys_device.enable_features_if_present(b);
        if (desc_.prefer_bc_compression) {
            VkPhysicalDeviceFeatures bc{};
            bc.textureCompressionBC = VK_TRUE; // Terrain.compress_layers
            caps_.bc_compression_supported = phys_device.enable_features_if_present(bc);
        }
    }

    // Phase B1 soak: per-process VRAM usage/budget for resource_stats() (query only).
    memory_budget_supported_ = phys_device.enable_extension_if_present(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);

    // ECR-R01: lets a device loss report the faulting GPU addresses (no rendering effect).
    if (phys_device.enable_extension_if_present(VK_EXT_DEVICE_FAULT_EXTENSION_NAME)) {
        VkPhysicalDeviceFaultFeaturesEXT fault_feat{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_EXT};
        fault_feat.deviceFault = VK_TRUE;
        device_fault_supported_ = phys_device.enable_extension_features_if_present(fault_feat);
    }

    // Phase G4-a: VK_NV_memory_decompression (GDeflate 1.0 hardware path); also note VK_EXT_memory_decompression.
#ifdef VK_EXT_MEMORY_DECOMPRESSION_EXTENSION_NAME
    caps_.memory_decompression_ext_available =
        phys_device.is_extension_present(VK_EXT_MEMORY_DECOMPRESSION_EXTENSION_NAME);
#endif
    bool nv_mem_decomp_enabled = false;
    if (desc_.prefer_memory_decompression &&
        phys_device.enable_extension_if_present(VK_NV_MEMORY_DECOMPRESSION_EXTENSION_NAME)) {
        VkPhysicalDeviceMemoryDecompressionFeaturesNV decomp_feat{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_DECOMPRESSION_FEATURES_NV};
        decomp_feat.memoryDecompression = VK_TRUE;
        nv_mem_decomp_enabled = phys_device.enable_extension_features_if_present(decomp_feat);
    }
    if (gpu_diag_) gpu_diag_->enable_device_extensions(phys_device);

    if (desc_.prefer_mesh_shaders) {
        if (phys_device.enable_extension_if_present(VK_EXT_MESH_SHADER_EXTENSION_NAME)) {
            VkPhysicalDeviceMeshShaderFeaturesEXT mesh_feat{
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT};
            mesh_feat.meshShader = VK_TRUE;
            mesh_feat.taskShader = VK_TRUE;
            caps_.mesh_shaders_supported = phys_device.enable_extension_features_if_present(mesh_feat);
        }
    }
    caps_.vendor_id = phys_device.properties.vendorID;
    caps_.integrated_gpu = phys_device.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
    const bool emulated_rt = is_emulated_ray_tracing(caps_.vendor_id, phys_device.name);
    caps_.ray_query_emulated = emulated_rt && phys_device.is_extension_present(VK_KHR_RAY_QUERY_EXTENSION_NAME);
    if (desc_.prefer_ray_query && (!emulated_rt || desc_.allow_emulated_ray_query)) {
        if (phys_device.is_extension_present(VK_KHR_RAY_QUERY_EXTENSION_NAME) &&
            phys_device.is_extension_present(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) &&
            phys_device.is_extension_present(VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME) &&
            phys_device.is_extension_present(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME)) {
            phys_device.enable_extension_if_present(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
            phys_device.enable_extension_if_present(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME);
            phys_device.enable_extension_if_present(VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME);
            phys_device.enable_extension_if_present(VK_KHR_RAY_QUERY_EXTENSION_NAME);

            VkPhysicalDeviceAccelerationStructureFeaturesKHR as_feat{
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR};
            as_feat.accelerationStructure = VK_TRUE;
            VkPhysicalDeviceRayTracingPipelineFeaturesKHR rt_pipe_feat{
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR};
            rt_pipe_feat.rayTracingPipeline = VK_TRUE;
            VkPhysicalDeviceRayQueryFeaturesKHR rq_feat{
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
            rq_feat.rayQuery = VK_TRUE;

            caps_.ray_query_supported =
                phys_device.enable_extension_features_if_present(as_feat) &&
                phys_device.enable_extension_features_if_present(rt_pipe_feat) &&
                phys_device.enable_extension_features_if_present(rq_feat);
        }
    }

    caps_.adapter_name = phys_device.name;
    caps_.backend = BackendKind::Vulkan;
    caps_.bindless_supported = true;
    vk_physical_device_ = phys_device.physical_device;
    min_ubo_offset_alignment_ = std::max<u64>(
        1, phys_device.properties.limits.minUniformBufferOffsetAlignment);
    max_texture_array_layers_ = std::max<u32>(1, phys_device.properties.limits.maxImageArrayLayers);
    max_constant_buffer_range_ =
        std::clamp<u64>(phys_device.properties.limits.maxUniformBufferRange, 256ull, kMaxConstantBufferRange);

    for (u32 i = 0; i < phys_device.memory_properties.memoryHeapCount; ++i) {
        if (phys_device.memory_properties.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
            caps_.dedicated_vram_bytes += phys_device.memory_properties.memoryHeaps[i].size;
        }
    }

    vkb::DeviceBuilder device_builder{phys_device};
    auto dev_ret = device_builder.build();
    if (!dev_ret) {
        return make_error(ErrorCode::RhiError, dev_ret.error().message());
    }
    vkb_device_ = dev_ret.value();

    VULKAN_HPP_DEFAULT_DISPATCHER.init(
        vkb_instance_.instance,
        vkb_instance_.fp_vkGetInstanceProcAddr,
        vkb_device_.device,
        vkb_device_.fp_vkGetDeviceProcAddr);

    if (nv_mem_decomp_enabled) {
        VkPhysicalDeviceMemoryDecompressionPropertiesNV decomp_props{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_DECOMPRESSION_PROPERTIES_NV};
        VkPhysicalDeviceProperties2 props2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        props2.pNext = &decomp_props;
        vkGetPhysicalDeviceProperties2(vk_physical_device_, &props2);
        vk_cmd_decompress_memory_nv_ = reinterpret_cast<PFN_vkCmdDecompressMemoryNV>(
            vkb_device_.fp_vkGetDeviceProcAddr(vkb_device_.device, "vkCmdDecompressMemoryNV"));
        const bool has_gdeflate =
            (decomp_props.decompressionMethods & VK_MEMORY_DECOMPRESSION_METHOD_GDEFLATE_1_0_BIT_NV) != 0;
        caps_.memory_decompression_gdeflate_supported = has_gdeflate && (vk_cmd_decompress_memory_nv_ != nullptr);
        caps_.max_decompression_indirect_count = decomp_props.maxDecompressionIndirectCount;
    }
    // Before any buffer or image exists, so no address binding is missed.
    if (gpu_diag_) gpu_diag_->start(vkb_instance_.instance, phys_device.physical_device, vkb_device_.device);

    message_callback_ = std::make_unique<NvrhiMessageCallback>(*this);

    nvrhi::vulkan::DeviceDesc nvrhi_desc;
    nvrhi_desc.errorCB = message_callback_.get();
    nvrhi_desc.instance = vkb_instance_.instance;
    nvrhi_desc.physicalDevice = phys_device.physical_device;
    nvrhi_desc.device = vkb_device_.device;

    auto gq = vkb_device_.get_queue(vkb::QueueType::graphics);
    auto gq_idx = vkb_device_.get_queue_index(vkb::QueueType::graphics);
    if (!gq.has_value() || !gq_idx.has_value()) {
        return make_error(ErrorCode::RhiError, "Failed to retrieve Vulkan graphics queue.");
    }
    graphics_queue_ = gq.value();
    graphics_queue_index_ = gq_idx.value();
    nvrhi_desc.graphicsQueue = graphics_queue_;
    nvrhi_desc.graphicsQueueIndex = static_cast<int>(graphics_queue_index_);

    if (desc_.headless) {
        present_queue_ = graphics_queue_;
        present_queue_index_ = graphics_queue_index_;
    } else {
        auto pq = vkb_device_.get_queue(vkb::QueueType::present);
        auto pq_idx = vkb_device_.get_queue_index(vkb::QueueType::present);
        if (!pq.has_value() || !pq_idx.has_value()) {
            return make_error(ErrorCode::RhiError, "Failed to retrieve Vulkan present queue.");
        }
        present_queue_ = pq.value();
        present_queue_index_ = pq_idx.value();
    }

    auto tq = vkb_device_.get_queue(vkb::QueueType::transfer);
    auto tq_idx = vkb_device_.get_queue_index(vkb::QueueType::transfer);
    nvrhi_desc.transferQueue = tq.has_value() ? tq.value() : VK_NULL_HANDLE;
    nvrhi_desc.transferQueueIndex = tq_idx.has_value() ? static_cast<int>(tq_idx.value()) : -1;

    auto cq = vkb_device_.get_queue(vkb::QueueType::compute);
    auto cq_idx = vkb_device_.get_queue_index(vkb::QueueType::compute);
    nvrhi_desc.computeQueue = cq.has_value() ? cq.value() : VK_NULL_HANDLE;
    nvrhi_desc.computeQueueIndex = cq_idx.has_value() ? static_cast<int>(cq_idx.value()) : -1;

    nvrhi_desc.bufferDeviceAddressSupported = true;

    std::vector<std::string> dev_ext_strings = phys_device.get_extensions();
    std::vector<const char*> dev_ext_ptrs;
    dev_ext_ptrs.reserve(dev_ext_strings.size());
    for (const auto& s : dev_ext_strings) {
        dev_ext_ptrs.push_back(s.c_str());
    }
    nvrhi_desc.deviceExtensions = dev_ext_ptrs.data();
    nvrhi_desc.numDeviceExtensions = dev_ext_ptrs.size();

    // Phase B2: feed the pipeline cache saved by the previous run (see rhi_pipeline_cache_vk.hpp).
    std::vector<u8> pipeline_cache_initial;
    if (!desc_.pipeline_cache_dir.empty()) {
        pipeline_cache_file_ = detail::pipeline_cache_file(desc_.pipeline_cache_dir, phys_device.properties);
        std::string note;
        pipeline_cache_initial = detail::load_pipeline_cache_file(pipeline_cache_file_, phys_device.properties, note);
        if (pipeline_cache_initial.empty() && !note.empty()) {
            log_info("Pipeline cache: " + note + " (" + pipeline_cache_file_.string() + ")");
        }
    }
    nvrhi::vulkan::DeviceHandle raw_device;
    {
        const detail::PipelineCacheCreateHook hook(pipeline_cache_initial);
        raw_device = nvrhi::vulkan::createDevice(nvrhi_desc);
        vk_pipeline_cache_ = hook.created();
        pipeline_cache_initial_bytes_ = hook.initial_data_accepted() ? pipeline_cache_initial.size() : 0;
    }
    if (!raw_device) {
        return make_error(ErrorCode::RhiError, "Failed to create NVRHI Vulkan device.");
    }

    vk_nvrhi_device_ = raw_device;
    if (desc_.enable_validation) {
        nvrhi_device_ = nvrhi::validation::createValidationLayer(raw_device);
    } else {
        nvrhi_device_ = raw_device;
    }

    // Report only what NVRHI actually enabled from the passed deviceExtensions.
    caps_.mesh_shaders_supported = caps_.mesh_shaders_supported &&
        nvrhi_device_->queryFeatureSupport(nvrhi::Feature::Meshlets);
    caps_.ray_query_supported = caps_.ray_query_supported &&
        nvrhi_device_->queryFeatureSupport(nvrhi::Feature::RayQuery);

    if (!desc_.headless) {
        if (auto swap_res = create_swapchain_resources(); !swap_res) {
            return std::unexpected(swap_res.error());
        }
    }

    return {};
}

Result<TextureHandle> RhiDeviceVk::create_texture(const TextureDesc& desc) {
    if (desc.width == 0 || desc.height == 0 || desc.depth == 0 || desc.mip_levels == 0 ||
        desc.array_size == 0 || desc.format == Format::Unknown) {
        return make_error(ErrorCode::InvalidArgument, "Invalid texture dimensions or format.");
    }
    if (desc.depth > 1 && desc.array_size > 1) {
        return make_error(ErrorCode::InvalidArgument, "3D textures cannot have array_size > 1.");
    }
    if (desc.is_cubemap && (desc.depth != 1 || desc.array_size < 6 || (desc.array_size % 6) != 0)) {
        return make_error(ErrorCode::InvalidArgument,
                          "Cubemap textures require depth == 1 and array_size a multiple of 6.");
    }

    if (format_block_bytes(desc.format) != 0u && !caps_.bc_compression_supported) {
        return make_error(ErrorCode::UnsupportedFeature, "BC texture formats are not supported by this device.");
    }
    const nvrhi::Format nvrhi_format = to_nvrhi_format(desc.format);
    if (nvrhi_format == nvrhi::Format::UNKNOWN) {
        return make_error(ErrorCode::InvalidArgument, "Unsupported texture format.");
    }

    nvrhi::TextureDesc nvrhi_desc;
    nvrhi_desc.width = desc.width;
    nvrhi_desc.height = desc.height;
    nvrhi_desc.depth = desc.depth;
    nvrhi_desc.arraySize = desc.array_size;
    nvrhi_desc.mipLevels = desc.mip_levels;
    nvrhi_desc.format = nvrhi_format;
    nvrhi_desc.isShaderResource = true;
    nvrhi_desc.isRenderTarget = desc.render_target;
    nvrhi_desc.isUAV = desc.uav;
    nvrhi_desc.debugName = desc.debug_name;

    if (desc.depth > 1) {
        nvrhi_desc.dimension = nvrhi::TextureDimension::Texture3D;
    } else if (desc.is_cubemap) {
        nvrhi_desc.dimension = (desc.array_size > 6) ? nvrhi::TextureDimension::TextureCubeArray
                                                     : nvrhi::TextureDimension::TextureCube;
    } else if (desc.array_size > 1) {
        nvrhi_desc.dimension = nvrhi::TextureDimension::Texture2DArray;
    } else {
        nvrhi_desc.dimension = nvrhi::TextureDimension::Texture2D;
    }

    const bool is_depth = is_depth_format(desc.format);
    if (is_depth) {
        nvrhi_desc.isRenderTarget = true;
        nvrhi_desc.initialState = nvrhi::ResourceStates::DepthWrite;
    } else if (desc.render_target) {
        nvrhi_desc.initialState = nvrhi::ResourceStates::RenderTarget;
    } else if (desc.uav) {
        nvrhi_desc.initialState = nvrhi::ResourceStates::UnorderedAccess;
    } else {
        nvrhi_desc.initialState = nvrhi::ResourceStates::ShaderResource;
    }
    nvrhi_desc.keepInitialState = true;

    nvrhi::TextureHandle tex = nvrhi_device_->createTexture(nvrhi_desc);
    if (!tex) {
        return make_error(ErrorCode::RhiError, "Failed to create NVRHI texture.");
    }
    if (gpu_diag_) {
        gpu_diag_->note_object(tex->getNativeObject(nvrhi::ObjectTypes::VK_Image).integer, desc.debug_name);
    }
    return textures_.allocate(InternalTexture{
        .texture = tex,
        .desc = desc,
        .initial_state = nvrhi_desc.initialState,
        .memory_bytes = nvrhi_device_->getTextureMemoryRequirements(tex).size,
    });
}

Result<BufferHandle> RhiDeviceVk::create_buffer(const BufferDesc& desc) {
    if (desc.size_bytes == 0) {
        return make_error(ErrorCode::InvalidArgument, "Buffer size must be non-zero.");
    }

    if (desc.uniform_buffer && desc.storage_buffer) {
        // Graphics pipelines read constant buffers from a CPU shadow; UAV writes would bypass it.
        return make_error(ErrorCode::InvalidArgument,
                          "A buffer cannot be both a uniform buffer and a storage buffer.");
    }
    const u64 align = desc.uniform_buffer ? 16ull : 4ull;
    if (desc.size_bytes > std::numeric_limits<u64>::max() - (align - 1)) {
        return make_error(ErrorCode::InvalidArgument, "Buffer size overflows aligned allocation.");
    }

    nvrhi::BufferDesc nvrhi_desc;
    nvrhi_desc.byteSize = (desc.size_bytes + (align - 1)) & ~(align - 1);
    nvrhi_desc.isVertexBuffer = desc.vertex_buffer;
    nvrhi_desc.isIndexBuffer = desc.index_buffer;
    nvrhi_desc.isConstantBuffer = desc.uniform_buffer;
    nvrhi_desc.canHaveRawViews = desc.storage_buffer;
    nvrhi_desc.canHaveUAVs = desc.storage_buffer;
    nvrhi_desc.isDrawIndirectArgs = desc.indirect_buffer;
    // Without the extension the usage flag is invalid (VUID-VkBufferCreateInfo-None-09499).
    nvrhi_desc.isAccelStructBuildInput = desc.accel_struct_build_input && caps_.ray_query_supported;
    nvrhi_desc.cpuAccess = desc.cpu_readable ? nvrhi::CpuAccessMode::Read : nvrhi::CpuAccessMode::None;
    nvrhi_desc.debugName = desc.debug_name;
    nvrhi_desc.initialState =
        desc.uniform_buffer ? nvrhi::ResourceStates::ConstantBuffer : nvrhi::ResourceStates::Common;
    nvrhi_desc.keepInitialState = true;

    nvrhi::BufferHandle buf = nvrhi_device_->createBuffer(nvrhi_desc);
    if (!buf) {
        return make_error(ErrorCode::RhiError, "Failed to create NVRHI buffer.");
    }
    if (gpu_diag_) {
        gpu_diag_->note_object(buf->getNativeObject(nvrhi::ObjectTypes::VK_Buffer).integer, desc.debug_name);
    }
    return buffers_.allocate(InternalBuffer{
        .buffer = buf,
        .desc = desc,
        .cpu_shadow = desc.uniform_buffer ? std::make_shared<std::vector<u8>>(nvrhi_desc.byteSize, u8{0})
                                          : nullptr,
    });
}

Result<ShaderHandle> RhiDeviceVk::create_shader(const ShaderDesc& desc) {
    auto shader = build_shader(desc);
    if (!shader) {
        return std::unexpected(shader.error());
    }
    const std::scoped_lock lock(shader_pools_mutex_);
    return shaders_.allocate(InternalShader{.shader = std::move(*shader), .desc = desc});
}

Result<nvrhi::ShaderHandle> RhiDeviceVk::build_shader(const ShaderDesc& desc) {
    if (desc.spirv.empty()) {
        return make_error(ErrorCode::InvalidArgument, "Shader SPIR-V payload cannot be empty.");
    }

    nvrhi::ShaderDesc nvrhi_desc;
    switch (desc.stage) {
    case ShaderStage::Vertex:
        nvrhi_desc.shaderType = nvrhi::ShaderType::Vertex;
        break;
    case ShaderStage::Fragment:
        nvrhi_desc.shaderType = nvrhi::ShaderType::Pixel;
        break;
    case ShaderStage::Compute:
        nvrhi_desc.shaderType = nvrhi::ShaderType::Compute;
        break;
    case ShaderStage::Mesh:
        nvrhi_desc.shaderType = nvrhi::ShaderType::Mesh;
        break;
    case ShaderStage::Task:
        nvrhi_desc.shaderType = nvrhi::ShaderType::Amplification;
        break;
    default:
        return make_error(ErrorCode::InvalidArgument, "Unsupported shader stage.");
    }
    nvrhi_desc.entryName = desc.entry_point;
    nvrhi_desc.debugName = desc.debug_name;

    nvrhi::ShaderHandle shader = nvrhi_device_->createShader(
        nvrhi_desc, desc.spirv.data(), desc.spirv.size());
    if (!shader) {
        return make_error(ErrorCode::RhiError, "Failed to create NVRHI shader.");
    }
    return shader;
}

Result<PipelineHandle> RhiDeviceVk::create_graphics_pipeline(const GraphicsPipelineDesc& desc) {
    const auto* vs = shaders_.get(desc.vertex_shader);
    if (!vs || !vs->shader) {
        return make_error(ErrorCode::InvalidArgument, "Invalid vertex shader handle for pipeline.");
    }
    const auto* fs = shaders_.get(desc.fragment_shader);
    if (!fs || !fs->shader) {
        return make_error(ErrorCode::InvalidArgument, "Invalid fragment shader handle for pipeline.");
    }
    auto pipeline = build_graphics(desc, vs->shader, fs->shader);
    if (!pipeline) {
        return std::unexpected(pipeline.error());
    }
    const std::scoped_lock lock(shader_pools_mutex_);
    return pipelines_.allocate(std::move(*pipeline));
}

Result<nvrhi::ShaderHandle> RhiDeviceVk::orthographic_module(ShaderHandle handle) {
    ShaderDesc desc;
    {
        const std::scoped_lock lock(shader_pools_mutex_);
        const InternalShader* s = shaders_.get(handle);
        if (!s) return nvrhi::ShaderHandle{}; // the pass released its module: no variant
        if (s->orthographic_resolved || !s->desc.orthographic) return s->orthographic;
        desc = s->desc;
    }
    auto spirv = desc.orthographic(); // compiles outside the lock
    if (!spirv) return std::unexpected(spirv.error());
    nvrhi::ShaderHandle module;
    if (!spirv->empty()) {
        desc.spirv = std::move(*spirv);
        desc.debug_name += "_ortho";
        auto built = build_shader(desc);
        if (!built) return built;
        module = std::move(*built);
    }
    const std::scoped_lock lock(shader_pools_mutex_);
    if (InternalShader* s = shaders_.get(handle)) {
        s->orthographic_resolved = true;
        s->orthographic = module;
    }
    return module;
}

Result<nvrhi::IGraphicsPipeline*> RhiDeviceVk::graphics_twin(PipelineHandle handle, bool wireframe, bool orthographic) {
    InternalPipeline* p = pipelines_.get(handle);
    if (!p) return make_error(ErrorCode::InvalidArgument, "Invalid pipeline handle.");
    wireframe = wireframe && !p->desc.wireframe;
    const usize index = (wireframe ? kTwinWireframe : 0u) | (orthographic ? kTwinOrthographic : 0u);
    if (index == 0u) return p->pipeline.Get();
    if (p->twins[index]) return p->twins[index].Get();

    GraphicsPipelineDesc desc = p->desc;
    nvrhi::ShaderHandle vs, fs;
    bool differs = wireframe;
    if (orthographic) {
        auto v = orthographic_module(desc.vertex_shader);
        if (!v) return std::unexpected(v.error());
        auto f = orthographic_module(desc.fragment_shader);
        if (!f) return std::unexpected(f.error());
        vs = *v;
        fs = *f;
        differs = differs || vs || fs;
    }
    nvrhi::GraphicsPipelineHandle twin = p->pipeline;
    if (differs) {
        const auto* base_vs = shaders_.get(desc.vertex_shader);
        const auto* base_fs = shaders_.get(desc.fragment_shader);
        if (!base_vs || !base_fs) return make_error(ErrorCode::InvalidArgument, "Pipeline variant: the pipeline's shaders are gone.");
        if (!vs) vs = base_vs->shader;
        if (!fs) fs = base_fs->shader;
        desc.wireframe = desc.wireframe || wireframe;
        auto built = build_graphics(desc, vs, fs, &p->binding_layouts); // same sets fit both
        if (!built) return std::unexpected(built.error());
        twin = std::move(built->pipeline);
    }
    p->twins[index] = twin;
    return p->twins[index].Get();
}

Result<nvrhi::IComputePipeline*> RhiDeviceVk::orthographic_twin(ComputePipelineHandle handle) {
    InternalComputePipeline* p = compute_pipelines_.get(handle);
    if (!p) return make_error(ErrorCode::InvalidArgument, "Invalid compute pipeline handle.");
    if (!p->orthographic_twin) {
        auto cs = orthographic_module(p->desc.compute_shader);
        if (!cs) return std::unexpected(cs.error());
        nvrhi::ComputePipelineHandle twin = p->pipeline;
        if (*cs) {
            auto built = build_compute(p->desc, *cs, &p->binding_layouts);
            if (!built) return std::unexpected(built.error());
            twin = std::move(built->pipeline);
        }
        p->orthographic_twin = twin;
    }
    return p->orthographic_twin.Get();
}

Result<InternalPipeline> RhiDeviceVk::build_graphics(const GraphicsPipelineDesc& desc, nvrhi::IShader* vs,
                                                     nvrhi::IShader* fs,
                                                     const std::vector<BindingSetLayoutInfo>* layouts) {
    if (desc.color_formats.empty() && desc.depth_format == Format::Unknown) {
        return make_error(ErrorCode::InvalidArgument,
                          "Graphics pipeline requires at least one color or depth format.");
    }

    nvrhi::FramebufferInfo fb_info;
    for (const auto& fmt : desc.color_formats) {
        const nvrhi::Format nf = to_nvrhi_format(fmt);
        if (nf == nvrhi::Format::UNKNOWN || is_depth_format(fmt)) {
            return make_error(ErrorCode::InvalidArgument, "Invalid pipeline color target format.");
        }
        fb_info.addColorFormat(nf);
    }
    if (desc.depth_format != Format::Unknown) {
        if (!is_depth_format(desc.depth_format)) {
            return make_error(ErrorCode::InvalidArgument, "Invalid pipeline depth format.");
        }
        fb_info.setDepthFormat(to_nvrhi_format(desc.depth_format));
    }

    nvrhi::GraphicsPipelineDesc nvrhi_desc;
    nvrhi_desc.VS = vs;
    nvrhi_desc.PS = fs;

    if (!desc.vertex_attributes.empty()) {
        std::vector<nvrhi::VertexAttributeDesc> attribs;
        attribs.reserve(desc.vertex_attributes.size());
        for (const auto& attr : desc.vertex_attributes) {
            nvrhi::VertexAttributeDesc vad;
            vad.name = attr.semantic_name;
            vad.format = to_nvrhi_format(attr.format);
            vad.offset = attr.offset_bytes;
            vad.bufferIndex = attr.buffer_slot;
            vad.elementStride = desc.vertex_stride_bytes;
            attribs.push_back(vad);
        }
        nvrhi_desc.inputLayout = nvrhi_device_->createInputLayout(
            attribs.data(), static_cast<uint32_t>(attribs.size()));
    }

    nvrhi_desc.renderState.rasterState.fillMode =
        desc.wireframe ? nvrhi::RasterFillMode::Wireframe : nvrhi::RasterFillMode::Solid;
    nvrhi_desc.renderState.rasterState.cullMode =
        desc.cull_front ? nvrhi::RasterCullMode::Front
                        : (desc.cull_back ? nvrhi::RasterCullMode::Back : nvrhi::RasterCullMode::None);
    nvrhi_desc.renderState.rasterState.depthBias = desc.depth_bias;
    nvrhi_desc.renderState.rasterState.slopeScaledDepthBias = desc.slope_scaled_depth_bias;

    if (desc.blend_enable) {
        using F = nvrhi::BlendFactor;
        struct Factors {
            F src, dst, src_a, dst_a;
            nvrhi::BlendOp op = nvrhi::BlendOp::Add;
        };
        const Factors f = [&]() -> Factors {
            switch (desc.blend_equation) {
            case BlendEquation::Additive:
                return {F::SrcAlpha, F::One, F::Zero, F::One};
            case BlendEquation::Premultiplied:
                return {F::One, F::InvSrcAlpha, F::One, F::InvSrcAlpha};
            case BlendEquation::Add:
                return {F::One, F::One, F::One, F::One};
            case BlendEquation::Min:
                return {F::One, F::One, F::One, F::One, nvrhi::BlendOp::Min};
            case BlendEquation::Max:
                return {F::One, F::One, F::One, F::One, nvrhi::BlendOp::Max};
            case BlendEquation::AlphaFade:
                return {F::SrcAlpha, F::InvSrcAlpha, F::Zero, F::InvSrcAlpha};
            case BlendEquation::Modulate2x:
                return {F::DstColor, F::SrcColor, F::DstAlpha, F::SrcAlpha};
            case BlendEquation::Alpha:
            default:
                return {F::SrcAlpha, F::InvSrcAlpha, F::One, F::InvSrcAlpha};
            }
        }();
        for (size_t i = 0; i < desc.color_formats.size(); ++i) {
            nvrhi_desc.renderState.blendState.targets[i]
                .setBlendEnable(true)
                .setSrcBlend(f.src)
                .setDestBlend(f.dst)
                .setSrcBlendAlpha(f.src_a)
                .setDestBlendAlpha(f.dst_a)
                .setBlendOp(f.op);
        }
    }
    if (!caps_.independent_blend_supported) {
        for (size_t i = 1; i < desc.color_write_masks.size() && i < desc.color_formats.size(); ++i) {
            if (desc.color_write_masks[i] != desc.color_write_masks[0]) {
                return make_error(ErrorCode::UnsupportedFeature,
                                  "Per-target color write masks need the independentBlend device feature.");
            }
        }
    }
    for (size_t i = 0; i < desc.color_write_masks.size() && i < desc.color_formats.size(); ++i) {
        nvrhi_desc.renderState.blendState.targets[i].setColorWriteMask(
            static_cast<nvrhi::ColorMask>(desc.color_write_masks[i] & kColorWriteAll));
    }

    if (desc.depth_format != Format::Unknown) {
        nvrhi_desc.renderState.depthStencilState.depthTestEnable = desc.depth_test;
        nvrhi_desc.renderState.depthStencilState.depthWriteEnable = desc.depth_write;
        nvrhi_desc.renderState.depthStencilState.depthFunc =
            to_nvrhi_compare_func(desc.depth_compare);
    } else {
        nvrhi_desc.renderState.depthStencilState.depthTestEnable = false;
        nvrhi_desc.renderState.depthStencilState.depthWriteEnable = false;
    }

    auto layouts_res = layouts != nullptr ? Result<std::vector<BindingSetLayoutInfo>>(*layouts)
                                          : build_binding_layouts(nvrhi_device_.Get(), desc.bindings, true);
    if (!layouts_res) {
        return std::unexpected(layouts_res.error());
    }
    for (const auto& info : *layouts_res) {
        nvrhi_desc.addBindingLayout(info.layout);
    }

    const PipelineCreateTimer timer(*this);
    nvrhi::GraphicsPipelineHandle pipeline =
        nvrhi_device_->createGraphicsPipeline(nvrhi_desc, fb_info);
    if (!pipeline) {
        return make_error(ErrorCode::RhiError, "Failed to create NVRHI graphics pipeline.");
    }
    return InternalPipeline{
        .pipeline = std::move(pipeline),
        .binding_layouts = std::move(*layouts_res),
        .desc = desc,
    };
}

Result<SamplerHandle> RhiDeviceVk::create_sampler(const SamplerDesc& desc) {
    nvrhi::SamplerDesc sd;
    sd.setMinFilter(desc.min_filter == FilterMode::Linear)
        .setMagFilter(desc.mag_filter == FilterMode::Linear)
        .setMipFilter(desc.mip_filter == FilterMode::Linear)
        .setAddressU(to_nvrhi_address_mode(desc.address_u))
        .setAddressV(to_nvrhi_address_mode(desc.address_v))
        .setAddressW(to_nvrhi_address_mode(desc.address_w))
        .setMaxAnisotropy(std::max(1.0f, desc.max_anisotropy))
        .setReductionType(desc.comparison_enable ? nvrhi::SamplerReductionType::Comparison
                                                 : nvrhi::SamplerReductionType::Standard);

    nvrhi::SamplerHandle sampler = nvrhi_device_->createSampler(sd);
    if (!sampler) {
        return make_error(ErrorCode::RhiError, "Failed to create NVRHI sampler.");
    }
    return samplers_.allocate(InternalSampler{.sampler = std::move(sampler), .desc = desc});
}

Result<ComputePipelineHandle> RhiDeviceVk::create_compute_pipeline(
    const ComputePipelineDesc& desc) {
    const auto* cs = shaders_.get(desc.compute_shader);
    if (!cs || !cs->shader) {
        return make_error(ErrorCode::InvalidArgument, "Invalid compute shader handle.");
    }
    if (cs->desc.stage != ShaderStage::Compute) {
        return make_error(ErrorCode::InvalidArgument,
                          "Shader provided to create_compute_pipeline is not a compute shader.");
    }
    auto pipeline = build_compute(desc, cs->shader);
    if (!pipeline) {
        return std::unexpected(pipeline.error());
    }
    journal_compute_pipeline(cs->desc, desc);
    const std::scoped_lock lock(shader_pools_mutex_);
    return compute_pipelines_.allocate(std::move(*pipeline));
}

Result<InternalComputePipeline> RhiDeviceVk::build_compute(const ComputePipelineDesc& desc, nvrhi::IShader* cs,
                                                           const std::vector<BindingSetLayoutInfo>* layouts) {

    auto layouts_res = layouts != nullptr ? Result<std::vector<BindingSetLayoutInfo>>(*layouts)
                                          : build_binding_layouts(nvrhi_device_.Get(), desc.bindings,
                                                                  /*allow_volatile_cbs=*/false);
    if (!layouts_res) {
        return std::unexpected(layouts_res.error());
    }

    nvrhi::ComputePipelineDesc nvrhi_desc;
    nvrhi_desc.setComputeShader(cs);
    for (const auto& info : *layouts_res) {
        nvrhi_desc.addBindingLayout(info.layout);
    }

    const PipelineCreateTimer timer(*this);
    nvrhi::ComputePipelineHandle pipeline = nvrhi_device_->createComputePipeline(nvrhi_desc);
    if (!pipeline) {
        return make_error(ErrorCode::RhiError, "Failed to create NVRHI compute pipeline.");
    }
    return InternalComputePipeline{
        .pipeline = std::move(pipeline),
        .binding_layouts = std::move(*layouts_res),
        .desc = desc,
    };
}

void RhiDeviceVk::destroy_texture(TextureHandle handle) {
    textures_.free(handle);
}

void RhiDeviceVk::destroy_buffer(BufferHandle handle) {
    buffers_.free(handle);
}

void RhiDeviceVk::destroy_shader(ShaderHandle handle) {
    const std::scoped_lock lock(shader_pools_mutex_);
    shaders_.free(handle);
}

void RhiDeviceVk::destroy_pipeline(PipelineHandle handle) {
    const std::scoped_lock lock(shader_pools_mutex_);
    pipelines_.free(handle);
}

void RhiDeviceVk::destroy_sampler(SamplerHandle handle) {
    samplers_.free(handle);
}

void RhiDeviceVk::destroy_compute_pipeline(ComputePipelineHandle handle) {
    const std::scoped_lock lock(shader_pools_mutex_);
    compute_pipelines_.free(handle);
}

Result<void> RhiDeviceVk::upload_buffer(BufferHandle handle,
                                        std::span<const u8> data,
                                        u64 dst_offset_bytes) {
    const auto* b = buffers_.get(handle);
    if (!b || !b->buffer) {
        return make_error(ErrorCode::InvalidArgument, "Invalid buffer handle for upload.");
    }
    if (dst_offset_bytes > b->desc.size_bytes ||
        data.size() > b->desc.size_bytes - dst_offset_bytes) {
        return make_error(ErrorCode::InvalidArgument, "Buffer upload range exceeds buffer bounds.");
    }
    if (data.empty()) {
        return {};
    }
    auto upload_list = pending_upload_list();
    if (!upload_list) {
        return std::unexpected(upload_list.error());
    }
    // After the last failure point: the shadow and the GPU copy never disagree.
    if (b->cpu_shadow) {
        std::memcpy(b->cpu_shadow->data() + dst_offset_bytes, data.data(), data.size());
    }
    auto& vk_cmd = **upload_list;
    pending_upload_bytes_ += data.size();
    // NVRHI's inline writeBuffer (<= 64KB at 4-byte aligned offsets) rounds size up to 4 bytes
    // inside vkCmdUpdateBuffer; provide a zero-padded temp buffer to avoid host OOB reads.
    if (data.size() <= 65536 && (dst_offset_bytes & 3u) == 0 && (data.size() & 3u) != 0) {
        const size_t padded_size = (data.size() + 3u) & ~size_t(3u);
        std::vector<u8> padded(padded_size, 0);
        std::memcpy(padded.data(), data.data(), data.size());
        vk_cmd.record_write_buffer(b->buffer, std::move(padded), dst_offset_bytes);
    } else {
        std::vector<u8> copy(data.begin(), data.end());
        vk_cmd.record_write_buffer(b->buffer, std::move(copy), dst_offset_bytes);
    }
    return flush_uploads_if_large();
}

Result<void> RhiDeviceVk::upload_texture(TextureHandle handle,
                                         std::span<const u8> rgba_data,
                                         u32 mip_level) {
    return upload_texture_slice(handle, rgba_data, mip_level, 0);
}

Result<void> RhiDeviceVk::upload_texture_slice(TextureHandle handle,
                                               std::span<const u8> rgba_data,
                                               u32 mip_level,
                                               u32 array_slice) {
    const auto* t = textures_.get(handle);
    if (!t || !t->texture) {
        return make_error(ErrorCode::InvalidArgument, "Invalid texture handle for upload.");
    }
    if (t->desc.format == Format::Unknown || is_depth_format(t->desc.format) ||
        t->desc.width == 0 || t->desc.height == 0) {
        return make_error(ErrorCode::InvalidArgument,
                          "Texture format or dimensions are not supported for upload.");
    }

    if (mip_level >= std::max(1u, t->desc.mip_levels)) {
        return make_error(ErrorCode::InvalidArgument, "Texture upload mip level out of range.");
    }
    if (array_slice >= std::max(1u, t->desc.array_size)) {
        return make_error(ErrorCode::InvalidArgument, "Texture upload array slice out of range.");
    }
    u32 mip_width = std::max(1u, t->desc.width >> mip_level);
    u32 mip_height = std::max(1u, t->desc.height >> mip_level);
    const u32 mip_depth = std::max(1u, t->desc.depth >> mip_level); // 3D: tightly packed slices
    u32 bpp = format_bytes_per_pixel(t->desc.format);
    if (const u32 block = format_block_bytes(t->desc.format); block != 0u) {
        // Block-compressed: one "pixel" per 4x4 block, rows of blocks.
        mip_width = (mip_width + 3u) / 4u;
        mip_height = (mip_height + 3u) / 4u;
        bpp = block;
    }
    if (static_cast<size_t>(mip_width) > std::numeric_limits<size_t>::max() / bpp) {
        return make_error(ErrorCode::InvalidArgument, "Texture row pitch overflows size_t.");
    }
    const size_t row_pitch = static_cast<size_t>(mip_width) * bpp;
    if (row_pitch > std::numeric_limits<size_t>::max() / mip_height) {
        return make_error(ErrorCode::InvalidArgument, "Texture byte size overflows size_t.");
    }
    const size_t slice_bytes = row_pitch * mip_height;
    if (slice_bytes > std::numeric_limits<size_t>::max() / mip_depth) {
        return make_error(ErrorCode::InvalidArgument, "Texture byte size overflows size_t.");
    }
    const size_t expected_bytes = slice_bytes * mip_depth;
    if (rgba_data.size() < expected_bytes) {
        return make_error(ErrorCode::InvalidArgument,
                          "Texture upload payload is smaller than image dimensions.");
    }

    auto upload_list = pending_upload_list();
    if (!upload_list) {
        return std::unexpected(upload_list.error());
    }
    std::vector<u8> copy(rgba_data.begin(), rgba_data.begin() + static_cast<std::ptrdiff_t>(expected_bytes));
    (*upload_list)->record_write_texture(t->texture, std::move(copy), row_pitch, mip_level, array_slice,
                                         mip_depth > 1 ? slice_bytes : 0);
    pending_upload_bytes_ += expected_bytes;
    if (auto r = flush_uploads_if_large(); !r) {
        return r;
    }
    // No idle wait: NVRHI copies the payload into its upload ring at encode time, and later
    // submissions on the same queue are ordered after this copy by NVRHI's state barriers.
    return {};
}

void RhiDeviceVk::recycle_command_list(nvrhi::CommandListHandle list) {
    constexpr usize kMaxIdleCommandLists = 8;
    const std::scoped_lock lock(free_command_lists_mutex_);
    if (list && free_command_lists_.size() < kMaxIdleCommandLists) {
        free_command_lists_.push_back(std::move(list));
    }
}

Result<std::unique_ptr<IRhiCommandList>> RhiDeviceVk::create_command_list() {
    nvrhi::CommandListHandle cmd;
    {
        // Oldest first: its chunks are the most likely to have completed on the GPU.
        const std::scoped_lock lock(free_command_lists_mutex_);
        if (!free_command_lists_.empty()) {
            cmd = std::move(free_command_lists_.front());
            free_command_lists_.erase(free_command_lists_.begin());
        }
    }
    if (!cmd) {
        nvrhi::CommandListParameters params;
        params.queueType = nvrhi::CommandQueue::Graphics;
        cmd = nvrhi_device_->createCommandList(params);
    }
    if (!cmd) {
        return make_error(ErrorCode::RhiError, "Failed to create NVRHI command list.");
    }
    return std::make_unique<RhiCommandListVk>(*this, std::move(cmd));
}

Result<void> RhiDeviceVk::submit(IRhiCommandList& cmd_list) {
    try {
        return submit_impl(static_cast<RhiCommandListVk&>(cmd_list));
    } catch (const vk::DeviceLostError&) {
        report_device_lost("submit");
        throw;
    }
}

Result<void> RhiDeviceVk::submit_impl(RhiCommandListVk& vk_cmd) {
    if (auto r = flush_uploads(); !r) {
        return r;
    }
    if (auto r = submit_command_list(vk_cmd, false); !r) {
        return r;
    }
    // Synchronous contract: wait for this submission (and, queue-ordered, all before it).
    wait_for_submission(last_graphics_submission_id_);
    resolve_timers_up_to(last_graphics_submission_id_);
    sample_completed_epoch();
    nvrhi_device_->runGarbageCollection();
    return {};
}

Result<void> RhiDeviceVk::submit_async(IRhiCommandList& cmd_list) {
    try {
        if (auto r = flush_uploads(); !r) {
            return r;
        }
        return submit_command_list(static_cast<RhiCommandListVk&>(cmd_list), false);
    } catch (const vk::DeviceLostError&) {
        report_device_lost("submit_async");
        throw;
    }
}

Result<RhiCommandListVk*> RhiDeviceVk::pending_upload_list() {
    if (!pending_uploads_) {
        auto cmd = create_command_list();
        if (!cmd) {
            return std::unexpected(cmd.error());
        }
        pending_uploads_ = std::move(*cmd);
        static_cast<RhiCommandListVk*>(pending_uploads_.get())->mark_internal();
        pending_uploads_->begin();
    }
    return static_cast<RhiCommandListVk*>(pending_uploads_.get());
}

Result<void> RhiDeviceVk::flush_uploads() {
    if (!pending_uploads_) {
        return {};
    }
    // Uploads are batched into one command list (they used to be one submit each, ~500 per
    // frame with per-draw constants). Submitting it ahead of the consumer keeps queue order:
    // every upload still lands before the GPU work recorded after it.
    auto cmd = std::move(pending_uploads_);
    // A load-time batch grew large staging chunks: free them with the list.
    constexpr usize kMaxRecycledUploadBytes = 8ull * 1024ull * 1024ull;
    if (pending_upload_bytes_ > kMaxRecycledUploadBytes) {
        static_cast<RhiCommandListVk&>(*cmd).discard_on_destroy();
    }
    pending_upload_bytes_ = 0;
    cmd->end();
    return submit_command_list(static_cast<RhiCommandListVk&>(*cmd), true);
}

nvrhi::BindingSetHandle RhiDeviceVk::get_or_create_binding_set(const nvrhi::BindingSetDesc& desc,
                                                               nvrhi::IBindingLayout* layout) {
    usize key = std::hash<nvrhi::BindingSetDesc>()(desc);
    nvrhi::hash_combine(key, layout);
    for (auto [it, end] = binding_set_cache_.equal_range(key); it != end; ++it) {
        if (it->second.layout.Get() == layout && it->second.desc == desc) {
            it->second.last_used_tick = binding_cache_tick_;
            return it->second.set;
        }
    }
    // NVRHI's own validation wrapper rejects a 2D view of one array slice (ResourceBindingDesc::slice_as_2d),
    // which Vulkan allows. Those sets hold no wrapped resources; the Vulkan layers still check them.
    const bool slice_view = std::ranges::any_of(desc.bindings, [](const nvrhi::BindingSetItem& item) {
        return (item.type == nvrhi::ResourceType::Texture_SRV || item.type == nvrhi::ResourceType::Texture_UAV) &&
               item.dimension == nvrhi::TextureDimension::Texture2D;
    });
    nvrhi::IDevice& creator = slice_view ? static_cast<nvrhi::IDevice&>(*vk_nvrhi_device_) : *nvrhi_device_;
    nvrhi::BindingSetHandle set = creator.createBindingSet(desc, layout);
    if (set) {
        binding_set_cache_.emplace(key, CachedBindingSet{.desc = desc,
                                                         .layout = layout,
                                                         .set = set,
                                                         .last_used_tick = binding_cache_tick_});
    }
    return set;
}

nvrhi::IBuffer* RhiDeviceVk::volatile_constant_buffer(u32 set, u32 binding, u64 size_class, u32 instance) {
    auto& buf = volatile_cbs_[{set, binding, size_class, instance}];
    if (!buf) {
        // ponytail: fixed version budget per instance; a list that needs more spills to the next
        // instance (its binding sets change). Grow the budget if spills show up in normal frames.
        nvrhi::BufferDesc d;
        d.byteSize = size_class;
        d.isConstantBuffer = true;
        d.isVolatile = true;
        d.maxVersions = volatile_versions_per_list(size_class) * kVolatileListsInFlight;
        d.initialState = nvrhi::ResourceStates::ConstantBuffer;
        d.keepInitialState = true;
        d.debugName = "rhi_volatile_cb_s" + std::to_string(set) + "_b" + std::to_string(binding) + "_" +
                      std::to_string(size_class) + "_" + std::to_string(instance);
        buf = nvrhi_device_->createBuffer(d);
    }
    return buf.Get();
}

void RhiDeviceVk::evict_stale_binding_sets() {
    // Ticks are user submits (the player does ~3 per frame). A set the frame keeps drawing is
    // touched every frame; any change to a frame's draw list (streamed cells, HLOD switches)
    // shifts the UBO ring offsets and instance ranges baked into the descriptors, so each draw
    // misses once and creates a set (its own descriptor pool, ~100 KB of driver memory). Keeping
    // misses for 256 ticks held ~20k sets (~2 GB working set) on a streamed island: keep them
    // for about ten frames. Sets also hold references that delay freeing destroyed resources.
    constexpr u64 kEvictAfterTicks = 32;
    if (++binding_cache_tick_ % 16 != 0) {
        return;
    }
    std::erase_if(binding_set_cache_, [&](const auto& entry) {
        return binding_cache_tick_ - entry.second.last_used_tick > kEvictAfterTicks;
    });
}

Result<void> RhiDeviceVk::flush_uploads_if_large() {
    constexpr usize kMaxPendingUploadBytes = 64ull * 1024ull * 1024ull; // bound CPU copies held
    return pending_upload_bytes_ >= kMaxPendingUploadBytes ? flush_uploads() : Result<void>{};
}

Result<void> RhiDeviceVk::submit_command_list(RhiCommandListVk& vk_cmd, bool internal_upload) {
    if (vk_cmd.recorded_error().has_value()) {
        return std::unexpected(*vk_cmd.recorded_error());
    }
    if (!vk_cmd.is_closed()) {
        return make_error(ErrorCode::InvalidArgument,
                          "Command list must be ended before submit.");
    }

    nvrhi::ICommandList* raw_cmd = vk_cmd.nvrhi_command_list();
    if (!raw_cmd) {
        return make_error(ErrorCode::InvalidArgument, "Null command list submitted.");
    }

    if (!internal_upload) {
        // Volatile constant buffer budgets assume at most kVolatileListsInFlight user lists hold
        // versions at once (this one included): wait for the oldest beyond that. NVRHI looks up
        // free versions by the completed id it caches at garbage collection, so refresh it.
        sample_completed_epoch();
        if (user_submission_ids_.size() >= kVolatileListsInFlight) {
            wait_for_submission(user_submission_ids_[user_submission_ids_.size() - kVolatileListsInFlight]);
            nvrhi_device_->runGarbageCollection();
            sample_completed_epoch();
        }
    }
    vk_cmd.encode_to_nvrhi();

    const u64 submission_id = nvrhi_device_->executeCommandLists(&raw_cmd, 1);
    if (submission_id == 0) {
        return make_error(ErrorCode::RhiError, "NVRHI executeCommandLists failed.");
    }
    last_graphics_submission_id_ = submission_id;
    for (const BufferHandle h : vk_cmd.take_copied_buffers()) {
        if (auto* b = buffers_.get(h)) {
            b->last_copy_submission = submission_id;
        }
    }

    // No CPU wait here (submit() adds it; submit_async() does not). Resource lifetimes of
    // in-flight work are held by NVRHI's command buffers. Timer queries are resolved once the
    // submission completes.
    if (!internal_upload && desc_.enable_gpu_timestamps) {
        SubmissionTimers timers{.submission_id = submission_id};
        for (auto& pending : vk_cmd.take_pending_timings()) {
            timers.timings.push_back(GpuPassTiming{
                .pass_name = std::move(pending.pass_name),
                .draw_calls = pending.draw_calls,
                .triangles = pending.triangles,
            });
            timers.queries.push_back(std::move(pending.timer_query));
        }
        if (!timers.timings.empty()) {
            pending_timers_.push_back(std::move(timers));
        }
    }
    if (!internal_upload) {
        user_submission_ids_.push_back(submission_id);
        sample_completed_epoch();
        evict_stale_binding_sets();
    }
    nvrhi_device_->runGarbageCollection(); // recycle command buffers of completed submissions
    return {};
}

bool RhiDeviceVk::wait_idle_checked() {
    if (!nvrhi_device_) {
        return false;
    }
    const bool ok = nvrhi_device_->waitForIdle();
    nvrhi_device_->runGarbageCollection();
    return ok;
}

void RhiDeviceVk::wait_idle() {
    try {
        (void)flush_uploads();
        if (!wait_idle_checked() && nvrhi_device_) report_device_lost("wait_idle");
        sample_completed_epoch();
    } catch (const vk::DeviceLostError&) {
        report_device_lost("wait_idle");
        throw;
    }
}

void RhiDeviceVk::sample_completed_epoch() {
    if (!vk_nvrhi_device_) {
        return;
    }
    if (recording_user_lists_ > 0) {
        // ECR-R01: a wait_idle (BLAS eviction, resource rebuild) or nested submit inside a
        // recording. Advancing now would let the per-epoch upload arenas recycle pages this
        // unsubmitted list already reads (corrupt constants -> GPU hang -> device lost).
        if (deferred_epoch_samples_++ == 0) {
            log_info("RHI: completed-epoch sample deferred while a command list is recording (ECR-R01)");
        }
        return;
    }
    const u64 done = vk_nvrhi_device_->queueGetCompletedInstance(nvrhi::CommandQueue::Graphics);
    usize n = 0;
    while (n < user_submission_ids_.size() && user_submission_ids_[n] <= done) {
        ++n;
    }
    completed_epoch_ += n;
    user_submission_ids_.erase(user_submission_ids_.begin(),
                               user_submission_ids_.begin() + static_cast<std::ptrdiff_t>(n));
}

void RhiDeviceVk::wait_for_submission(u64 submission_id) {
    if (!vk_nvrhi_device_ || submission_id == 0 ||
        completed_submission_count() >= submission_id) {
        return;
    }
    VkSemaphore timeline = vk_nvrhi_device_->getQueueSemaphore(nvrhi::CommandQueue::Graphics);
    VkSemaphoreWaitInfo wait_info{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    wait_info.semaphoreCount = 1;
    wait_info.pSemaphores = &timeline;
    wait_info.pValues = &submission_id;
    if (vkWaitSemaphores(vkb_device_.device, &wait_info, UINT64_MAX) == VK_ERROR_DEVICE_LOST) {
        report_device_lost("wait_for_submission");
    }
}

u64 RhiDeviceVk::timeline_completed_value() const noexcept {
    u64 value = 0;
    if (vk_nvrhi_device_ &&
        vkGetSemaphoreCounterValue(vkb_device_.device, vk_nvrhi_device_->getQueueSemaphore(nvrhi::CommandQueue::Graphics),
                                   &value) != VK_SUCCESS) {
        return 0; // device lost: nothing is known to have completed
    }
    return value;
}

void RhiDeviceVk::resolve_timers_up_to(u64 submission_id) const {
    auto it = pending_timers_.begin();
    for (; it != pending_timers_.end() && it->submission_id <= submission_id; ++it) {
        for (usize i = 0; i < it->timings.size(); ++i) {
            const auto& query = it->queries[i];
            if (query && nvrhi_device_->pollTimerQuery(query)) {
                it->timings[i].gpu_time_ms =
                    static_cast<f64>(nvrhi_device_->getTimerQueryTime(query)) * 1000.0;
            }
        }
        it->queries.clear();
        last_pass_timings_ = it->timings;
        resolved_timers_.push_back(std::move(*it));
    }
    pending_timers_.erase(pending_timers_.begin(), it);
    // Nobody may ever take: keep the backlog bounded.
    constexpr usize kMaxResolved = 64;
    if (resolved_timers_.size() > kMaxResolved) {
        resolved_timers_.erase(resolved_timers_.begin(),
                               resolved_timers_.end() - static_cast<std::ptrdiff_t>(kMaxResolved));
    }
}

std::vector<GpuPassTiming> RhiDeviceVk::last_pass_timings() const {
    if (!pending_timers_.empty()) {
        const_cast<RhiDeviceVk*>(this)->wait_for_submission(pending_timers_.back().submission_id);
        resolve_timers_up_to(pending_timers_.back().submission_id);
    }
    return last_pass_timings_;
}

std::vector<GpuPassTiming> RhiDeviceVk::take_pass_timings(u64 up_to_submission_id) {
    wait_for_submission(up_to_submission_id);
    resolve_timers_up_to(up_to_submission_id);
    std::vector<GpuPassTiming> out;
    auto it = resolved_timers_.begin();
    for (; it != resolved_timers_.end() && it->submission_id <= up_to_submission_id; ++it) {
        out.insert(out.end(), it->timings.begin(), it->timings.end());
    }
    resolved_timers_.erase(resolved_timers_.begin(), it);
    return out;
}

Result<std::unique_ptr<IRhiDevice>> create_rhi_device(const RhiDeviceDesc& desc) {
    auto device = std::make_unique<RhiDeviceVk>(desc);
    auto init_ret = device->initialize();
    if (!init_ret) {
        return std::unexpected(init_ret.error());
    }
    return device;
}

} // namespace yr::rhi
