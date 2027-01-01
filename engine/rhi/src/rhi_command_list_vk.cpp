#include "rhi_command_list_vk.hpp"
#include "rhi_device_vk.hpp"
#include "rhi_format_utils.hpp"

#include <algorithm>
#include <bit>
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

RhiCommandListVk::~RhiCommandListVk() {
    set_recording(false);
    if (recycle_) {
        device_.recycle_command_list(std::move(nvrhi_cmd_));
    }
}

void RhiCommandListVk::begin() {
    recorded_error_.reset();
    in_render_pass_ = false;
    is_closed_ = false;
    current_pipeline_ = PipelineHandle{};
    wireframe_override_ = false;
    orthographic_ = false;
    bound_compute_ = nullptr;
    current_compute_pipeline_ = ComputePipelineHandle{};
    current_meshlet_pipeline_ = MeshletPipelineHandle{};
    bound_accel_structs_.clear();
    current_graphics_state_ = nvrhi::GraphicsState{};
    active_framebuffers_.clear();
    active_binding_sets_.clear();
    retained_resources_.clear();
    bound_uniforms_.clear();
    bound_storage_buffers_.clear();
    bound_textures_.clear();
    bound_storage_textures_.clear();
    bound_samplers_.clear();
    vertex_buffer_active_.fill(false);
    index_buffer_ = nvrhi::IndexBufferBinding{};
    pending_timings_.clear();
    copied_buffers_.clear();
    pass_timings_.clear();
    recorded_ops_.clear();
    volatile_ops_ = {};
    volatile_writes_.clear();
    volatile_restates_.clear();
    recorded_graphics_states_.clear();
    recorded_dispatches_.clear();
    volatile_prev_sets_.clear();
    volatile_sources_.clear();
    volatile_bind_point_.reset();
    volatile_slot_writes_.clear();

    if (!nvrhi_cmd_) {
        is_open_ = false;
        set_error(ErrorCode::RhiError, "Underlying NVRHI command list is null.");
        return;
    }

    is_open_ = true;
    set_recording(true);
}

void RhiCommandListVk::set_recording(bool recording) noexcept {
    // ECR-R01: user lists between begin() and end() hold upload-arena slices of the current
    // completed epoch; the device must not advance that epoch until they are closed.
    if (internal_ || recording == counted_recording_) return;
    counted_recording_ = recording;
    device_.note_user_list_recording(recording);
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

    const nvrhi::TextureSubresourceSet color_sub(
        desc.color_mip_level, 1, desc.color_array_slice, 1);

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
        if (desc.color_mip_level >= tex->desc.mip_levels ||
            desc.color_array_slice >= tex->desc.array_size) {
            set_error(ErrorCode::InvalidArgument,
                      "Color attachment mip level or array slice out of bounds.");
            return;
        }
        fb_desc.addColorAttachment(tex->texture, color_sub);
        retained_resources_.push_back(tex->texture);
    }

    const nvrhi::TextureSubresourceSet depth_sub(
        desc.depth_mip_level, 1, desc.depth_array_slice, 1);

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
        if (desc.depth_mip_level >= depth_tex->desc.mip_levels ||
            desc.depth_array_slice >= depth_tex->desc.array_size) {
            set_error(ErrorCode::InvalidArgument,
                      "Depth attachment mip level or array slice out of bounds.");
            return;
        }
        fb_desc.setDepthAttachment(depth_tex->texture, depth_sub);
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
        nvrhi::TimerQueryHandle timer = current_timer_query_;
        recorded_ops_.push_back([timer](nvrhi::ICommandList& cmd) {
            cmd.beginTimerQuery(timer);
        });
    }

    active_framebuffers_.push_back(fb);
    current_graphics_state_.setFramebuffer(fb);

    for (size_t i = 0; i < desc.color_targets.size(); ++i) {
        if (i < desc.clear_colors.size() && desc.clear_colors[i].should_clear) {
            const auto* tex = device_.get_texture(desc.color_targets[i]);
            if (tex && tex->texture) {
                const auto& cc = desc.clear_colors[i];
                nvrhi::TextureHandle color_tex = tex->texture;
                const nvrhi::Color clear_val(cc.rgba[0], cc.rgba[1], cc.rgba[2], cc.rgba[3]);
                const bool integer = tex->desc.format == Format::R32_UINT;
                recorded_ops_.push_back(
                    [color_tex, color_sub, clear_val, integer](nvrhi::ICommandList& cmd) {
                        if (integer) {
                            cmd.clearTextureUInt(color_tex, color_sub, static_cast<u32>(clear_val.r));
                        } else {
                            cmd.clearTextureFloat(color_tex, color_sub, clear_val);
                        }
                    });
            }
        }
    }

    if (desc.depth_target.is_valid() && desc.clear_depth) {
        const auto* depth_tex = device_.get_texture(desc.depth_target);
        if (depth_tex && depth_tex->texture) {
            nvrhi::TextureHandle d_tex = depth_tex->texture;
            const f32 clear_depth_val = desc.depth_clear_value;
            recorded_ops_.push_back(
                [d_tex, depth_sub, clear_depth_val](nvrhi::ICommandList& cmd) {
                    cmd.clearDepthStencilTexture(
                        d_tex, depth_sub, true, clear_depth_val, false, 0);
                });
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

void RhiCommandListVk::set_viewport_rect(u32 x, u32 y, u32 width, u32 height) {
    if (!in_render_pass_ || width == 0 || height == 0) {
        set_error(ErrorCode::InvalidArgument, "set_viewport_rect needs an open render pass and a non-empty rectangle.");
        return;
    }
    current_graphics_state_.setViewport(nvrhi::ViewportState().addViewportAndScissorRect(
        nvrhi::Viewport(static_cast<float>(x), static_cast<float>(x + width), static_cast<float>(y),
                        static_cast<float>(y + height), 0.0f, 1.0f)));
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
    nvrhi::IGraphicsPipeline* bound = p->pipeline;
    if (wireframe_override_ || orthographic_) {
        auto twin = device_.graphics_twin(pipeline, wireframe_override_, orthographic_);
        if (!twin) {
            set_error(twin.error().code, twin.error().message);
            return;
        }
        bound = *twin;
    }
    current_pipeline_ = pipeline;
    retained_resources_.push_back(bound);
    current_graphics_state_.setPipeline(bound);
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
    bound_uniforms_[{set, binding}] = BoundBufferRange{
        .buffer = buffer,
        .offset_bytes = offset_bytes,
        .size_bytes = size_bytes,
    };
}

void RhiCommandListVk::set_texture(u32 set, u32 binding, TextureHandle texture) {
    set_texture_subresource(set, binding, texture, TextureSubresource{.all_subresources = true});
}

void RhiCommandListVk::set_sampler(u32 set, u32 binding, SamplerHandle sampler) {
    if (!is_open_ || is_closed_) {
        set_error(ErrorCode::InvalidArgument, "Command list must be open to set sampler.");
        return;
    }
    const auto* s = device_.get_sampler(sampler);
    if (!s || !s->sampler) {
        set_error(ErrorCode::InvalidArgument, "Invalid sampler handle.");
        return;
    }
    retained_resources_.push_back(s->sampler);
    bound_samplers_[{set, binding}] = sampler;
}

void RhiCommandListVk::set_texture_subresource(u32 set, u32 binding, TextureHandle texture,
                                             TextureSubresource subresource) {
    if (!is_open_ || is_closed_) {
        set_error(ErrorCode::InvalidArgument, "Command list must be open to set texture.");
        return;
    }
    const auto* t = device_.get_texture(texture);
    if (!t || !t->texture) {
        set_error(ErrorCode::InvalidArgument, "Invalid texture handle.");
        return;
    }
    if (!subresource.all_subresources) {
        if (subresource.mip_levels == 0 || subresource.array_slices == 0 ||
            subresource.base_mip >= t->desc.mip_levels ||
            subresource.base_array_slice >= t->desc.array_size) {
            set_error(ErrorCode::InvalidArgument, "Texture SRV subresource out of bounds.");
            return;
        }
    }
    retained_resources_.push_back(t->texture);
    bound_textures_[{set, binding}] = BoundTextureSrv{
        .texture = texture,
        .subresource = subresource,
    };
}

void RhiCommandListVk::set_storage_texture(u32 set, u32 binding, TextureHandle texture,
                                           u32 mip_level, u32 array_slice) {
    if (!is_open_ || is_closed_) {
        set_error(ErrorCode::InvalidArgument, "Command list must be open to set storage texture.");
        return;
    }
    const auto* t = device_.get_texture(texture);
    if (!t || !t->texture) {
        set_error(ErrorCode::InvalidArgument, "Invalid storage texture handle.");
        return;
    }
    if (!t->desc.uav) {
        set_error(ErrorCode::InvalidArgument,
                  "Texture bound as UAV was not created with uav = true.");
        return;
    }
    if (mip_level >= t->desc.mip_levels ||
        (array_slice != std::numeric_limits<u32>::max() && array_slice >= t->desc.array_size)) {
        set_error(ErrorCode::InvalidArgument, "Storage texture subresource out of bounds.");
        return;
    }
    retained_resources_.push_back(t->texture);
    bound_storage_textures_[{set, binding}] = BoundTextureUav{
        .texture = texture,
        .mip_level = mip_level,
        .array_slice = array_slice,
    };
}

void RhiCommandListVk::set_storage_buffer(u32 set, u32 binding, BufferHandle buffer,
                                          u64 offset_bytes, u64 size_bytes) {
    if (!is_open_ || is_closed_) {
        set_error(ErrorCode::InvalidArgument, "Command list must be open to set storage buffer.");
        return;
    }
    const auto* b = device_.get_buffer(buffer);
    if (!b || !b->buffer) {
        set_error(ErrorCode::InvalidArgument, "Invalid storage buffer handle.");
        return;
    }
    if (!b->desc.storage_buffer) {
        set_error(ErrorCode::InvalidArgument,
                  "Buffer was not created with storage_buffer usage.");
        return;
    }
    if (offset_bytes >= b->desc.size_bytes || size_bytes > b->desc.size_bytes - offset_bytes) {
        set_error(ErrorCode::InvalidArgument, "Storage buffer range exceeds buffer bounds.");
        return;
    }
    retained_resources_.push_back(b->buffer);
    bound_storage_buffers_[{set, binding}] = BoundBufferRange{
        .buffer = buffer,
        .offset_bytes = offset_bytes,
        .size_bytes = size_bytes,
    };
}

bool RhiCommandListVk::build_binding_sets(const std::vector<BindingSetLayoutInfo>& layouts,
                                            nvrhi::BindingSetVector& out_sets,
                                            std::string_view op_name,
                                            BindPoint bind_point) {
    out_sets.resize(0);
    volatile_ops_ = VolatileOps{.write_begin = static_cast<u32>(volatile_writes_.size()),
                                .restate_begin = static_cast<u32>(volatile_restates_.size())};
    if (volatile_bind_point_ != bind_point) {
        volatile_sources_.clear(); // that bind point may hold older versions: rewrite (and rebind)
        volatile_prev_sets_.clear(); // NVRHI resets the other bind points' state on a switch
        volatile_bind_point_ = bind_point;
    }
    // Scratch reused across calls (inner cbs vectors keep their capacity).
    std::vector<VolatilePrevSet>& current_sets = scratch_sets_;
    std::vector<u8>& set_flags = scratch_set_flags_; // bit0 handle changed, bit1 old key changed, bit2 has UAVs
    set_flags.clear();
    usize set_count = 0;
    for (const auto& layout_info : layouts) {
        // NVRHI's BindingSetDesc holds a std::vector: one scratch desc per set index keeps its
        // capacity, so a draw no longer reallocates its binding list.
        if (set_count == scratch_set_descs_.size()) {
            scratch_set_descs_.emplace_back();
        }
        nvrhi::BindingSetDesc& set_desc = scratch_set_descs_[set_count];
        set_desc.bindings.clear();
        set_desc.trackLiveness = true;
        if (set_count == current_sets.size()) {
            current_sets.emplace_back();
        }
        VolatilePrevSet& current = current_sets[set_count];
        current.set = nullptr;
        current.cbs.clear();
        bool has_uavs = false;
        for (const auto& item : layout_info.items) {
            const auto key = std::make_pair(layout_info.set, item.binding);
            const BindingKind kind = resolve_binding_kind(item);
            has_uavs = has_uavs || kind == BindingKind::TextureUav || kind == BindingKind::StorageBufferUav;

            switch (kind) {
            case BindingKind::TextureSrv: {
                auto it = bound_textures_.find(key);
                if (it == bound_textures_.end()) {
                    set_error(ErrorCode::InvalidArgument,
                              "Missing texture SRV binding for " + std::string(op_name));
                    return false;
                }
                const auto* tex = device_.get_texture(it->second.texture);
                if (!tex || !tex->texture) {
                    set_error(ErrorCode::InvalidArgument,
                              "Bound texture SRV handle is invalid or destroyed.");
                    return false;
                }
                retained_resources_.push_back(tex->texture);
                const TextureSubresource& sub = it->second.subresource;
                const nvrhi::TextureSubresourceSet nvrhi_sub =
                    sub.all_subresources
                        ? nvrhi::AllSubresources
                        : nvrhi::TextureSubresourceSet(
                              static_cast<nvrhi::MipLevel>(sub.base_mip),
                              static_cast<nvrhi::MipLevel>(sub.mip_levels),
                              static_cast<nvrhi::ArraySlice>(sub.base_array_slice),
                              static_cast<nvrhi::ArraySlice>(sub.array_slices));
                set_desc.addItem(nvrhi::BindingSetItem::Texture_SRV(
                    item.binding, tex->texture, nvrhi::Format::UNKNOWN, nvrhi_sub,
                    item.slice_as_2d ? nvrhi::TextureDimension::Texture2D : nvrhi::TextureDimension::Unknown));
                break;
            }
            case BindingKind::TextureUav: {
                auto it = bound_storage_textures_.find(key);
                if (it == bound_storage_textures_.end()) {
                    set_error(ErrorCode::InvalidArgument,
                              "Missing texture UAV binding for " + std::string(op_name));
                    return false;
                }
                const auto* tex = device_.get_texture(it->second.texture);
                if (!tex || !tex->texture) {
                    set_error(ErrorCode::InvalidArgument,
                              "Bound texture UAV handle is invalid or destroyed.");
                    return false;
                }
                retained_resources_.push_back(tex->texture);
                const u32 slice = it->second.array_slice;
                const bool all_slices = (slice == std::numeric_limits<u32>::max());
                const nvrhi::TextureSubresourceSet nvrhi_sub(
                    static_cast<nvrhi::MipLevel>(it->second.mip_level),
                    1,
                    all_slices ? 0 : static_cast<nvrhi::ArraySlice>(slice),
                    all_slices ? static_cast<nvrhi::ArraySlice>(tex->desc.array_size) : 1);
                set_desc.addItem(nvrhi::BindingSetItem::Texture_UAV(
                    item.binding, tex->texture, nvrhi::Format::UNKNOWN, nvrhi_sub,
                    item.slice_as_2d ? nvrhi::TextureDimension::Texture2D : nvrhi::TextureDimension::Unknown));
                break;
            }
            case BindingKind::Sampler: {
                auto it = bound_samplers_.find(key);
                if (it == bound_samplers_.end()) {
                    set_error(ErrorCode::InvalidArgument,
                              "Missing sampler binding for " + std::string(op_name));
                    return false;
                }
                const auto* sam = device_.get_sampler(it->second);
                if (!sam || !sam->sampler) {
                    set_error(ErrorCode::InvalidArgument,
                              "Bound sampler handle is invalid or destroyed.");
                    return false;
                }
                retained_resources_.push_back(sam->sampler);
                set_desc.addItem(nvrhi::BindingSetItem::Sampler(item.binding, sam->sampler));
                break;
            }
            case BindingKind::StorageBufferSrv:
            case BindingKind::StorageBufferUav: {
                auto it = bound_storage_buffers_.find(key);
                if (it == bound_storage_buffers_.end()) {
                    set_error(ErrorCode::InvalidArgument,
                              "Missing storage buffer binding for " + std::string(op_name));
                    return false;
                }
                const auto* buf = device_.get_buffer(it->second.buffer);
                if (!buf || !buf->buffer) {
                    set_error(ErrorCode::InvalidArgument,
                              "Bound storage buffer handle is invalid or destroyed.");
                    return false;
                }
                const u64 offset = it->second.offset_bytes;
                const u64 size = it->second.size_bytes;
                if (offset >= buf->desc.size_bytes || size > buf->desc.size_bytes - offset) {
                    set_error(ErrorCode::InvalidArgument,
                              "Bound storage buffer range exceeds buffer size.");
                    return false;
                }
                const nvrhi::BufferRange range =
                    (offset == 0 && size == 0)
                        ? nvrhi::EntireBuffer
                        : nvrhi::BufferRange(
                              offset, (size > 0) ? size : (buf->desc.size_bytes - offset));
                retained_resources_.push_back(buf->buffer);
                set_desc.addItem(kind == BindingKind::StorageBufferUav
                                     ? nvrhi::BindingSetItem::RawBuffer_UAV(
                                           item.binding, buf->buffer, range)
                                     : nvrhi::BindingSetItem::RawBuffer_SRV(
                                           item.binding, buf->buffer, range));
                break;
            }
            case BindingKind::AccelStruct: {
                auto it = bound_accel_structs_.find(key);
                const auto* as = it == bound_accel_structs_.end()
                                     ? nullptr
                                     : device_.get_accel_struct(it->second);
                if (!as || !as->as) {
                    set_error(ErrorCode::InvalidArgument,
                              "Missing or invalid acceleration structure binding for " +
                                  std::string(op_name));
                    return false;
                }
                retained_resources_.push_back(as->as);
                set_desc.addItem(nvrhi::BindingSetItem::RayTracingAccelStruct(
                    item.binding, as->as.Get()));
                break;
            }
            case BindingKind::ConstantBuffer:
            default: {
                auto it = bound_uniforms_.find(key);
                if (it == bound_uniforms_.end()) {
                    set_error(ErrorCode::InvalidArgument,
                              "Missing uniform buffer binding for " + std::string(op_name));
                    return false;
                }
                const auto* buf = device_.get_buffer(it->second.buffer);
                if (!buf || !buf->buffer) {
                    set_error(ErrorCode::InvalidArgument,
                              "Bound uniform buffer handle is invalid or destroyed.");
                    return false;
                }
                const u64 offset = it->second.offset_bytes;
                const u64 size = it->second.size_bytes;
                if (offset >= buf->desc.size_bytes || size > buf->desc.size_bytes - offset) {
                    set_error(ErrorCode::InvalidArgument,
                              "Bound uniform buffer range exceeds buffer size.");
                    return false;
                }
                if (layout_info.volatile_cbs) {
                    if (!buf->cpu_shadow) {
                        set_error(ErrorCode::InvalidArgument,
                                  "Constant buffer binding needs a buffer created with uniform_buffer.");
                        return false;
                    }
                    // A shader reads at most maxUniformBufferRange of a constant buffer (capped at
                    // 64 KiB: size classes stay <= 64 KiB). An explicit larger range is an error, as
                    // it was for plain constant buffers; a whole-buffer binding sees its first 64 KiB.
                    const u64 max_range = device_.max_constant_buffer_range();
                    if (size > max_range) {
                        set_error(ErrorCode::InvalidArgument,
                                  "Bound uniform buffer range exceeds maxUniformBufferRange.");
                        return false;
                    }
                    const u64 bytes = (size > 0) ? size : (std::min)(buf->desc.size_bytes - offset, max_range);
                    const auto slot = std::make_tuple(layout_info.set, item.binding,
                                                      (std::max)(std::bit_ceil(bytes), u64{256}));
                    u32& writes = volatile_slot_writes_[slot];
                    const auto [set_idx, binding_idx, size_class] = slot;
                    nvrhi::IBuffer* dst = device_.volatile_constant_buffer(
                        set_idx, binding_idx, size_class, writes / RhiDeviceVk::volatile_versions_per_list(size_class));
                    if (!dst) {
                        set_error(ErrorCode::RhiError, "Failed to create a volatile constant buffer.");
                        return false;
                    }
                    const std::tuple<const void*, u64, u64> source{buf->cpu_shadow.get(), offset, bytes};
                    auto [latest, inserted] = volatile_sources_.try_emplace(dst, source);
                    if (inserted || latest->second != source) {
                        latest->second = source;
                        ++writes;
                        volatile_writes_.push_back(VolatileWrite{
                            .dst = dst, .src = buf->cpu_shadow, .offset_bytes = offset, .size_bytes = bytes});
                        ++volatile_ops_.write_count;
                    }
                    // Kept alive like a plain constant buffer: current.cbs compares raw pointers.
                    retained_resources_.push_back(buf->buffer);
                    current.cbs.emplace_back(buf->buffer.Get(), offset, size);
                    set_desc.addItem(nvrhi::BindingSetItem::ConstantBuffer(item.binding, dst));
                    break;
                }
                const nvrhi::BufferRange range =
                    (offset == 0 && size == 0)
                        ? nvrhi::EntireBuffer
                        : nvrhi::BufferRange(
                              offset, (size > 0) ? size : (buf->desc.size_bytes - offset));
                retained_resources_.push_back(buf->buffer);
                set_desc.addItem(
                    nvrhi::BindingSetItem::ConstantBuffer(item.binding, buf->buffer, range));
                break;
            }
            }
        }

        nvrhi::BindingSetHandle binding_set =
            device_.get_or_create_binding_set(set_desc, layout_info.layout);
        if (!binding_set) {
            set_error(ErrorCode::RhiError,
                      "Failed to create NVRHI binding set for " + std::string(op_name));
            return false;
        }
        out_sets.push_back(binding_set.Get());
        current.set = binding_set.Get();
        const usize i = set_count++;
        const bool handle_changed = i >= volatile_prev_sets_.size() || volatile_prev_sets_[i].set != current.set;
        const bool key_changed = handle_changed || volatile_prev_sets_[i].cbs != current.cbs;
        set_flags.push_back(static_cast<u8>((handle_changed ? 1u : 0u) | (key_changed ? 2u : 0u) | (has_uavs ? 4u : 0u)));
        active_binding_sets_.push_back(std::move(binding_set));
    }
    current_sets.resize(set_count); // shrinks only when the set count drops (rare)
    // Mirror NVRHI's insertResourceBarriersForBindingSets as if the old keys were the handles:
    // when any old key changed, changed sets and sets with UAVs get their states re-required.
    const bool size_changed = current_sets.size() != volatile_prev_sets_.size();
    const bool any_handle = size_changed || std::ranges::any_of(set_flags, [](u8 f) { return (f & 1u) != 0; });
    const bool any_key = any_handle || std::ranges::any_of(set_flags, [](u8 f) { return (f & 2u) != 0; });
    if (any_key) {
        for (usize i = 0; i < set_flags.size(); ++i) {
            const u8 f = set_flags[i];
            const bool nvrhi_restates = any_handle && ((f & 1u) != 0 || (f & 4u) != 0);
            const bool old_restated = (f & 2u) != 0 || (f & 4u) != 0;
            if (old_restated && !nvrhi_restates) {
                volatile_restates_.push_back(current_sets[i].set);
                ++volatile_ops_.restate_count;
            }
        }
    }
    std::swap(volatile_prev_sets_, scratch_sets_);
    return true;
}

void RhiCommandListVk::draw_indexed(const DrawIndexedDesc& desc) {
    const DiagScope diag(*this, "draw_indexed", desc.index_count, desc.instance_count);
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

    if (!build_binding_sets(pipeline->binding_layouts, current_graphics_state_.bindings, "draw_indexed",
                            BindPoint::Graphics)) {
        return;
    }

    nvrhi::DrawArguments args;
    args.vertexCount = desc.index_count;
    args.instanceCount = desc.instance_count;
    args.startIndexLocation = desc.first_index;
    args.startVertexLocation = static_cast<uint32_t>(desc.vertex_offset);
    args.startInstanceLocation = desc.first_instance;

    const u32 state_index = stash_graphics_state(current_graphics_state_);
    recorded_ops_.push_back([this, vol = volatile_ops_, state_index, args](nvrhi::ICommandList& cmd) {
        apply_volatile_ops(cmd, vol);
        cmd.setGraphicsState(recorded_graphics_states_[state_index]);
        cmd.drawIndexed(args);
    });

    current_pass_draw_calls_++;
    current_pass_triangles_ += static_cast<u64>(desc.index_count / 3) * desc.instance_count;
}

void RhiCommandListVk::draw(const DrawDesc& desc) {
    const DiagScope diag(*this, "draw", desc.vertex_count, desc.instance_count);
    if (recorded_error_.has_value()) {
        return;
    }
    if (!is_open_ || is_closed_ || !in_render_pass_) {
        set_error(ErrorCode::InvalidArgument,
                  "draw requires an open command list inside an active render pass.");
        return;
    }

    const auto* pipeline = device_.get_pipeline(current_pipeline_);
    if (!pipeline || !pipeline->pipeline) {
        set_error(ErrorCode::InvalidArgument, "No valid graphics pipeline bound for draw.");
        return;
    }

    current_graphics_state_.vertexBuffers.resize(0);
    for (size_t i = 0; i < vertex_buffer_slots_.size(); ++i) {
        if (vertex_buffer_active_[i]) {
            current_graphics_state_.vertexBuffers.push_back(vertex_buffer_slots_[i]);
        }
    }
    current_graphics_state_.setIndexBuffer(nvrhi::IndexBufferBinding{});

    if (!build_binding_sets(pipeline->binding_layouts, current_graphics_state_.bindings, "draw", BindPoint::Graphics)) {
        return;
    }

    nvrhi::DrawArguments args;
    args.vertexCount = desc.vertex_count;
    args.instanceCount = desc.instance_count;
    args.startVertexLocation = desc.first_vertex;
    args.startInstanceLocation = desc.first_instance;

    const u32 state_index = stash_graphics_state(current_graphics_state_);
    recorded_ops_.push_back([this, vol = volatile_ops_, state_index, args](nvrhi::ICommandList& cmd) {
        apply_volatile_ops(cmd, vol);
        cmd.setGraphicsState(recorded_graphics_states_[state_index]);
        cmd.draw(args);
    });

    current_pass_draw_calls_++;
    current_pass_triangles_ += static_cast<u64>(desc.vertex_count / 3) * desc.instance_count;
}

void RhiCommandListVk::end_render_pass() {
    if (!is_open_ || is_closed_ || !in_render_pass_) {
        set_error(ErrorCode::InvalidArgument, "end_render_pass called without an active render pass.");
        return;
    }

    if (current_timer_query_) {
        nvrhi::TimerQueryHandle timer = current_timer_query_;
        recorded_ops_.push_back([timer](nvrhi::ICommandList& cmd) {
            cmd.endTimerQuery(timer);
        });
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

void RhiCommandListVk::set_compute_pipeline(ComputePipelineHandle pipeline) {
    if (!is_open_ || is_closed_) {
        set_error(ErrorCode::InvalidArgument,
                  "Command list must be open to set compute pipeline.");
        return;
    }
    const auto* cp = device_.get_compute_pipeline(pipeline);
    if (!cp || !cp->pipeline) {
        set_error(ErrorCode::InvalidArgument, "Invalid compute pipeline handle.");
        return;
    }
    nvrhi::IComputePipeline* bound = cp->pipeline;
    if (orthographic_) {
        auto twin = device_.orthographic_twin(pipeline);
        if (!twin) {
            set_error(twin.error().code, twin.error().message);
            return;
        }
        bound = *twin;
    }
    retained_resources_.push_back(bound);
    current_compute_pipeline_ = pipeline;
    bound_compute_ = bound;
}

void RhiCommandListVk::dispatch(u32 groups_x, u32 groups_y, u32 groups_z,
                                std::string_view debug_name) {
    DiagScope diag(*this, "dispatch", groups_x, groups_y, groups_z);
    diag.name = debug_name;
    if (recorded_error_.has_value()) {
        return;
    }
    if (!is_open_ || is_closed_ || in_render_pass_) {
        set_error(ErrorCode::InvalidArgument,
                  "dispatch requires an open command list outside any active render pass.");
        return;
    }
    if (groups_x == 0 || groups_y == 0 || groups_z == 0) {
        set_error(ErrorCode::InvalidArgument, "Compute dispatch group dimensions must be non-zero.");
        return;
    }

    const auto* cp = device_.get_compute_pipeline(current_compute_pipeline_);
    if (!cp || !cp->pipeline) {
        set_error(ErrorCode::InvalidArgument, "No valid compute pipeline bound for dispatch.");
        return;
    }

    nvrhi::ComputeState compute_state;
    compute_state.setPipeline(bound_compute_);
    if (!build_binding_sets(cp->binding_layouts, compute_state.bindings, "dispatch", BindPoint::Compute)) {
        return;
    }

    nvrhi::TimerQueryHandle timer_query;
    if (!debug_name.empty()) {
        timer_query = device_.create_timer_query();
    }

    recorded_dispatches_.push_back(RecordedDispatch{.state = compute_state, .timer = timer_query});
    const auto dispatch_index = static_cast<u32>(recorded_dispatches_.size() - 1);
    recorded_ops_.push_back(
        [this, vol = volatile_ops_, dispatch_index, groups_x, groups_y, groups_z](nvrhi::ICommandList& cmd) {
            const RecordedDispatch& d = recorded_dispatches_[dispatch_index];
            if (d.timer) {
                cmd.beginTimerQuery(d.timer);
            }
            apply_volatile_ops(cmd, vol);
            cmd.setComputeState(d.state);
            cmd.dispatch(groups_x, groups_y, groups_z);
            if (d.timer) {
                cmd.endTimerQuery(d.timer);
            }
        });
    if (!debug_name.empty()) {
        pending_timings_.push_back(PendingTiming{
            .pass_name = std::string(debug_name),
            .draw_calls = 1,
            .triangles = 0,
            .timer_query = timer_query,
        });
    }
}

void RhiCommandListVk::copy_texture(TextureHandle dst, TextureHandle src) {
    const DiagScope diag(*this, "copy_texture");
    if (recorded_error_.has_value()) {
        return;
    }
    if (!is_open_ || is_closed_ || in_render_pass_) {
        set_error(ErrorCode::InvalidArgument,
                  "copy_texture requires an open command list outside any active render pass.");
        return;
    }

    const auto* d = device_.get_texture(dst);
    const auto* s = device_.get_texture(src);
    if (!d || !d->texture || !s || !s->texture) {
        set_error(ErrorCode::InvalidArgument, "Invalid source or destination texture for copy.");
        return;
    }
    if (d->desc.width != s->desc.width || d->desc.height != s->desc.height ||
        d->desc.depth != s->desc.depth || d->desc.format != s->desc.format) {
        set_error(ErrorCode::InvalidArgument,
                  "copy_texture requires matching dimensions and format.");
        return;
    }

    retained_resources_.push_back(d->texture);
    retained_resources_.push_back(s->texture);
    nvrhi::TextureHandle dst_tex = d->texture;
    nvrhi::TextureHandle src_tex = s->texture;
    recorded_ops_.push_back([dst_tex, src_tex](nvrhi::ICommandList& cmd) {
        cmd.copyTexture(dst_tex, nvrhi::TextureSlice(), src_tex, nvrhi::TextureSlice());
    });
}

void RhiCommandListVk::copy_buffer(BufferHandle src, BufferHandle dst, u64 size_bytes,
                                   u64 src_offset_bytes, u64 dst_offset_bytes) {
    const DiagScope diag(*this, "copy_buffer", size_bytes);
    if (recorded_error_.has_value()) {
        return;
    }
    if (!is_open_ || is_closed_ || in_render_pass_) {
        set_error(ErrorCode::InvalidArgument,
                  "copy_buffer requires an open command list outside any active render pass.");
        return;
    }
    const auto* d = device_.get_buffer(dst);
    const auto* s = device_.get_buffer(src);
    if (!d || !d->buffer || !s || !s->buffer) {
        set_error(ErrorCode::InvalidArgument, "Invalid source or destination buffer for copy.");
        return;
    }
    if (d->cpu_shadow) {
        // Graphics pipelines read constant buffers from the CPU shadow upload_buffer keeps.
        set_error(ErrorCode::InvalidArgument,
                  "copy_buffer cannot write a uniform buffer: update it with upload_buffer.");
        return;
    }
    const auto fits = [size_bytes](u64 offset, u64 buffer_size) {
        return offset <= buffer_size && size_bytes <= buffer_size - offset;
    };
    if (size_bytes == 0 || !fits(src_offset_bytes, s->desc.size_bytes) ||
        !fits(dst_offset_bytes, d->desc.size_bytes)) {
        set_error(ErrorCode::InvalidArgument, "copy_buffer range exceeds buffer bounds.");
        return;
    }
    if (src == dst && src_offset_bytes < dst_offset_bytes + size_bytes &&
        dst_offset_bytes < src_offset_bytes + size_bytes) {
        set_error(ErrorCode::InvalidArgument, "copy_buffer source and destination ranges overlap.");
        return;
    }
    retained_resources_.push_back(d->buffer);
    retained_resources_.push_back(s->buffer);
    copied_buffers_.push_back(dst);
    nvrhi::BufferHandle dst_buf = d->buffer;
    nvrhi::BufferHandle src_buf = s->buffer;
    recorded_ops_.push_back([=](nvrhi::ICommandList& cmd) {
        cmd.copyBuffer(dst_buf, dst_offset_bytes, src_buf, src_offset_bytes, size_bytes);
    });
}

void RhiCommandListVk::end() {
    if (!is_open_ || is_closed_) {
        set_error(ErrorCode::InvalidArgument, "Command list is not open.");
        return;
    }
    if (in_render_pass_) {
        set_error(ErrorCode::InvalidArgument, "Command list ended while a render pass was still active.");
    }
    is_open_ = false;
    is_closed_ = true;
    set_recording(false);
}

void RhiCommandListVk::record_write_buffer(nvrhi::IBuffer* buffer,
                                           std::vector<u8> data,
                                           u64 offset_bytes) {
    if (!is_open_ || is_closed_ || recorded_error_.has_value()) {
        return;
    }
    nvrhi::BufferHandle buf(buffer);
    retained_resources_.push_back(buf);
    auto payload = std::make_shared<std::vector<u8>>(std::move(data));
    recorded_ops_.push_back([buf, payload, offset_bytes](nvrhi::ICommandList& cmd) {
        cmd.writeBuffer(buf, payload->data(), payload->size(), offset_bytes);
    });
}

void RhiCommandListVk::record_write_texture(nvrhi::ITexture* texture,
                                            std::vector<u8> data,
                                            size_t row_pitch,
                                            u32 mip_level,
                                            u32 array_slice,
                                            size_t depth_pitch) {
    if (!is_open_ || is_closed_ || recorded_error_.has_value()) {
        return;
    }
    nvrhi::TextureHandle tex(texture);
    retained_resources_.push_back(tex);
    auto payload = std::make_shared<std::vector<u8>>(std::move(data));
    recorded_ops_.push_back([tex, payload, row_pitch, mip_level, array_slice, depth_pitch](nvrhi::ICommandList& cmd) {
        cmd.writeTexture(tex, array_slice, mip_level, payload->data(), row_pitch, depth_pitch);
    });
}

void RhiCommandListVk::apply_volatile_ops(nvrhi::ICommandList& cmd, const VolatileOps& ops) {
    // Shadows are read here (submit time), when the GPU copy of the buffer would be current too.
    for (u32 i = 0; i < ops.write_count; ++i) {
        const VolatileWrite& w = volatile_writes_[ops.write_begin + i];
        cmd.writeBuffer(w.dst, w.src->data() + w.offset_bytes, w.size_bytes);
    }
    for (u32 i = 0; i < ops.restate_count; ++i) {
        cmd.setResourceStatesForBindingSet(volatile_restates_[ops.restate_begin + i]);
    }
}

u32 RhiCommandListVk::stash_graphics_state(const nvrhi::GraphicsState& state) {
    recorded_graphics_states_.push_back(state);
    return static_cast<u32>(recorded_graphics_states_.size() - 1);
}

void RhiCommandListVk::encode_to_nvrhi() {
    if (!nvrhi_cmd_) {
        return;
    }
    nvrhi_cmd_->open();
    for (const auto& op : recorded_ops_) {
        op(*nvrhi_cmd_);
    }
    nvrhi_cmd_->close();
    recorded_ops_.clear();
    recorded_graphics_states_.clear();
    recorded_dispatches_.clear();
    volatile_writes_.clear();
    volatile_restates_.clear();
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
