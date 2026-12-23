// Item 214 (Phase E4): native Vulkan access for third-party renderers (Effekseer spike). The
// callback records into NVRHI's own VkCommandBuffer between NVRHI commands; NVRHI barriers put the
// listed textures into fixed layouts first, and NVRHI's cached state is cleared afterwards.

#include "rhi_command_list_vk.hpp"
#include "rhi_device_vk.hpp"

#include <nvrhi/vulkan.h>

namespace yr::rhi {

NativeVulkanDevice RhiDeviceVk::native_vulkan() const noexcept {
    NativeVulkanDevice n;
    n.instance = reinterpret_cast<u64>(vkb_instance_.instance);
    n.physical_device = reinterpret_cast<u64>(vk_physical_device_);
    n.device = reinterpret_cast<u64>(vkb_device_.device);
    n.graphics_queue = reinterpret_cast<u64>(graphics_queue_);
    n.graphics_queue_family = graphics_queue_index_;
    n.api_version = VK_API_VERSION_1_3;
    return n;
}

void RhiCommandListVk::execute_native(std::string_view debug_name, std::span<const NativeTextureAccess> textures,
                                      NativeCommandCallback callback) {
    DiagScope diag(*this, "execute_native");
    diag.name = debug_name;
    if (recorded_error_.has_value()) {
        return;
    }
    if (!is_open_ || is_closed_ || in_render_pass_ || !callback) {
        set_error(ErrorCode::InvalidArgument, "execute_native requires an open command list outside any render pass and a callback.");
        return;
    }
    struct Access {
        nvrhi::TextureHandle texture;
        nvrhi::ResourceStates state = nvrhi::ResourceStates::RenderTarget;
        NativeTextureInfo info;
    };
    std::vector<Access> accesses;
    for (const NativeTextureAccess& a : textures) {
        const InternalTexture* t = device_.get_texture(a.texture);
        if (!t || !t->texture) {
            set_error(ErrorCode::InvalidArgument, "execute_native: invalid texture handle.");
            return;
        }
        Access acc;
        acc.texture = t->texture;
        const nvrhi::TextureDesc& td = t->texture->getDesc();
        acc.info.format = static_cast<u32>(nvrhi::vulkan::convertFormat(td.format));
        acc.info.width = td.width;
        acc.info.height = td.height;
        switch (a.use) {
        case NativeTextureUse::RenderTarget:
            acc.state = nvrhi::ResourceStates::RenderTarget;
            acc.info.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            break;
        case NativeTextureUse::DepthRead:
            acc.state = nvrhi::ResourceStates::DepthRead;
            acc.info.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
            break;
        case NativeTextureUse::ShaderResource:
            acc.state = nvrhi::ResourceStates::ShaderResource;
            acc.info.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            break;
        }
        const nvrhi::TextureSubresourceSet first(0, 1, 0, 1);
        acc.info.image = reinterpret_cast<u64>(static_cast<VkImage>(acc.texture->getNativeObject(nvrhi::ObjectTypes::VK_Image)));
        acc.info.view = reinterpret_cast<u64>(static_cast<VkImageView>(acc.texture->getNativeView(
            nvrhi::ObjectTypes::VK_ImageView, td.format, first, nvrhi::TextureDimension::Texture2D, a.use == NativeTextureUse::DepthRead)));
        retained_resources_.push_back(acc.texture);
        accesses.push_back(std::move(acc));
    }
    nvrhi::TimerQueryHandle timer;
    if (!debug_name.empty()) {
        timer = device_.create_timer_query();
        pending_timings_.push_back(PendingTiming{.pass_name = std::string(debug_name), .draw_calls = 1, .triangles = 0, .timer_query = timer});
    }
    recorded_ops_.push_back([accesses = std::move(accesses), timer, cb = std::move(callback)](nvrhi::ICommandList& cmd) {
        std::vector<NativeTextureInfo> infos;
        infos.reserve(accesses.size());
        for (const Access& a : accesses) {
            cmd.setTextureState(a.texture, nvrhi::AllSubresources, a.state);
            infos.push_back(a.info);
        }
        cmd.commitBarriers();
        if (timer) cmd.beginTimerQuery(timer);
        const auto vk_cmd = static_cast<VkCommandBuffer>(cmd.getNativeObject(nvrhi::ObjectTypes::VK_CommandBuffer));
        cb(NativeCommandContext{.command_buffer = reinterpret_cast<u64>(vk_cmd), .textures = infos});
        // The callback bound its own pipelines and descriptor sets: NVRHI must re-bind everything.
        cmd.clearState();
        if (timer) cmd.endTimerQuery(timer);
    });
}

} // namespace yr::rhi
