#include "rhi_device_vk.hpp"
#include "rhi_format_utils.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

namespace yr::rhi {

namespace {

[[nodiscard]] VkImageLayout to_vk_image_layout(nvrhi::ResourceStates state) noexcept {
    switch (state) {
    case nvrhi::ResourceStates::ShaderResource:
        return VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    case nvrhi::ResourceStates::RenderTarget:
        return VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    case nvrhi::ResourceStates::DepthWrite:
        return VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    case nvrhi::ResourceStates::DepthRead:
        return VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    case nvrhi::ResourceStates::Present:
        return VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    case nvrhi::ResourceStates::UnorderedAccess:
    case nvrhi::ResourceStates::Common:
    default:
        return VK_IMAGE_LAYOUT_GENERAL;
    }
}

[[nodiscard]] std::optional<u32> find_readback_memory_type(
    VkPhysicalDevice physical_device,
    uint32_t type_filter,
    bool* out_is_coherent) noexcept {
    VkPhysicalDeviceMemoryProperties props{};
    vkGetPhysicalDeviceMemoryProperties(physical_device, &props);

    const VkMemoryPropertyFlags preferences[] = {
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
            VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
    };

    for (VkMemoryPropertyFlags required : preferences) {
        for (u32 i = 0; i < props.memoryTypeCount; ++i) {
            const bool type_matches = (type_filter & (1u << i)) != 0;
            const bool flags_match = (props.memoryTypes[i].propertyFlags & required) == required;
            if (type_matches && flags_match) {
                if (out_is_coherent) {
                    *out_is_coherent =
                        (props.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0;
                }
                return i;
            }
        }
    }
    return std::nullopt;
}

struct ReadbackVkResources {
    VkDevice device = VK_NULL_HANDLE;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkCommandPool command_pool = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    void* mapped_ptr = nullptr;

    ~ReadbackVkResources() {
        if (device == VK_NULL_HANDLE) {
            return;
        }
        if (mapped_ptr) {
            vkUnmapMemory(device, memory);
            mapped_ptr = nullptr;
        }
        if (fence != VK_NULL_HANDLE) {
            vkDestroyFence(device, fence, nullptr);
        }
        if (command_pool != VK_NULL_HANDLE) {
            vkDestroyCommandPool(device, command_pool, nullptr);
        }
        if (buffer != VK_NULL_HANDLE) {
            vkDestroyBuffer(device, buffer, nullptr);
        }
        if (memory != VK_NULL_HANDLE) {
            vkFreeMemory(device, memory, nullptr);
        }
    }
};

} // namespace

Result<std::vector<u8>> RhiDeviceVk::readback_texture(TextureHandle handle) {
    if (auto r = flush_uploads(); !r) {
        return std::unexpected(r.error());
    }
    const auto* internal_tex = textures_.get(handle);
    if (!internal_tex || !internal_tex->texture) {
        return make_error(ErrorCode::InvalidArgument, "Invalid texture handle for readback.");
    }

    const TextureDesc tex_desc = internal_tex->desc;
    const nvrhi::ResourceStates restore_state = internal_tex->initial_state;
    const nvrhi::TextureHandle nvrhi_tex = internal_tex->texture;

    if (tex_desc.format == Format::Unknown || is_depth_format(tex_desc.format) ||
        format_block_bytes(tex_desc.format) != 0u) {
        return make_error(ErrorCode::InvalidArgument,
                          "Texture format is not supported for color readback.");
    }
    if (tex_desc.width == 0 || tex_desc.height == 0 || tex_desc.depth != 1 || tex_desc.mip_levels == 0) {
        return make_error(ErrorCode::InvalidArgument,
                          "Readback only supports non-empty 2D color textures.");
    }

    const u32 bpp = format_bytes_per_pixel(tex_desc.format);
    if (static_cast<size_t>(tex_desc.width) > std::numeric_limits<size_t>::max() / bpp) {
        return make_error(ErrorCode::InvalidArgument, "Texture row size overflows size_t.");
    }
    const size_t tight_row_bytes = static_cast<size_t>(tex_desc.width) * bpp;
    if (tight_row_bytes > std::numeric_limits<size_t>::max() / tex_desc.height) {
        return make_error(ErrorCode::InvalidArgument, "Texture byte size overflows size_t.");
    }
    const size_t total_bytes = tight_row_bytes * tex_desc.height;

    const auto native_obj = nvrhi_tex->getNativeObject(nvrhi::ObjectTypes::VK_Image);
    const VkImage vk_image = static_cast<VkImage>(native_obj.pointer);
    if (vk_image == VK_NULL_HANDLE) {
        return make_error(ErrorCode::RhiError, "Failed to retrieve native VkImage for readback.");
    }

    if (!wait_idle_checked()) {
        return make_error(ErrorCode::RhiError, "Device wait_idle failed before texture readback.");
    }

    auto pfn_barrier2 = reinterpret_cast<PFN_vkCmdPipelineBarrier2>(
        vkb_device_.fp_vkGetDeviceProcAddr(vkb_device_.device, "vkCmdPipelineBarrier2"));
    if (!pfn_barrier2) {
        pfn_barrier2 = reinterpret_cast<PFN_vkCmdPipelineBarrier2>(
            vkb_device_.fp_vkGetDeviceProcAddr(vkb_device_.device, "vkCmdPipelineBarrier2KHR"));
    }
    if (!pfn_barrier2) {
        return make_error(ErrorCode::RhiError, "vkCmdPipelineBarrier2 is unavailable for readback.");
    }

    ReadbackVkResources res;
    res.device = vkb_device_.device;

    VkBufferCreateInfo buf_info{};
    buf_info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    buf_info.size = static_cast<VkDeviceSize>(total_bytes);
    buf_info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    buf_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    if (vkCreateBuffer(res.device, &buf_info, nullptr, &res.buffer) != VK_SUCCESS) {
        return make_error(ErrorCode::RhiError, "Failed to create Vulkan readback staging buffer.");
    }

    VkMemoryRequirements mem_reqs{};
    vkGetBufferMemoryRequirements(res.device, res.buffer, &mem_reqs);

    bool is_coherent = true;
    const auto mem_type = find_readback_memory_type(
        vk_physical_device_, mem_reqs.memoryTypeBits, &is_coherent);
    if (!mem_type.has_value()) {
        return make_error(ErrorCode::RhiError, "No host-visible memory type available for readback.");
    }

    VkMemoryAllocateInfo alloc_info{};
    alloc_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    alloc_info.allocationSize = mem_reqs.size;
    alloc_info.memoryTypeIndex = *mem_type;

    if (vkAllocateMemory(res.device, &alloc_info, nullptr, &res.memory) != VK_SUCCESS) {
        return make_error(ErrorCode::OutOfMemory, "Failed to allocate Vulkan readback staging memory.");
    }
    if (vkBindBufferMemory(res.device, res.buffer, res.memory, 0) != VK_SUCCESS) {
        return make_error(ErrorCode::RhiError, "Failed to bind Vulkan readback staging buffer.");
    }

    VkCommandPoolCreateInfo pool_info{};
    pool_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool_info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pool_info.queueFamilyIndex = graphics_queue_index_;
    if (vkCreateCommandPool(res.device, &pool_info, nullptr, &res.command_pool) != VK_SUCCESS) {
        return make_error(ErrorCode::RhiError, "Failed to create transient command pool for readback.");
    }

    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkCommandBufferAllocateInfo cmd_alloc{};
    cmd_alloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cmd_alloc.commandPool = res.command_pool;
    cmd_alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cmd_alloc.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(res.device, &cmd_alloc, &cmd) != VK_SUCCESS) {
        return make_error(ErrorCode::RhiError, "Failed to allocate command buffer for readback.");
    }

    VkFenceCreateInfo fence_info{};
    fence_info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    if (vkCreateFence(res.device, &fence_info, nullptr, &res.fence) != VK_SUCCESS) {
        return make_error(ErrorCode::RhiError, "Failed to create fence for readback.");
    }

    VkCommandBufferBeginInfo begin_info{};
    begin_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(cmd, &begin_info) != VK_SUCCESS) {
        return make_error(ErrorCode::RhiError, "Failed to begin readback command buffer.");
    }

    const VkImageLayout original_layout = to_vk_image_layout(restore_state);

    VkImageMemoryBarrier2 pre_img_barrier{};
    pre_img_barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    pre_img_barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    pre_img_barrier.srcAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    pre_img_barrier.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    pre_img_barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
    pre_img_barrier.oldLayout = original_layout;
    pre_img_barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    pre_img_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    pre_img_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    pre_img_barrier.image = vk_image;
    pre_img_barrier.subresourceRange = VkImageSubresourceRange{
        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
        .baseMipLevel = 0,
        .levelCount = 1,
        .baseArrayLayer = 0,
        .layerCount = 1,
    };

    VkDependencyInfo pre_dep{};
    pre_dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    pre_dep.imageMemoryBarrierCount = 1;
    pre_dep.pImageMemoryBarriers = &pre_img_barrier;
    pfn_barrier2(cmd, &pre_dep);

    VkBufferImageCopy region{};
    region.bufferOffset = 0;
    region.bufferRowLength = 0;
    region.bufferImageHeight = 0;
    region.imageSubresource = VkImageSubresourceLayers{
        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
        .mipLevel = 0,
        .baseArrayLayer = 0,
        .layerCount = 1,
    };
    region.imageOffset = VkOffset3D{0, 0, 0};
    region.imageExtent = VkExtent3D{tex_desc.width, tex_desc.height, 1};

    vkCmdCopyImageToBuffer(
        cmd,
        vk_image,
        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        res.buffer,
        1,
        &region);

    VkMemoryBarrier2 post_mem_barrier{};
    post_mem_barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    post_mem_barrier.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    post_mem_barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    post_mem_barrier.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
    post_mem_barrier.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;

    VkImageMemoryBarrier2 post_img_barrier{};
    post_img_barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    post_img_barrier.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    post_img_barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
    post_img_barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    post_img_barrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    post_img_barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    post_img_barrier.newLayout = original_layout;
    post_img_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    post_img_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    post_img_barrier.image = vk_image;
    post_img_barrier.subresourceRange = pre_img_barrier.subresourceRange;

    VkDependencyInfo post_dep{};
    post_dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    post_dep.memoryBarrierCount = 1;
    post_dep.pMemoryBarriers = &post_mem_barrier;
    post_dep.imageMemoryBarrierCount = 1;
    post_dep.pImageMemoryBarriers = &post_img_barrier;
    pfn_barrier2(cmd, &post_dep);

    if (vkEndCommandBuffer(cmd) != VK_SUCCESS) {
        return make_error(ErrorCode::RhiError, "Failed to end readback command buffer.");
    }

    VkSubmitInfo submit_info{};
    submit_info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit_info.commandBufferCount = 1;
    submit_info.pCommandBuffers = &cmd;
    if (vkQueueSubmit(graphics_queue_, 1, &submit_info, res.fence) != VK_SUCCESS) {
        return make_error(ErrorCode::RhiError, "Failed to submit readback copy command buffer.");
    }

    if (vkWaitForFences(res.device, 1, &res.fence, VK_TRUE, std::numeric_limits<uint64_t>::max()) !=
        VK_SUCCESS) {
        return make_error(ErrorCode::RhiError, "Timed out or failed waiting for readback fence.");
    }

    if (vkMapMemory(res.device, res.memory, 0, VK_WHOLE_SIZE, 0, &res.mapped_ptr) != VK_SUCCESS ||
        !res.mapped_ptr) {
        return make_error(ErrorCode::RhiError, "Failed to map readback staging buffer memory.");
    }

    if (!is_coherent) {
        VkMappedMemoryRange inv_range{};
        inv_range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
        inv_range.memory = res.memory;
        inv_range.offset = 0;
        inv_range.size = VK_WHOLE_SIZE;
        if (vkInvalidateMappedMemoryRanges(res.device, 1, &inv_range) != VK_SUCCESS) {
            return make_error(ErrorCode::RhiError, "Failed to invalidate non-coherent readback memory.");
        }
    }

    std::vector<u8> result(total_bytes);
    std::memcpy(result.data(), res.mapped_ptr, total_bytes);
    return result;
}

Result<bool> RhiDeviceVk::read_buffer(BufferHandle handle, std::span<u8> out) {
    auto* b = buffers_.get(handle);
    if (!b || !b->buffer || !b->desc.cpu_readable) {
        return make_error(ErrorCode::InvalidArgument, "read_buffer needs a cpu_readable buffer.");
    }
    const u64 done = vk_nvrhi_device_->queueGetCompletedInstance(nvrhi::CommandQueue::Graphics);
    if (b->last_copy_submission == 0 || b->last_copy_submission > done) {
        return false; // nothing copied yet, or the copy is still in flight: never wait
    }
    // The copy's submission completed, so NVRHI's last-use wait inside mapBuffer returns at once.
    void* mapped = nvrhi_device_->mapBuffer(b->buffer, nvrhi::CpuAccessMode::Read);
    if (!mapped) {
        return make_error(ErrorCode::RhiError, "Failed to map readback buffer.");
    }
    const usize bytes = static_cast<usize>(std::min<u64>(out.size(), b->desc.size_bytes));
    std::memcpy(out.data(), mapped, bytes);
    nvrhi_device_->unmapBuffer(b->buffer);
    return true;
}

} // namespace yr::rhi
