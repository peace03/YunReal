#define VULKAN_HPP_DISPATCH_LOADER_DYNAMIC 1
#include <vulkan/vulkan.hpp>

VULKAN_HPP_DEFAULT_DISPATCH_LOADER_DYNAMIC_STORAGE

#include "rhi_device_vk.hpp"
#include "rhi_command_list_vk.hpp"
#include "rhi_format_utils.hpp"
#include "yunreal/core/log.hpp"

#include <nvrhi/vulkan.h>
#include <nvrhi/validation.h>

#include <algorithm>
#include <cstring>
#include <map>

namespace yr::rhi {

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
    wait_idle();

    swapchain_textures_.clear();
    textures_.clear();
    buffers_.clear();
    shaders_.clear();
    pipelines_.clear();

    nvrhi_device_ = nullptr;
    message_callback_.reset();

    if (vkb_swapchain_.swapchain != VK_NULL_HANDLE) {
        vkb::destroy_swapchain(vkb_swapchain_);
        vkb_swapchain_ = {};
    }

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

Result<void> RhiDeviceVk::initialize() {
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

    VkPhysicalDeviceVulkan12Features vk12_features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    vk12_features.timelineSemaphore = VK_TRUE;
    vk12_features.bufferDeviceAddress = VK_TRUE;
    vk12_features.hostQueryReset = VK_TRUE;
    vk12_features.descriptorIndexing = VK_TRUE;

    VkPhysicalDeviceFeatures vk10_features{};
    vk10_features.fillModeNonSolid = VK_TRUE;

    selector.set_required_features(vk10_features);
    selector.set_required_features_13(vk13_features);
    selector.set_required_features_12(vk12_features);

    auto phys_ret = selector.select();
    if (!phys_ret) {
        return make_error(ErrorCode::RhiError, phys_ret.error().message());
    }
    vkb::PhysicalDevice phys_device = phys_ret.value();

    if (desc_.prefer_mesh_shaders) {
        if (phys_device.enable_extension_if_present(VK_EXT_MESH_SHADER_EXTENSION_NAME)) {
            VkPhysicalDeviceMeshShaderFeaturesEXT mesh_feat{
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT};
            mesh_feat.meshShader = VK_TRUE;
            mesh_feat.taskShader = VK_TRUE;
            caps_.mesh_shaders_supported = phys_device.enable_extension_features_if_present(mesh_feat);
        }
    }
    if (desc_.prefer_ray_query) {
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

    message_callback_ = std::make_unique<NvrhiMessageCallback>(*this);

    nvrhi::vulkan::DeviceDesc nvrhi_desc;
    nvrhi_desc.errorCB = message_callback_.get();
    nvrhi_desc.instance = vkb_instance_.instance;
    nvrhi_desc.physicalDevice = phys_device.physical_device;
    nvrhi_desc.device = vkb_device_.device;

    auto gq = vkb_device_.get_queue(vkb::QueueType::graphics);
    auto gq_idx = vkb_device_.get_queue_index(vkb::QueueType::graphics);
    nvrhi_desc.graphicsQueue = gq.has_value() ? gq.value() : VK_NULL_HANDLE;
    nvrhi_desc.graphicsQueueIndex = gq_idx.has_value() ? static_cast<int>(gq_idx.value()) : -1;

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

    nvrhi::DeviceHandle raw_device = nvrhi::vulkan::createDevice(nvrhi_desc);
    if (!raw_device) {
        return make_error(ErrorCode::RhiError, "Failed to create NVRHI Vulkan device.");
    }

    if (desc_.enable_validation) {
        nvrhi_device_ = nvrhi::validation::createValidationLayer(raw_device);
    } else {
        nvrhi_device_ = raw_device;
    }

    if (!desc_.headless) {
        vkb::SwapchainBuilder swap_builder{vkb_device_};
        auto swap_ret = swap_builder
            .set_desired_format({VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR})
            .set_desired_present_mode(VK_PRESENT_MODE_FIFO_KHR)
            .build();
        if (!swap_ret) {
            return make_error(ErrorCode::RhiError, swap_ret.error().message());
        }
        vkb_swapchain_ = swap_ret.value();

        auto images_ret = vkb_swapchain_.get_images();
        if (images_ret) {
            for (auto img : images_ret.value()) {
                nvrhi::TextureDesc tex_desc;
                tex_desc.width = vkb_swapchain_.extent.width;
                tex_desc.height = vkb_swapchain_.extent.height;
                tex_desc.format = nvrhi::Format::BGRA8_UNORM;
                tex_desc.isRenderTarget = true;
                tex_desc.debugName = "SwapchainBackbuffer";

                nvrhi::TextureHandle tex = nvrhi_device_->createHandleForNativeTexture(
                    nvrhi::ObjectTypes::VK_Image,
                    nvrhi::Object(reinterpret_cast<uint64_t>(img)),
                    tex_desc);
                TextureDesc yd;
                yd.width = tex_desc.width;
                yd.height = tex_desc.height;
                yd.format = Format::BGRA8_UNORM;
                yd.render_target = true;
                swapchain_textures_.push_back(textures_.allocate(InternalTexture{tex, yd}));
            }
        }
    }

    return {};
}

Result<TextureHandle> RhiDeviceVk::create_texture(const TextureDesc& desc) {
    nvrhi::TextureDesc nvrhi_desc;
    nvrhi_desc.width = desc.width;
    nvrhi_desc.height = desc.height;
    nvrhi_desc.depth = desc.depth;
    nvrhi_desc.mipLevels = desc.mip_levels;
    nvrhi_desc.format = to_nvrhi_format(desc.format);
    nvrhi_desc.isRenderTarget = desc.render_target;
    nvrhi_desc.isUAV = desc.uav;
    nvrhi_desc.debugName = desc.debug_name;
    const bool is_depth = (desc.format == Format::D32_FLOAT || desc.format == Format::D24_UNORM_S8_UINT);
    if (is_depth) {
        nvrhi_desc.isRenderTarget = true;
    }
    nvrhi_desc.initialState =
        is_depth ? nvrhi::ResourceStates::DepthWrite
                 : (desc.render_target ? nvrhi::ResourceStates::RenderTarget : nvrhi::ResourceStates::Common);
    nvrhi_desc.keepInitialState = true;

    nvrhi::TextureHandle tex = nvrhi_device_->createTexture(nvrhi_desc);
    if (!tex) {
        return make_error(ErrorCode::RhiError, "Failed to create NVRHI texture.");
    }
    return textures_.allocate(InternalTexture{.texture = tex, .desc = desc});
}

Result<BufferHandle> RhiDeviceVk::create_buffer(const BufferDesc& desc) {
    nvrhi::BufferDesc nvrhi_desc;
    nvrhi_desc.byteSize = desc.uniform_buffer ? ((desc.size_bytes + 15ull) & ~15ull) : desc.size_bytes;
    nvrhi_desc.isVertexBuffer = desc.vertex_buffer;
    nvrhi_desc.isIndexBuffer = desc.index_buffer;
    nvrhi_desc.isConstantBuffer = desc.uniform_buffer;
    nvrhi_desc.canHaveRawViews = desc.storage_buffer;
    nvrhi_desc.canHaveUAVs = desc.storage_buffer;
    nvrhi_desc.cpuAccess = desc.cpu_readable ? nvrhi::CpuAccessMode::Read : nvrhi::CpuAccessMode::None;
    nvrhi_desc.debugName = desc.debug_name;
    nvrhi_desc.initialState =
        desc.uniform_buffer ? nvrhi::ResourceStates::ConstantBuffer : nvrhi::ResourceStates::Common;
    nvrhi_desc.keepInitialState = true;

    nvrhi::BufferHandle buf = nvrhi_device_->createBuffer(nvrhi_desc);
    if (!buf) {
        return make_error(ErrorCode::RhiError, "Failed to create NVRHI buffer.");
    }
    return buffers_.allocate(InternalBuffer{.buffer = buf, .desc = desc});
}

Result<ShaderHandle> RhiDeviceVk::create_shader(const ShaderDesc& desc) {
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
        nvrhi_desc.shaderType = nvrhi::ShaderType::None;
        break;
    }
    nvrhi_desc.entryName = desc.entry_point;
    nvrhi_desc.debugName = desc.debug_name;

    nvrhi::ShaderHandle shader = nvrhi_device_->createShader(
        nvrhi_desc, desc.spirv.data(), desc.spirv.size());
    if (!shader) {
        return make_error(ErrorCode::RhiError, "Failed to create NVRHI shader.");
    }
    return shaders_.allocate(InternalShader{.shader = shader, .desc = desc});
}

Result<PipelineHandle> RhiDeviceVk::create_graphics_pipeline(const GraphicsPipelineDesc& desc) {
    nvrhi::FramebufferInfo fb_info;
    for (const auto& fmt : desc.color_formats) {
        fb_info.addColorFormat(to_nvrhi_format(fmt));
    }
    if (desc.depth_format != Format::Unknown) {
        fb_info.setDepthFormat(to_nvrhi_format(desc.depth_format));
    }

    nvrhi::GraphicsPipelineDesc nvrhi_desc;
    const auto* vs = shaders_.get(desc.vertex_shader);
    if (vs && vs->shader) {
        nvrhi_desc.VS = vs->shader;
    }
    const auto* fs = shaders_.get(desc.fragment_shader);
    if (fs && fs->shader) {
        nvrhi_desc.PS = fs->shader;
    }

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
        desc.cull_back ? nvrhi::RasterCullMode::Back : nvrhi::RasterCullMode::None;

    if (desc.depth_format != Format::Unknown) {
        nvrhi_desc.renderState.depthStencilState.depthTestEnable = desc.depth_test;
        nvrhi_desc.renderState.depthStencilState.depthWriteEnable = desc.depth_write;
        nvrhi_desc.renderState.depthStencilState.depthFunc = nvrhi::ComparisonFunc::LessOrEqual;
    } else {
        nvrhi_desc.renderState.depthStencilState.depthTestEnable = false;
        nvrhi_desc.renderState.depthStencilState.depthWriteEnable = false;
    }

    std::vector<InternalPipeline::BindingSetLayoutInfo> layout_infos;
    if (!desc.bindings.empty()) {
        std::map<u32, std::vector<ResourceBindingDesc>> sets;
        for (const auto& item : desc.bindings) {
            sets[item.set].push_back(item);
        }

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
                layout_desc.addItem(item.is_texture
                                        ? nvrhi::BindingLayoutItem::Texture_SRV(item.binding)
                                        : nvrhi::BindingLayoutItem::ConstantBuffer(item.binding));
            }

            nvrhi::BindingLayoutHandle layout = nvrhi_device_->createBindingLayout(layout_desc);
            if (!layout) {
                return make_error(ErrorCode::RhiError, "Failed to create NVRHI binding layout.");
            }
            nvrhi_desc.addBindingLayout(layout);
            layout_infos.push_back(InternalPipeline::BindingSetLayoutInfo{
                .set = set_idx,
                .layout = std::move(layout),
                .items = std::move(items),
            });
        }
    }

    nvrhi::GraphicsPipelineHandle pipeline =
        nvrhi_device_->createGraphicsPipeline(nvrhi_desc, fb_info);
    if (!pipeline) {
        return make_error(ErrorCode::RhiError, "Failed to create NVRHI graphics pipeline.");
    }
    return pipelines_.allocate(InternalPipeline{
        .pipeline = std::move(pipeline),
        .binding_layouts = std::move(layout_infos),
        .desc = desc,
    });
}

void RhiDeviceVk::destroy_texture(TextureHandle handle) {
    textures_.free(handle);
}

void RhiDeviceVk::destroy_buffer(BufferHandle handle) {
    buffers_.free(handle);
}

void RhiDeviceVk::destroy_shader(ShaderHandle handle) {
    shaders_.free(handle);
}

void RhiDeviceVk::destroy_pipeline(PipelineHandle handle) {
    pipelines_.free(handle);
}

Result<void> RhiDeviceVk::upload_buffer(BufferHandle handle,
                                        std::span<const u8> data,
                                        u64 dst_offset_bytes) {
    const auto* b = buffers_.get(handle);
    if (!b || !b->buffer) {
        return make_error(ErrorCode::InvalidArgument, "Invalid buffer handle for upload.");
    }

    auto cmd_ret = create_command_list();
    if (!cmd_ret) {
        return std::unexpected(cmd_ret.error());
    }
    auto& cmd = *cmd_ret.value();
    cmd.begin();
    auto* raw_cmd = static_cast<RhiCommandListVk&>(cmd).nvrhi_command_list();
    raw_cmd->writeBuffer(b->buffer, data.data(), data.size(), dst_offset_bytes);
    cmd.end();

    auto submit_ret = submit(cmd);
    if (!submit_ret) {
        return std::unexpected(submit_ret.error());
    }
    wait_idle();
    return {};
}

Result<void> RhiDeviceVk::upload_texture(TextureHandle handle,
                                         std::span<const u8> rgba_data) {
    const auto* t = textures_.get(handle);
    if (!t || !t->texture) {
        return make_error(ErrorCode::InvalidArgument, "Invalid texture handle for upload.");
    }

    const u32 bpp = format_bytes_per_pixel(t->desc.format);
    const size_t row_pitch = static_cast<size_t>(t->desc.width) * bpp;

    auto cmd_ret = create_command_list();
    if (!cmd_ret) {
        return std::unexpected(cmd_ret.error());
    }
    auto& cmd = *cmd_ret.value();
    cmd.begin();
    auto* raw_cmd = static_cast<RhiCommandListVk&>(cmd).nvrhi_command_list();
    raw_cmd->writeTexture(t->texture, 0, 0, rgba_data.data(), row_pitch, 0);
    cmd.end();

    auto submit_ret = submit(cmd);
    if (!submit_ret) {
        return std::unexpected(submit_ret.error());
    }
    wait_idle();
    return {};
}

Result<std::unique_ptr<IRhiCommandList>> RhiDeviceVk::create_command_list() {
    nvrhi::CommandListParameters params;
    params.queueType = nvrhi::CommandQueue::Graphics;
    nvrhi::CommandListHandle cmd = nvrhi_device_->createCommandList(params);
    if (!cmd) {
        return make_error(ErrorCode::RhiError, "Failed to create NVRHI command list.");
    }
    return std::make_unique<RhiCommandListVk>(*this, std::move(cmd));
}

Result<void> RhiDeviceVk::submit(IRhiCommandList& cmd_list) {
    auto& vk_cmd = static_cast<RhiCommandListVk&>(cmd_list);
    nvrhi::ICommandList* raw_cmd = vk_cmd.nvrhi_command_list();
    if (!raw_cmd) {
        return make_error(ErrorCode::InvalidArgument, "Null command list submitted.");
    }

    nvrhi_device_->executeCommandLists(&raw_cmd, 1);
    if (desc_.enable_gpu_timestamps) {
        wait_idle();
        vk_cmd.resolve_timer_queries();
        if (!vk_cmd.pass_timings().empty()) {
            record_pass_timings(vk_cmd.pass_timings());
        }
    }
    return {};
}

Result<TextureHandle> RhiDeviceVk::begin_swapchain_frame() {
    if (desc_.headless) {
        return make_error(ErrorCode::InvalidArgument, "Headless device does not support swapchain presentation.");
    }
    if (swapchain_textures_.empty()) {
        return make_error(ErrorCode::RhiError, "No swapchain backbuffers available.");
    }
    current_swapchain_index_ = (current_swapchain_index_ + 1) % swapchain_textures_.size();
    return swapchain_textures_[current_swapchain_index_];
}

Result<void> RhiDeviceVk::present_swapchain() {
    if (desc_.headless) {
        return make_error(ErrorCode::InvalidArgument, "Headless device does not support swapchain presentation.");
    }
    return {};
}

Result<std::vector<u8>> RhiDeviceVk::readback_texture(TextureHandle handle) {
    const auto* internal_tex = textures_.get(handle);
    if (!internal_tex || !internal_tex->texture) {
        return make_error(ErrorCode::InvalidArgument, "Invalid texture handle for readback.");
    }

    nvrhi::TextureDesc staging_desc = internal_tex->texture->getDesc();
    nvrhi::StagingTextureHandle staging = nvrhi_device_->createStagingTexture(
        staging_desc, nvrhi::CpuAccessMode::Read);
    if (!staging) {
        return make_error(ErrorCode::RhiError, "Failed to create staging texture for readback.");
    }

    auto cmd_ret = create_command_list();
    if (!cmd_ret) {
        return std::unexpected(cmd_ret.error());
    }
    auto& cmd = *cmd_ret.value();
    cmd.begin();
    auto* raw_cmd = static_cast<RhiCommandListVk&>(cmd).nvrhi_command_list();
    raw_cmd->copyTexture(staging, nvrhi::TextureSlice(), internal_tex->texture, nvrhi::TextureSlice());
    cmd.end();

    auto submit_ret = submit(cmd);
    if (!submit_ret) {
        return std::unexpected(submit_ret.error());
    }
    wait_idle();

    size_t row_pitch = 0;
    void* mapped = nvrhi_device_->mapStagingTexture(
        staging, nvrhi::TextureSlice(), nvrhi::CpuAccessMode::Read, &row_pitch);
    if (!mapped) {
        return make_error(ErrorCode::RhiError, "Failed to map staging texture.");
    }

    const u32 width = staging_desc.width;
    const u32 height = staging_desc.height;
    const u32 bpp = format_bytes_per_pixel(internal_tex->desc.format);
    const size_t tight_row_bytes = static_cast<size_t>(width) * bpp;
    std::vector<u8> result(tight_row_bytes * height);

    for (u32 y = 0; y < height; ++y) {
        const u8* src_row = static_cast<const u8*>(mapped) + (y * row_pitch);
        u8* dst_row = result.data() + (y * tight_row_bytes);
        std::memcpy(dst_row, src_row, tight_row_bytes);
    }

    nvrhi_device_->unmapStagingTexture(staging);
    return result;
}

void RhiDeviceVk::wait_idle() {
    if (nvrhi_device_) {
        nvrhi_device_->waitForIdle();
    }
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
