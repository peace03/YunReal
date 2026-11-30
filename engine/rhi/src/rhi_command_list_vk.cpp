#include "rhi_command_list_vk.hpp"
#include "rhi_device_vk.hpp"

namespace yr::rhi {

RhiCommandListVk::RhiCommandListVk(RhiDeviceVk& device, nvrhi::CommandListHandle nvrhi_cmd)
    : device_(device), nvrhi_cmd_(std::move(nvrhi_cmd)) {
}

void RhiCommandListVk::begin() {
    nvrhi_cmd_->open();
    in_render_pass_ = false;
    current_pipeline_ = PipelineHandle{};
    current_graphics_state_ = nvrhi::GraphicsState{};
    active_framebuffers_.clear();
    active_binding_sets_.clear();
    bound_uniforms_.clear();
    bound_textures_.clear();
    vertex_buffer_active_.fill(false);
    index_buffer_ = nvrhi::IndexBufferBinding{};
    pending_timings_.clear();
    pass_timings_.clear();
}

void RhiCommandListVk::begin_render_pass(const RenderPassDesc& desc) {
    in_render_pass_ = true;
    current_pass_name_ = desc.debug_name.empty() ? "RenderPass" : desc.debug_name;
    current_pass_draw_calls_ = 0;
    current_pass_triangles_ = 0;

    current_timer_query_ = device_.create_timer_query();
    if (current_timer_query_) {
        nvrhi_cmd_->beginTimerQuery(current_timer_query_);
    }

    nvrhi::FramebufferDesc fb_desc;
    for (const auto& handle : desc.color_targets) {
        const auto* tex = device_.get_texture(handle);
        if (tex && tex->texture) {
            fb_desc.addColorAttachment(tex->texture);
        }
    }

    if (desc.depth_target.is_valid()) {
        const auto* depth_tex = device_.get_texture(desc.depth_target);
        if (depth_tex && depth_tex->texture) {
            fb_desc.setDepthAttachment(depth_tex->texture);
        }
    }

    nvrhi::FramebufferHandle fb = device_.nvrhi_device()->createFramebuffer(fb_desc);
    active_framebuffers_.push_back(fb);
    current_graphics_state_.setFramebuffer(fb);

    for (size_t i = 0; i < desc.color_targets.size(); ++i) {
        if (i < desc.clear_colors.size() && desc.clear_colors[i].should_clear) {
            const auto* tex = device_.get_texture(desc.color_targets[i]);
            if (tex && tex->texture) {
                const auto& cc = desc.clear_colors[i];
                nvrhi_cmd_->clearTextureFloat(
                    tex->texture,
                    nvrhi::AllSubresources,
                    nvrhi::Color(cc.rgba[0], cc.rgba[1], cc.rgba[2], cc.rgba[3]));
            }
        }
    }

    if (desc.depth_target.is_valid() && desc.clear_depth) {
        const auto* depth_tex = device_.get_texture(desc.depth_target);
        if (depth_tex && depth_tex->texture) {
            nvrhi_cmd_->clearDepthStencilTexture(
                depth_tex->texture,
                nvrhi::AllSubresources,
                true,
                desc.depth_clear_value,
                false,
                0);
        }
    }

    u32 w = desc.width;
    u32 h = desc.height;
    if ((w == 0 || h == 0) && fb) {
        const auto& fb_info = fb->getFramebufferInfo();
        w = fb_info.width;
        h = fb_info.height;
    }

    current_graphics_state_.setViewport(
        nvrhi::ViewportState().addViewportAndScissorRect(
            nvrhi::Viewport(0.0f, static_cast<float>(w), 0.0f, static_cast<float>(h), 0.0f, 1.0f)));
}

void RhiCommandListVk::set_pipeline(PipelineHandle pipeline) {
    current_pipeline_ = pipeline;
    const auto* p = device_.get_pipeline(pipeline);
    if (p && p->pipeline) {
        current_graphics_state_.setPipeline(p->pipeline);
    }
}

void RhiCommandListVk::set_vertex_buffer(u32 slot, BufferHandle buffer, u64 offset_bytes) {
    if (slot >= vertex_buffer_slots_.size()) {
        return;
    }
    const auto* b = device_.get_buffer(buffer);
    if (b && b->buffer) {
        vertex_buffer_slots_[slot] = nvrhi::VertexBufferBinding()
                                         .setBuffer(b->buffer)
                                         .setSlot(slot)
                                         .setOffset(offset_bytes);
        vertex_buffer_active_[slot] = true;
    }
}

void RhiCommandListVk::set_index_buffer(BufferHandle buffer, u64 offset_bytes, bool index_32bit) {
    const auto* b = device_.get_buffer(buffer);
    if (b && b->buffer) {
        index_buffer_ = nvrhi::IndexBufferBinding()
                            .setBuffer(b->buffer)
                            .setOffset(static_cast<uint32_t>(offset_bytes))
                            .setFormat(index_32bit ? nvrhi::Format::R32_UINT : nvrhi::Format::R16_UINT);
    }
}

void RhiCommandListVk::set_uniform_buffer(u32 set, u32 binding, BufferHandle buffer,
                                          u64 offset_bytes, u64 size_bytes) {
    bound_uniforms_[{set, binding}] = BoundUniform{
        .buffer = buffer,
        .offset_bytes = offset_bytes,
        .size_bytes = size_bytes,
    };
}

void RhiCommandListVk::set_texture(u32 set, u32 binding, TextureHandle texture) {
    bound_textures_[{set, binding}] = texture;
}

void RhiCommandListVk::draw_indexed(const DrawIndexedDesc& desc) {
    current_graphics_state_.vertexBuffers.resize(0);
    for (size_t i = 0; i < vertex_buffer_slots_.size(); ++i) {
        if (vertex_buffer_active_[i]) {
            current_graphics_state_.vertexBuffers.push_back(vertex_buffer_slots_[i]);
        }
    }
    current_graphics_state_.setIndexBuffer(index_buffer_);

    current_graphics_state_.bindings.resize(0);
    const auto* pipeline = device_.get_pipeline(current_pipeline_);
    if (pipeline && !pipeline->binding_layouts.empty()) {
        for (const auto& layout_info : pipeline->binding_layouts) {
            nvrhi::BindingSetDesc set_desc;
            for (const auto& item : layout_info.items) {
                const auto key = std::make_pair(layout_info.set, item.binding);
                if (item.is_texture) {
                    auto it = bound_textures_.find(key);
                    if (it != bound_textures_.end()) {
                        const auto* tex = device_.get_texture(it->second);
                        if (tex && tex->texture) {
                            set_desc.addItem(nvrhi::BindingSetItem::Texture_SRV(item.binding, tex->texture));
                        }
                    }
                } else {
                    auto it = bound_uniforms_.find(key);
                    if (it != bound_uniforms_.end()) {
                        const auto* buf = device_.get_buffer(it->second.buffer);
                        if (buf && buf->buffer) {
                            const nvrhi::BufferRange range =
                                (it->second.size_bytes > 0)
                                    ? nvrhi::BufferRange(it->second.offset_bytes, it->second.size_bytes)
                                    : nvrhi::EntireBuffer;
                            set_desc.addItem(
                                nvrhi::BindingSetItem::ConstantBuffer(item.binding, buf->buffer, range));
                        }
                    }
                }
            }

            nvrhi::BindingSetHandle binding_set =
                device_.nvrhi_device()->createBindingSet(set_desc, layout_info.layout);
            if (binding_set) {
                current_graphics_state_.bindings.push_back(binding_set.Get());
                active_binding_sets_.push_back(std::move(binding_set));
            }
        }
    }

    nvrhi_cmd_->setGraphicsState(current_graphics_state_);

    nvrhi::DrawArguments args;
    args.vertexCount = desc.index_count;
    args.instanceCount = desc.instance_count;
    args.startIndexLocation = desc.first_index;
    args.startVertexLocation = static_cast<uint32_t>(desc.vertex_offset);
    args.startInstanceLocation = desc.first_instance;

    nvrhi_cmd_->drawIndexed(args);

    current_pass_draw_calls_++;
    current_pass_triangles_ += desc.index_count / 3;
}

void RhiCommandListVk::end_render_pass() {
    if (current_timer_query_) {
        nvrhi_cmd_->endTimerQuery(current_timer_query_);
    }

    pending_timings_.push_back(PendingTiming{
        .pass_name = std::move(current_pass_name_),
        .draw_calls = current_pass_draw_calls_,
        .triangles = current_pass_triangles_,
        .timer_query = current_timer_query_,
    });

    current_timer_query_ = nullptr;
    in_render_pass_ = false;
}

void RhiCommandListVk::end() {
    nvrhi_cmd_->close();
}

void RhiCommandListVk::resolve_timer_queries() {
    pass_timings_.clear();
    pass_timings_.reserve(pending_timings_.size());
    for (const auto& pending : pending_timings_) {
        f64 time_ms = 0.0;
        if (pending.timer_query && device_.poll_timer_query(pending.timer_query)) {
            time_ms = device_.get_timer_query_time_ms(pending.timer_query);
        }
        pass_timings_.push_back(GpuPassTiming{
            .pass_name = pending.pass_name,
            .gpu_time_ms = time_ms,
            .draw_calls = pending.draw_calls,
            .triangles = pending.triangles,
        });
    }
}

} // namespace yr::rhi
