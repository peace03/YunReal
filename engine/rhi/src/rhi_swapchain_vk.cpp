#include "rhi_device_vk.hpp"
#include "rhi_format_utils.hpp"

#include <algorithm>
#include <limits>
#include <vector>

namespace yr::rhi {

namespace {

[[nodiscard]] Format from_vk_format(VkFormat fmt) noexcept {
    switch (fmt) {
    case VK_FORMAT_B8G8R8A8_UNORM:
        return Format::BGRA8_UNORM;
    case VK_FORMAT_B8G8R8A8_SRGB:
        return Format::BGRA8_SRGB;
    case VK_FORMAT_R8G8B8A8_UNORM:
        return Format::RGBA8_UNORM;
    case VK_FORMAT_R8G8B8A8_SRGB:
        return Format::RGBA8_SRGB;
    case VK_FORMAT_R16G16B16A16_SFLOAT:
        return Format::RGBA16_FLOAT;
    default:
        return Format::Unknown;
    }
}

[[nodiscard]] Result<void> transition_swapchain_images_to_present(
    const vkb::Device& vkb_device,
    VkQueue graphics_queue,
    u32 graphics_queue_index,
    const std::vector<VkImage>& images,
    VkSemaphore wait_semaphore) {
    if (images.empty()) {
        return {};
    }

    auto pfn_barrier2 = reinterpret_cast<PFN_vkCmdPipelineBarrier2>(
        vkb_device.fp_vkGetDeviceProcAddr(vkb_device.device, "vkCmdPipelineBarrier2"));
    if (!pfn_barrier2) {
        pfn_barrier2 = reinterpret_cast<PFN_vkCmdPipelineBarrier2>(
            vkb_device.fp_vkGetDeviceProcAddr(vkb_device.device, "vkCmdPipelineBarrier2KHR"));
    }
    if (!pfn_barrier2) {
        return make_error(ErrorCode::RhiError,
                          "vkCmdPipelineBarrier2 unavailable for swapchain initialization.");
    }

    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandPoolCreateInfo pool_info{};
    pool_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool_info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pool_info.queueFamilyIndex = graphics_queue_index;
    if (vkCreateCommandPool(vkb_device.device, &pool_info, nullptr, &pool) != VK_SUCCESS) {
        return make_error(ErrorCode::RhiError, "Failed to create swapchain init command pool.");
    }

    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkCommandBufferAllocateInfo cmd_alloc{};
    cmd_alloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cmd_alloc.commandPool = pool;
    cmd_alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cmd_alloc.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(vkb_device.device, &cmd_alloc, &cmd) != VK_SUCCESS) {
        vkDestroyCommandPool(vkb_device.device, pool, nullptr);
        return make_error(ErrorCode::RhiError, "Failed to allocate swapchain init command buffer.");
    }

    VkCommandBufferBeginInfo begin_info{};
    begin_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(cmd, &begin_info) != VK_SUCCESS) {
        vkDestroyCommandPool(vkb_device.device, pool, nullptr);
        return make_error(ErrorCode::RhiError, "Failed to begin swapchain init command buffer.");
    }

    std::vector<VkImageMemoryBarrier2> barriers;
    barriers.reserve(images.size());
    for (VkImage img : images) {
        VkImageMemoryBarrier2 b{};
        b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
        b.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
        b.srcAccessMask = VK_ACCESS_2_NONE;
        b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
        b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        b.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = img;
        b.subresourceRange = VkImageSubresourceRange{
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel = 0,
            .levelCount = 1,
            .baseArrayLayer = 0,
            .layerCount = 1,
        };
        barriers.push_back(b);
    }

    VkDependencyInfo dep{};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.imageMemoryBarrierCount = static_cast<uint32_t>(barriers.size());
    dep.pImageMemoryBarriers = barriers.data();
    pfn_barrier2(cmd, &dep);

    if (vkEndCommandBuffer(cmd) != VK_SUCCESS) {
        vkDestroyCommandPool(vkb_device.device, pool, nullptr);
        return make_error(ErrorCode::RhiError, "Failed to end swapchain init command buffer.");
    }

    VkFence fence = VK_NULL_HANDLE;
    VkFenceCreateInfo fence_info{};
    fence_info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    if (vkCreateFence(vkb_device.device, &fence_info, nullptr, &fence) != VK_SUCCESS) {
        vkDestroyCommandPool(vkb_device.device, pool, nullptr);
        return make_error(ErrorCode::RhiError, "Failed to create swapchain init fence.");
    }

    VkSubmitInfo submit_info{};
    submit_info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit_info.commandBufferCount = 1;
    submit_info.pCommandBuffers = &cmd;
    // A presentable image may only be transitioned after it was acquired: wait on the acquire.
    const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    if (wait_semaphore != VK_NULL_HANDLE) {
        submit_info.waitSemaphoreCount = 1;
        submit_info.pWaitSemaphores = &wait_semaphore;
        submit_info.pWaitDstStageMask = &wait_stage;
    }

    const VkResult sub_res = vkQueueSubmit(graphics_queue, 1, &submit_info, fence);
    if (sub_res == VK_SUCCESS) {
        (void)vkWaitForFences(
            vkb_device.device, 1, &fence, VK_TRUE, std::numeric_limits<uint64_t>::max());
    }

    vkDestroyFence(vkb_device.device, fence, nullptr);
    vkDestroyCommandPool(vkb_device.device, pool, nullptr);

    if (sub_res != VK_SUCCESS) {
        return make_error(ErrorCode::RhiError, "Failed to submit swapchain initial layout transitions.");
    }
    return {};
}

} // namespace

void RhiDeviceVk::destroy_swapchain_resources() {
    for (TextureHandle handle : swapchain_textures_) {
        textures_.free(handle);
    }
    swapchain_textures_.clear();

    if (vkb_device_.device != VK_NULL_HANDLE) {
        for (auto& sync : acquire_semaphores_) {
            if (sync.semaphore != VK_NULL_HANDLE) {
                vkDestroySemaphore(vkb_device_.device, sync.semaphore, nullptr);
                sync.semaphore = VK_NULL_HANDLE;
            }
        }
        for (VkSemaphore sem : render_finished_semaphores_) {
            if (sem != VK_NULL_HANDLE) {
                vkDestroySemaphore(vkb_device_.device, sem, nullptr);
            }
        }
    }
    acquire_semaphores_.clear();
    render_finished_semaphores_.clear();

    if (vkb_swapchain_.swapchain != VK_NULL_HANDLE) {
        vkb::destroy_swapchain(vkb_swapchain_);
        vkb_swapchain_ = {};
    }

    swapchain_frame_active_ = false;
    swapchain_suboptimal_ = false;
    current_swapchain_index_ = 0;
    acquire_sync_cursor_ = 0;
    last_acquire_sync_index_ = 0;
}

Result<void> RhiDeviceVk::create_swapchain_resources() {
    if (desc_.headless || !desc_.window) {
        return {};
    }

    const vkb::Swapchain old_swapchain = vkb_swapchain_;
    for (TextureHandle handle : swapchain_textures_) {
        textures_.free(handle);
    }
    swapchain_textures_.clear();

    if (vkb_device_.device != VK_NULL_HANDLE) {
        for (auto& sync : acquire_semaphores_) {
            if (sync.semaphore != VK_NULL_HANDLE) {
                vkDestroySemaphore(vkb_device_.device, sync.semaphore, nullptr);
            }
        }
        for (VkSemaphore sem : render_finished_semaphores_) {
            if (sem != VK_NULL_HANDLE) {
                vkDestroySemaphore(vkb_device_.device, sem, nullptr);
            }
        }
    }
    acquire_semaphores_.clear();
    render_finished_semaphores_.clear();

    const UVec2 fb_size = desc_.window->framebuffer_size();
    // The surface is the authority: it reports 0x0 while minimized even if the window size lags
    // (vk-bootstrap would then build the forbidden 0x0 swapchain from currentExtent). A failed
    // query is not trusted either: skip and retry on the next frame.
    VkSurfaceCapabilitiesKHR caps{};
    const bool caps_ok = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(
                             vkb_device_.physical_device.physical_device, vk_surface_, &caps) == VK_SUCCESS;
    if (!swapchain_create_allowed(fb_size, caps_ok,
                                  UVec2(caps.currentExtent.width, caps.currentExtent.height))) {
        // Minimized or surface not queryable: no swapchain until begin_swapchain_frame retries.
        // Textures and semaphores were released above; callers waited idle before recreating.
        if (old_swapchain.swapchain != VK_NULL_HANDLE) {
            vkb::destroy_swapchain(old_swapchain);
        }
        vkb_swapchain_ = {};
        swapchain_frame_active_ = false;
        return {};
    }
    const u32 target_w = fb_size.x;
    const u32 target_h = fb_size.y;

    vkb::SwapchainBuilder swap_builder{vkb_device_};
    if (vsync_) {
        swap_builder.set_desired_present_mode(VK_PRESENT_MODE_FIFO_KHR);
    } else {
        // vkb picks the first supported mode of the list and falls back to FIFO.
        swap_builder.set_desired_present_mode(VK_PRESENT_MODE_IMMEDIATE_KHR)
            .add_fallback_present_mode(VK_PRESENT_MODE_MAILBOX_KHR)
            .add_fallback_present_mode(VK_PRESENT_MODE_FIFO_KHR);
    }
    present_mode_dirty_ = false;
    swap_builder
        .set_desired_format({VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR})
        .add_fallback_format({VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR})
        // Render-pass clears are encoded as vkCmdClearColorImage, which needs TRANSFER_DST.
        .set_image_usage_flags(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                               VK_IMAGE_USAGE_TRANSFER_DST_BIT)
        .set_desired_extent(target_w, target_h);

    if (old_swapchain.swapchain != VK_NULL_HANDLE) {
        swap_builder.set_old_swapchain(old_swapchain);
    }

    auto swap_ret = swap_builder.build();
    if (old_swapchain.swapchain != VK_NULL_HANDLE) {
        vkb::destroy_swapchain(old_swapchain);
    }
    if (!swap_ret) {
        vkb_swapchain_ = {};
        return make_error(ErrorCode::RhiError, swap_ret.error().message());
    }
    vkb_swapchain_ = swap_ret.value();

    const Format yr_format = from_vk_format(vkb_swapchain_.image_format);
    if (yr_format == Format::Unknown) {
        destroy_swapchain_resources();
        return make_error(ErrorCode::RhiError, "Unsupported swapchain VkFormat selected.");
    }
    const nvrhi::Format nvrhi_format = to_nvrhi_format(yr_format);

    auto images_ret = vkb_swapchain_.get_images();
    if (!images_ret || images_ret.value().empty()) {
        destroy_swapchain_resources();
        return make_error(ErrorCode::RhiError, "Failed to retrieve Vulkan swapchain images.");
    }
    const auto& vk_images = images_ret.value();

    // Images start UNDEFINED; each one is moved to PRESENT_SRC on its first acquire.
    swapchain_vk_images_ = vk_images;
    swapchain_image_initialized_.assign(vk_images.size(), false);

    for (VkImage img : vk_images) {
        nvrhi::TextureDesc tex_desc;
        tex_desc.width = vkb_swapchain_.extent.width;
        tex_desc.height = vkb_swapchain_.extent.height;
        tex_desc.format = nvrhi_format;
        tex_desc.isRenderTarget = true;
        tex_desc.initialState = nvrhi::ResourceStates::Present;
        tex_desc.keepInitialState = true;
        tex_desc.debugName = "SwapchainBackbuffer";

        nvrhi::TextureHandle tex = nvrhi_device_->createHandleForNativeTexture(
            nvrhi::ObjectTypes::VK_Image,
            nvrhi::Object(reinterpret_cast<uint64_t>(img)),
            tex_desc);
        if (!tex) {
            destroy_swapchain_resources();
            return make_error(ErrorCode::RhiError, "Failed to wrap native swapchain VkImage in NVRHI.");
        }

        TextureDesc yd;
        yd.width = tex_desc.width;
        yd.height = tex_desc.height;
        yd.format = yr_format;
        yd.render_target = true;
        swapchain_textures_.push_back(textures_.allocate(InternalTexture{
            .texture = std::move(tex),
            .desc = yd,
            .initial_state = nvrhi::ResourceStates::Present,
        }));
    }

    VkSemaphoreCreateInfo sem_info{};
    sem_info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

    const size_t acquire_count = std::max<size_t>(2, vk_images.size() + 1);
    acquire_semaphores_.resize(acquire_count);
    for (auto& sync : acquire_semaphores_) {
        if (vkCreateSemaphore(vkb_device_.device, &sem_info, nullptr, &sync.semaphore) != VK_SUCCESS) {
            destroy_swapchain_resources();
            return make_error(ErrorCode::RhiError, "Failed to create swapchain acquire semaphore.");
        }
    }

    render_finished_semaphores_.resize(vk_images.size(), VK_NULL_HANDLE);
    for (VkSemaphore& sem : render_finished_semaphores_) {
        if (vkCreateSemaphore(vkb_device_.device, &sem_info, nullptr, &sem) != VK_SUCCESS) {
            destroy_swapchain_resources();
            return make_error(ErrorCode::RhiError,
                              "Failed to create swapchain render-finished semaphore.");
        }
    }

    if (!swapchain_present_cmd_) {
        nvrhi::CommandListParameters params;
        params.queueType = nvrhi::CommandQueue::Graphics;
        swapchain_present_cmd_ = nvrhi_device_->createCommandList(params);
        if (!swapchain_present_cmd_) {
            destroy_swapchain_resources();
            return make_error(ErrorCode::RhiError,
                              "Failed to create internal swapchain present command list.");
        }
    }

    swapchain_frame_active_ = false;
    swapchain_suboptimal_ = false;
    current_swapchain_index_ = 0;
    acquire_sync_cursor_ = 0;
    last_acquire_sync_index_ = 0;
    return {};
}

Result<TextureHandle> RhiDeviceVk::begin_swapchain_frame() {
    if (desc_.headless) {
        return make_error(ErrorCode::InvalidArgument,
                          "Headless device does not support swapchain presentation.");
    }
    if (swapchain_frame_active_) {
        return make_error(ErrorCode::InvalidArgument,
                          "begin_swapchain_frame called while previous frame has not been presented.");
    }
    if (desc_.window && !swapchain_extent_drawable(desc_.window->framebuffer_size())) {
        return make_error(ErrorCode::RhiError, "Swapchain skipped: window is minimized (0x0).");
    }
    // Recreate eagerly when the window was resized, instead of waiting for OUT_OF_DATE: callers
    // size their render passes from the window framebuffer, which must match the back buffer.
    const UVec2 fb_size = desc_.window ? desc_.window->framebuffer_size() : UVec2(0u);
    const bool size_changed = fb_size.x > 0 && fb_size.y > 0 &&
                              (fb_size.x != vkb_swapchain_.extent.width ||
                               fb_size.y != vkb_swapchain_.extent.height);
    const bool recreate = size_changed || present_mode_dirty_;
    if (vkb_swapchain_.swapchain == VK_NULL_HANDLE || swapchain_textures_.empty() || recreate) {
        if (recreate && !wait_idle_checked()) {
            return make_error(ErrorCode::RhiError, "Failed to wait idle before swapchain recreate.");
        }
        if (auto rec = create_swapchain_resources(); !rec) {
            return std::unexpected(rec.error());
        }
        if (vkb_swapchain_.swapchain == VK_NULL_HANDLE) {
            return make_error(ErrorCode::RhiError, "Swapchain skipped: window minimized or surface unavailable.");
        }
    }

    auto pfn_acquire = reinterpret_cast<PFN_vkAcquireNextImageKHR>(
        vkb_device_.fp_vkGetDeviceProcAddr(vkb_device_.device, "vkAcquireNextImageKHR"));
    if (!pfn_acquire) {
        return make_error(ErrorCode::RhiError, "vkAcquireNextImageKHR unavailable.");
    }

    for (int attempt = 0; attempt < 2; ++attempt) {
        if (acquire_semaphores_.empty()) {
            return make_error(ErrorCode::RhiError, "Swapchain acquire semaphores are not initialized.");
        }

        const u32 sync_idx = acquire_sync_cursor_;
        acquire_sync_cursor_ = (acquire_sync_cursor_ + 1) % static_cast<u32>(acquire_semaphores_.size());
        SwapchainAcquireSync& sync = acquire_semaphores_[sync_idx];

        if (sync.submission_id != 0 && vk_nvrhi_device_) {
            const u64 completed = vk_nvrhi_device_->queueGetCompletedInstance(nvrhi::CommandQueue::Graphics);
            if (completed < sync.submission_id) {
                if (!wait_idle_checked()) {
                    return make_error(ErrorCode::RhiError,
                                      "Device wait_idle failed before acquiring swapchain image.");
                }
            }
            sync.submission_id = 0;
        }

        uint32_t image_index = 0;
        const VkResult res = pfn_acquire(
            vkb_device_.device,
            vkb_swapchain_.swapchain,
            std::numeric_limits<uint64_t>::max(),
            sync.semaphore,
            VK_NULL_HANDLE,
            &image_index);

        if (res == VK_ERROR_OUT_OF_DATE_KHR) {
            if (!wait_idle_checked()) {
                return make_error(ErrorCode::RhiError, "Failed to wait idle before swapchain recreate.");
            }
            if (auto rec = create_swapchain_resources(); !rec) {
                return std::unexpected(rec.error());
            }
            if (vkb_swapchain_.swapchain == VK_NULL_HANDLE) {
                return make_error(ErrorCode::RhiError, "Swapchain skipped: window minimized or surface unavailable.");
            }
            continue;
        }

        if (res != VK_SUCCESS && res != VK_SUBOPTIMAL_KHR) {
            return make_error(ErrorCode::RhiError, "vkAcquireNextImageKHR failed.");
        }

        if (image_index >= swapchain_textures_.size()) {
            return make_error(ErrorCode::RhiError, "Acquired swapchain image index out of bounds.");
        }

        current_swapchain_index_ = image_index;
        last_acquire_sync_index_ = sync_idx;
        swapchain_frame_active_ = true;
        swapchain_suboptimal_ = (res == VK_SUBOPTIMAL_KHR);

        if (!swapchain_image_initialized_[image_index]) {
            // First use: the init submit consumes the acquire semaphore and is fence-waited,
            // so NVRHI must not wait on it again.
            if (auto r = transition_swapchain_images_to_present(
                    vkb_device_, graphics_queue_, graphics_queue_index_,
                    {swapchain_vk_images_[image_index]}, sync.semaphore);
                !r) {
                swapchain_frame_active_ = false;
                return std::unexpected(r.error());
            }
            swapchain_image_initialized_[image_index] = true;
        } else if (vk_nvrhi_device_) {
            vk_nvrhi_device_->queueWaitForSemaphore(
                nvrhi::CommandQueue::Graphics, sync.semaphore, 0);
        }
        return swapchain_textures_[image_index];
    }

    return make_error(ErrorCode::RhiError, "Failed to acquire swapchain image after recreation.");
}

Result<void> RhiDeviceVk::present_swapchain() {
    if (desc_.headless) {
        return make_error(ErrorCode::InvalidArgument,
                          "Headless device does not support swapchain presentation.");
    }
    if (!swapchain_frame_active_) {
        return make_error(ErrorCode::InvalidArgument,
                          "present_swapchain called without an active swapchain frame.");
    }
    if (current_swapchain_index_ >= swapchain_textures_.size() ||
        current_swapchain_index_ >= render_finished_semaphores_.size()) {
        swapchain_frame_active_ = false;
        return make_error(ErrorCode::RhiError, "Invalid active swapchain image index on present.");
    }

    const auto* backbuffer = textures_.get(swapchain_textures_[current_swapchain_index_]);
    if (!backbuffer || !backbuffer->texture || !swapchain_present_cmd_) {
        swapchain_frame_active_ = false;
        return make_error(ErrorCode::RhiError, "Missing swapchain backbuffer or present command list.");
    }

    VkSemaphore render_finished_sem = render_finished_semaphores_[current_swapchain_index_];
    if (vk_nvrhi_device_) {
        vk_nvrhi_device_->queueSignalSemaphore(
            nvrhi::CommandQueue::Graphics, render_finished_sem, 0);
    }

    swapchain_present_cmd_->open();
    swapchain_present_cmd_->setTextureState(
        backbuffer->texture, nvrhi::AllSubresources, nvrhi::ResourceStates::Present);
    swapchain_present_cmd_->close();

    nvrhi::ICommandList* raw_cmd = swapchain_present_cmd_.Get();
    const u64 submission_id = nvrhi_device_->executeCommandLists(&raw_cmd, 1);
    if (submission_id == 0) {
        swapchain_frame_active_ = false;
        return make_error(ErrorCode::RhiError, "Failed to submit swapchain present transition.");
    }
    last_graphics_submission_id_ = submission_id;
    if (last_acquire_sync_index_ < acquire_semaphores_.size()) {
        acquire_semaphores_[last_acquire_sync_index_].submission_id = submission_id;
    }

    auto pfn_present = reinterpret_cast<PFN_vkQueuePresentKHR>(
        vkb_device_.fp_vkGetDeviceProcAddr(vkb_device_.device, "vkQueuePresentKHR"));
    if (!pfn_present) {
        swapchain_frame_active_ = false;
        return make_error(ErrorCode::RhiError, "vkQueuePresentKHR unavailable.");
    }

    const VkSwapchainKHR vk_swapchain = vkb_swapchain_.swapchain;
    const uint32_t img_index = current_swapchain_index_;
    VkPresentInfoKHR present_info{};
    present_info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    present_info.waitSemaphoreCount = 1;
    present_info.pWaitSemaphores = &render_finished_sem;
    present_info.swapchainCount = 1;
    present_info.pSwapchains = &vk_swapchain;
    present_info.pImageIndices = &img_index;

    const VkResult res = pfn_present(present_queue_, &present_info);
    swapchain_frame_active_ = false;

    const bool need_recreate = swapchain_suboptimal_ ||
                               res == VK_ERROR_OUT_OF_DATE_KHR ||
                               res == VK_SUBOPTIMAL_KHR;
    if (res != VK_SUCCESS && res != VK_SUBOPTIMAL_KHR && res != VK_ERROR_OUT_OF_DATE_KHR) {
        nvrhi_device_->runGarbageCollection();
        return make_error(ErrorCode::RhiError, "vkQueuePresentKHR failed.");
    }

    if (need_recreate) {
        if (!wait_idle_checked()) {
            return make_error(ErrorCode::RhiError, "Failed to wait idle before swapchain recreate.");
        }
        if (auto rec = create_swapchain_resources(); !rec) {
            return std::unexpected(rec.error());
        }
    } else {
        nvrhi_device_->runGarbageCollection();
    }

    return {};
}

Format RhiDeviceVk::swapchain_format() const noexcept {
    return vkb_swapchain_.swapchain != VK_NULL_HANDLE ? from_vk_format(vkb_swapchain_.image_format)
                                                       : Format::Unknown;
}

} // namespace yr::rhi
