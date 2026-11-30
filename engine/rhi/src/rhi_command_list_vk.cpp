#include "rhi_command_list_vk.hpp"
#include "rhi_device_vk.hpp"
#include "rhi_format_utils.hpp"

#include <algorithm>
#include <limits>
#include <utility>

namespace yr::rhi {

RhiCommandListVk::RhiCommandListVk(RhiDeviceVk& device, nvrhi::CommandListHandle nvrhi_cmd)
    : device_(device), nvrhi_cmd_(std::move(nvrhi_cmd)) {
}

void RhiCommandListVk::set_error(ErrorCode code, std::string message) {
    if (!recorded_error_.has_value()) {
        recorded_error_ = Error{.code = code, .message = std::move(message), .detail = {}};
    }
}

void RhiCommandListVk::begin() {
    recorded_error_.reset();
    in_render_pass_ = false;
    is_closed_ = false;
    current_pipeline_ = PipelineHandle{};
    current_graphics_state_ = nvrhi::GraphicsState{};
    active_framebuffers_.clear();
    active_binding_sets_.clear();
    retained_resources_.clear();
    bound_uniforms_.clear();
    bound_textures_.clear();
    vertex_buffer_active_.fill(false);
    index_buffer_ = nvrhi::IndexBufferBinding{};
    pending_timings_.clear();
    pass_timings_.clear();

    if (!nvrhi_cmd_) {
        is_open_ = false;
        set_error(ErrorCode::RhiError, "Underlying NVRHI command list is null.");
        return;
    }

    nvrhi_cmd_->open();
    is_open_ = true;
}

void RhiCommandListVk::begin_render_pass(const RenderPassDesc& desc) {
    if (!is_open_ || is_closed_) {
        set_error(ErrorCode::InvalidArgument, "Command list must be open to begin a render pass.");
        return;
    }
    if (in_render_pass_) {
        set_error(ErrorCode::InvalidArgument, "Nested render passes are not supported.");
        return;
    }
    if (desc.color_targets.empty() && !desc.depth_target.is_valid()) {
        set_error(ErrorCode::InvalidArgument, "Render pass requires at least one color or depth target.");
        return;
    }

    nvrhi::FramebufferDesc fb_desc;
    for (const auto& handle : desc.color_targets) {
        const auto* tex = device_.get_texture(handle);
        if (!tex || !tex->texture) {
            set_error(ErrorCode::InvalidArgument, "Invalid color render target texture handle.");
            return;
        }
        if (!tex->desc.render_target || is_depth_format(tex->desc.format)) {
            set_error(ErrorCode::InvalidArgument,
                      "Color attachment texture was not created as a color render target.");
            return;
        }
        fb_desc.addColorAttachment(tex->texture);
        retained_resources_.push_back(tex->texture);
    }

    if (desc.depth_target.is_valid()) {
        const auto* depth_tex = device_.get_texture(desc.depth_target);
        if (!depth_tex || !depth_tex->texture) {
            set_error(ErrorCode::InvalidArgument, "Invalid depth target texture handle.");
            return;
        }
        if (!is_depth_format(depth_tex->desc.format)) {
            set_error(ErrorCode::InvalidArgument, "Depth attachment does not have a depth format.");
            return;
        }
        fb_desc.setDepthAttachment(depth_tex->texture);
        retained_resources_.push_back(depth_tex->texture);
    }

    nvrhi::FramebufferHandle fb = device_.nvrhi_device()->createFramebuffer(fb_desc);
    if (!fb) {
        set_error(ErrorCode::RhiError, "Failed to create NVRHI framebuffer for render pass.");
        return;
    }

    in_render_pass_ = true;
    current_pass_name_ = desc.debug_name.empty() ? "RenderPass" : desc.debug_name;
    current_pass_draw_calls_ = 0;
    current_pass_triangles_ = 0;

    current_timer_query_ = device_.create_timer_query();
    if (current_timer_query_) {
        nvrhi_cmd_->beginTimerQuery(current_timer_query_);
    }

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
    if (w == 0 || h == 0) {
        const auto& fb_info = fb->getFramebufferInfo();
        w = fb_info.width;
        h = fb_info.height;
    }
    if (w == 0 || h == 0) {
        set_error(ErrorCode::InvalidArgument, "Render pass viewport dimensions cannot be zero.");
        return;
    }

    current_graphics_state_.setViewport(
        nvrhi::ViewportState().addViewportAndScissorRect(
            nvrhi::Viewport(0.0f, static_cast<float>(w), 0.0f, static_cast<float>(h), 0.0f, 1.0f)));
}

void RhiCommandListVk::set_pipeline(PipelineHandle pipeline) {
    if (!is_open_ || is_closed_) {
        set_error(ErrorCode::InvalidArgument, "Command list must be open to set pipeline.");
        return;
    }
    const auto* p = device_.get_pipeline(pipeline);
    if (!p || !p->pipeline) {
        set_error(ErrorCode::InvalidArgument, "Invalid pipeline handle.");
        return;
    }
    current_pipeline_ = pipeline;
    retained_resources_.push_back(p->pipeline);
    current_graphics_state_.setPipeline(p->pipeline);
}

void RhiCommandListVk::set_vertex_buffer(u32 slot, BufferHandle buffer, u64 offset_bytes) {
    if (!is_open_ || is_closed_) {
        set_error(ErrorCode::InvalidArgument, "Command list must be open to set vertex buffer.");
        return;
    }
    if (slot >= vertex_buffer_slots_.size()) {
        set_error(ErrorCode::InvalidArgument, "Vertex buffer slot exceeds maximum supported slots.");
        return;
    }
    const auto* b = device_.get_buffer(buffer);
    if (!b || !b->buffer) {
        set_error(ErrorCode::InvalidArgument, "Invalid vertex buffer handle.");
        return;
    }
    if (!b->desc.vertex_buffer) {
        set_error(ErrorCode::InvalidArgument, "Buffer was not created with vertex_buffer usage.");
        return;
    }
    if (offset_bytes >= b->desc.size_bytes) {
        set_error(ErrorCode::InvalidArgument, "Vertex buffer offset exceeds buffer size.");
        return;
    }
    retained_resources_.push_back(b->buffer);
    vertex_buffer_slots_[slot] = nvrhi::VertexBufferBinding()
                                     .setBuffer(b->buffer)
                                     .setSlot(slot)
                                     .setOffset(offset_bytes);
    vertex_buffer_active_[slot] = true;
}

void RhiCommandListVk::set_index_buffer(BufferHandle buffer, u64 offset_bytes, bool index_32bit) {
    if (!is_open_ || is_closed_) {
        set_error(ErrorCode::InvalidArgument, "Command list must be open to set index buffer.");
        return;
    }
    const auto* b = device_.get_buffer(buffer);
    if (!b || !b->buffer) {
        set_error(ErrorCode::InvalidArgument, "Invalid index buffer handle.");
        return;
    }
    if (!b->desc.index_buffer) {
        set_error(ErrorCode::InvalidArgument, "Buffer was not created with index_buffer usage.");
        return;
    }
    if (offset_bytes >= b->desc.size_bytes || offset_bytes > std::numeric_limits<uint32_t>::max()) {
        set_error(ErrorCode::InvalidArgument, "Index buffer offset is out of range.");
        return;
    }
    retained_resources_.push_back(b->buffer);
    index_buffer_ = nvrhi::IndexBufferBinding()
                        .setBuffer(b->buffer)
                        .setOffset(static_cast<uint32_t>(offset_bytes))
                        .setFormat(index_32bit ? nvrhi::Format::R32_UINT : nvrhi::Format::R16_UINT);
}

void RhiCommandListVk::set_uniform_buffer(u32 set, u32 binding, BufferHandle buffer,
                                          u64 offset_bytes, u64 size_bytes) {
    if (!is_open_ || is_closed_) {
        set_error(ErrorCode::InvalidArgument, "Command list must be open to set uniform buffer.");
        return;
    }
    const auto* b = device_.get_buffer(buffer);
    if (!b || !b->buffer) {
        set_error(ErrorCode::InvalidArgument, "Invalid uniform buffer handle.");
        return;
    }
    if (!b->desc.uniform_buffer) {
        set_error(ErrorCode::InvalidArgument, "Buffer was not created with uniform_buffer usage.");
        return;
    }
    const u64 min_align = std::max<u64>(
        device_.min_ubo_offset_alignment(),
        nvrhi::c_ConstantBufferOffsetSizeAlignment);
    if ((offset_bytes % min_align) != 0) {
        set_error(ErrorCode::InvalidArgument,
                  "Uniform buffer offset does not satisfy alignment requirements.");
        return;
    }
    if (offset_bytes >= b->desc.size_bytes) {
        set_error(ErrorCode::InvalidArgument, "Uniform buffer offset exceeds buffer size.");
        return;
    }
    if (size_bytes > b->desc.size_bytes - offset_bytes) {
        set_error(ErrorCode::InvalidArgument, "Uniform buffer range exceeds buffer size.");
        return;
    }
    retained_resources_.push_back(b->buffer);
    bound_uniforms_[{set, binding}] = BoundUniform{
        .buffer = buffer,
        .offset_bytes = offset_bytes,
        .size_bytes = size_bytes,
    };
}

void RhiCommandListVk::set_texture(u32 set, u32 binding, TextureHandle texture) {
    if (!is_open_ || is_closed_) {
        set_error(ErrorCode::InvalidArgument, "Command list must be open to set texture.");
        return;
    }
    const auto* t = device_.get_texture(texture);
    if (!t || !t->texture) {
        set_error(ErrorCode::InvalidArgument, "Invalid texture handle.");
        return;
    }
    retained_resources_.push_back(t->texture);
    bound_textures_[{set, binding}] = texture;
}

void RhiCommandListVk::draw_indexed(const DrawIndexedDesc& desc) {
    if (recorded_error_.has_value()) {
        return;
    }
    if (!is_open_ || is_closed_ || !in_render_pass_) {
        set_error(ErrorCode::InvalidArgument,
                  "draw_indexed requires an open command list inside an active render pass.");
        return;
    }
    if (!index_buffer_.buffer) {
        set_error(ErrorCode::InvalidArgument, "No index buffer bound for draw_indexed.");
        return;
    }

    const auto* pipeline = device_.get_pipeline(current_pipeline_);
    if (!pipeline || !pipeline->pipeline) {
        set_error(ErrorCode::InvalidArgument, "No valid graphics pipeline bound for draw_indexed.");
        return;
    }

    current_graphics_state_.vertexBuffers.resize(0);
    for (size_t i = 0; i < vertex_buffer_slots_.size(); ++i) {
        if (vertex_buffer_active_[i]) {
            current_graphics_state_.vertexBuffers.push_back(vertex_buffer_slots_[i]);
        }
    }
    current_graphics_state_.setIndexBuffer(index_buffer_);

    current_graphics_state_.bindings.resize(0);
    if (!pipeline->binding_layouts.empty()) {
        for (const auto& layout_info : pipeline->binding_layouts) {
            nvrhi::BindingSetDesc set_desc;
            for (const auto& item : layout_info.items) {
                const auto key = std::make_pair(layout_info.set, item.binding);
                if (item.is_texture) {
                    auto it = bound_textures_.find(key);
                    if (it == bound_textures_.end()) {
                        set_error(ErrorCode::InvalidArgument,
                                  "Missing texture binding for draw_indexed.");
                        return;
                    }
                    const auto* tex = device_.get_texture(it->second);
                    if (!tex || !tex->texture) {
                        set_error(ErrorCode::InvalidArgument,
                                  "Bound texture handle is invalid or destroyed.");
                        return;
                    }
                    retained_resources_.push_back(tex->texture);
                    set_desc.addItem(nvrhi::BindingSetItem::Texture_SRV(item.binding, tex->texture));
                } else {
                    auto it = bound_uniforms_.find(key);
                    if (it == bound_uniforms_.end()) {
                        set_error(ErrorCode::InvalidArgument,
                                  "Missing uniform buffer binding for draw_indexed.");
                        return;
                    }
                    const auto* buf = device_.get_buffer(it->second.buffer);
                    if (!buf || !buf->buffer) {
                        set_error(ErrorCode::InvalidArgument,
                                  "Bound uniform buffer handle is invalid or destroyed.");
                        return;
                    }
                    const u64 offset = it->second.offset_bytes;
                    const u64 size = it->second.size_bytes;
                    if (offset >= buf->desc.size_bytes || size > buf->desc.size_bytes - offset) {
                        set_error(ErrorCode::InvalidArgument,
                                  "Bound uniform buffer range exceeds buffer size.");
                        return;
                    }
                    const nvrhi::BufferRange range =
                        (offset == 0 && size == 0)
                            ? nvrhi::EntireBuffer
                            : nvrhi::BufferRange(
                                  offset,
                                  (size > 0) ? size : (buf->desc.size_bytes - offset));
                    retained_resources_.push_back(buf->buffer);
                    set_desc.addItem(
                        nvrhi::BindingSetItem::ConstantBuffer(item.binding, buf->buffer, range));
                }
            }

            nvrhi::BindingSetHandle binding_set =
                device_.nvrhi_device()->createBindingSet(set_desc, layout_info.layout);
            if (!binding_set) {
                set_error(ErrorCode::RhiError, "Failed to create NVRHI binding set for draw_indexed.");
                return;
            }
            current_graphics_state_.bindings.push_back(binding_set.Get());
            active_binding_sets_.push_back(std::move(binding_set));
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
    if (!is_open_ || is_closed_ || !in_render_pass_) {
        set_error(ErrorCode::InvalidArgument, "end_render_pass called without an active render pass.");
        return;
    }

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
    if (!is_open_ || is_closed_) {
        set_error(ErrorCode::InvalidArgument, "Command list is not open.");
        return;
    }
    if (in_render_pass_) {
        set_error(ErrorCode::InvalidArgument, "Command list ended while a render pass was still active.");
    }
    if (nvrhi_cmd_) {
        nvrhi_cmd_->close();
    }
    is_open_ = false;
    is_closed_ = true;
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
