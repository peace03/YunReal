// Indirect, mesh shader and acceleration structure commands (deferred-encoded like the rest).
#include "rhi_command_list_vk.hpp"
#include "rhi_device_vk.hpp"

#include <cstring>
#include <limits>

namespace yr::rhi {

bool RhiCommandListVk::check_feature(bool supported, std::string_view feature) {
    if (!supported) {
        set_error(ErrorCode::UnsupportedFeature,
                  std::string(feature) + " is not supported on this device.");
    }
    return supported;
}

nvrhi::BufferHandle RhiCommandListVk::resolve_indirect_buffer(BufferHandle handle,
                                                              std::string_view op_name) {
    const auto* b = device_.get_buffer(handle);
    if (!b || !b->buffer) {
        set_error(ErrorCode::InvalidArgument, "Invalid indirect buffer handle for " + std::string(op_name));
        return nullptr;
    }
    if (!b->desc.indirect_buffer) {
        set_error(ErrorCode::InvalidArgument,
                  "Buffer was not created with indirect_buffer usage for " + std::string(op_name));
        return nullptr;
    }
    retained_resources_.push_back(b->buffer);
    return b->buffer;
}

void RhiCommandListVk::dispatch_indirect(BufferHandle indirect_buffer, u64 offset_bytes) {
    if (recorded_error_.has_value()) {
        return;
    }
    if (!is_open_ || is_closed_ || in_render_pass_) {
        set_error(ErrorCode::InvalidArgument,
                  "dispatch_indirect requires an open command list outside any render pass.");
        return;
    }
    const auto* cp = device_.get_compute_pipeline(current_compute_pipeline_);
    if (!cp || !cp->pipeline) {
        set_error(ErrorCode::InvalidArgument, "No valid compute pipeline bound for dispatch_indirect.");
        return;
    }
    nvrhi::BufferHandle args = resolve_indirect_buffer(indirect_buffer, "dispatch_indirect");
    if (!args) {
        return;
    }
    if (offset_bytes % 4 != 0 || offset_bytes > std::numeric_limits<u32>::max() ||
        offset_bytes + sizeof(nvrhi::DispatchIndirectArguments) >
            device_.get_buffer(indirect_buffer)->desc.size_bytes) {
        set_error(ErrorCode::InvalidArgument, "dispatch_indirect arguments exceed buffer bounds.");
        return;
    }

    nvrhi::ComputeState state;
    state.setPipeline(cp->pipeline).setIndirectParams(args);
    if (!build_binding_sets(cp->binding_layouts, state.bindings, "dispatch_indirect", BindPoint::Compute)) {
        return;
    }
    const auto offset = static_cast<uint32_t>(offset_bytes);
    recorded_ops_.push_back([this, vol = volatile_ops_, state, offset](nvrhi::ICommandList& cmd) {
        apply_volatile_ops(cmd, vol);
        cmd.setComputeState(state);
        cmd.dispatchIndirect(offset);
    });
}

void RhiCommandListVk::draw_indexed_indirect(BufferHandle indirect_buffer, u64 offset_bytes,
                                             u32 draw_count) {
    if (recorded_error_.has_value()) {
        return;
    }
    if (!is_open_ || is_closed_ || !in_render_pass_) {
        set_error(ErrorCode::InvalidArgument,
                  "draw_indexed_indirect requires an open command list inside a render pass.");
        return;
    }
    if (!index_buffer_.buffer) {
        set_error(ErrorCode::InvalidArgument, "No index buffer bound for draw_indexed_indirect.");
        return;
    }
    const auto* pipeline = device_.get_pipeline(current_pipeline_);
    if (!pipeline || !pipeline->pipeline) {
        set_error(ErrorCode::InvalidArgument, "No valid graphics pipeline bound for draw_indexed_indirect.");
        return;
    }
    nvrhi::BufferHandle args = resolve_indirect_buffer(indirect_buffer, "draw_indexed_indirect");
    if (!args) {
        return;
    }
    if (draw_count > 1 && !device_.multi_draw_indirect_supported()) {
        set_error(ErrorCode::UnsupportedFeature,
                  "draw_indexed_indirect draw_count > 1 requires multiDrawIndirect.");
        return;
    }
    if (draw_count == 0 || offset_bytes % 4 != 0 || offset_bytes > std::numeric_limits<u32>::max() ||
        offset_bytes + u64{draw_count} * sizeof(nvrhi::DrawIndexedIndirectArguments) >
            device_.get_buffer(indirect_buffer)->desc.size_bytes) {
        set_error(ErrorCode::InvalidArgument, "draw_indexed_indirect arguments exceed buffer bounds.");
        return;
    }

    current_graphics_state_.vertexBuffers.resize(0);
    for (size_t i = 0; i < vertex_buffer_slots_.size(); ++i) {
        if (vertex_buffer_active_[i]) {
            current_graphics_state_.vertexBuffers.push_back(vertex_buffer_slots_[i]);
        }
    }
    current_graphics_state_.setIndexBuffer(index_buffer_);
    current_graphics_state_.setIndirectParams(args);
    if (!build_binding_sets(pipeline->binding_layouts, current_graphics_state_.bindings,
                            "draw_indexed_indirect", BindPoint::Graphics)) {
        return;
    }

    const u32 state_index = stash_graphics_state(current_graphics_state_);
    current_graphics_state_.setIndirectParams(nullptr);
    const auto offset = static_cast<uint32_t>(offset_bytes);
    recorded_ops_.push_back([this, vol = volatile_ops_, state_index, offset,
                             draw_count](nvrhi::ICommandList& cmd) {
        apply_volatile_ops(cmd, vol);
        cmd.setGraphicsState(recorded_graphics_states_[state_index]);
        cmd.drawIndexedIndirect(offset, draw_count);
    });
    current_pass_draw_calls_ += draw_count;
}

void RhiCommandListVk::set_meshlet_pipeline(MeshletPipelineHandle pipeline) {
    if (!check_feature(device_.capabilities().mesh_shaders_supported, "Mesh shaders")) {
        return;
    }
    if (!is_open_ || is_closed_) {
        set_error(ErrorCode::InvalidArgument, "Command list must be open to set meshlet pipeline.");
        return;
    }
    const auto* p = device_.get_meshlet_pipeline(pipeline);
    if (!p || !p->pipeline) {
        set_error(ErrorCode::InvalidArgument, "Invalid meshlet pipeline handle.");
        return;
    }
    current_meshlet_pipeline_ = pipeline;
    retained_resources_.push_back(p->pipeline);
}

void RhiCommandListVk::dispatch_mesh(u32 groups_x, u32 groups_y, u32 groups_z) {
    if (recorded_error_.has_value() ||
        !check_feature(device_.capabilities().mesh_shaders_supported, "Mesh shaders")) {
        return;
    }
    if (!is_open_ || is_closed_ || !in_render_pass_) {
        set_error(ErrorCode::InvalidArgument,
                  "dispatch_mesh requires an open command list inside a render pass.");
        return;
    }
    if (groups_x == 0 || groups_y == 0 || groups_z == 0) {
        set_error(ErrorCode::InvalidArgument, "dispatch_mesh group dimensions must be non-zero.");
        return;
    }
    const auto* p = device_.get_meshlet_pipeline(current_meshlet_pipeline_);
    if (!p || !p->pipeline) {
        set_error(ErrorCode::InvalidArgument, "No valid meshlet pipeline bound for dispatch_mesh.");
        return;
    }

    nvrhi::MeshletState state;
    state.setPipeline(p->pipeline)
        .setFramebuffer(current_graphics_state_.framebuffer)
        .setViewport(current_graphics_state_.viewport);
    if (!build_binding_sets(p->binding_layouts, state.bindings, "dispatch_mesh", BindPoint::Meshlet)) {
        return;
    }
    recorded_ops_.push_back([this, vol = volatile_ops_, state, groups_x, groups_y,
                             groups_z](nvrhi::ICommandList& cmd) {
        apply_volatile_ops(cmd, vol);
        cmd.setMeshletState(state);
        cmd.dispatchMesh(groups_x, groups_y, groups_z);
    });
    current_pass_draw_calls_++;
}

void RhiCommandListVk::dispatch_mesh_indirect(BufferHandle indirect_buffer, u64 offset_bytes,
                                              u32 max_draw_count) {
    if (recorded_error_.has_value() ||
        !check_feature(device_.capabilities().mesh_shaders_supported, "Mesh shaders")) {
        return;
    }
    if (!is_open_ || is_closed_ || !in_render_pass_) {
        set_error(ErrorCode::InvalidArgument,
                  "dispatch_mesh_indirect requires an open command list inside a render pass.");
        return;
    }
    const auto* p = device_.get_meshlet_pipeline(current_meshlet_pipeline_);
    if (!p || !p->pipeline) {
        set_error(ErrorCode::InvalidArgument, "No valid meshlet pipeline bound for dispatch_mesh_indirect.");
        return;
    }
    nvrhi::BufferHandle args = resolve_indirect_buffer(indirect_buffer, "dispatch_mesh_indirect");
    if (!args) {
        return;
    }
    if (max_draw_count > 1 && !device_.multi_draw_indirect_supported()) {
        set_error(ErrorCode::UnsupportedFeature,
                  "dispatch_mesh_indirect max_draw_count > 1 requires multiDrawIndirect.");
        return;
    }
    if (max_draw_count == 0 || offset_bytes % 4 != 0 || offset_bytes > std::numeric_limits<u32>::max() ||
        offset_bytes + u64{max_draw_count} * sizeof(nvrhi::DispatchIndirectArguments) >
            device_.get_buffer(indirect_buffer)->desc.size_bytes) {
        set_error(ErrorCode::InvalidArgument, "dispatch_mesh_indirect arguments exceed buffer bounds.");
        return;
    }

    nvrhi::MeshletState state;
    state.setPipeline(p->pipeline)
        .setFramebuffer(current_graphics_state_.framebuffer)
        .setViewport(current_graphics_state_.viewport)
        .setIndirectParams(args);
    if (!build_binding_sets(p->binding_layouts, state.bindings, "dispatch_mesh_indirect", BindPoint::Meshlet)) {
        return;
    }
    const auto offset = static_cast<uint32_t>(offset_bytes);
    recorded_ops_.push_back([this, vol = volatile_ops_, state, offset,
                             max_draw_count](nvrhi::ICommandList& cmd) {
        apply_volatile_ops(cmd, vol);
        cmd.setMeshletState(state);
        cmd.dispatchMeshIndirect(offset, max_draw_count);
    });
    current_pass_draw_calls_ += max_draw_count;
}

void RhiCommandListVk::build_bottom_level_as(AccelStructHandle blas) { record_blas_build(blas, false); }

void RhiCommandListVk::update_bottom_level_as(AccelStructHandle blas) { record_blas_build(blas, true); }

void RhiCommandListVk::record_blas_build(AccelStructHandle blas, bool update) {
    if (recorded_error_.has_value() ||
        !check_feature(device_.capabilities().ray_query_supported, "Ray query")) {
        return;
    }
    if (!is_open_ || is_closed_ || in_render_pass_) {
        set_error(ErrorCode::InvalidArgument,
                  "build_bottom_level_as requires an open command list outside any render pass.");
        return;
    }
    const auto* as = device_.get_accel_struct(blas);
    if (!as || !as->as || as->is_top_level) {
        set_error(ErrorCode::InvalidArgument, "Invalid bottom-level acceleration structure handle.");
        return;
    }
    auto geos = device_.make_blas_geometries(as->blas_desc);
    if (!geos) {
        set_error(geos.error().code, geos.error().message);
        return;
    }
    for (const auto& g : as->blas_desc.geometries) {
        retained_resources_.push_back(device_.get_buffer(g.vertex_buffer)->buffer);
        if (const auto* ib = device_.get_buffer(g.index_buffer)) {
            retained_resources_.push_back(ib->buffer);
        }
    }
    retained_resources_.push_back(as->as);

    nvrhi::rt::AccelStructHandle handle = as->as;
    auto flags = as->blas_desc.prefer_fast_trace ? nvrhi::rt::AccelStructBuildFlags::PreferFastTrace
                                                 : nvrhi::rt::AccelStructBuildFlags::PreferFastBuild;
    if (as->blas_desc.allow_update) {
        flags = flags | nvrhi::rt::AccelStructBuildFlags::AllowUpdate;
        // Refit only an AS this list or an earlier one built (the caller tracks that).
        if (update) flags = flags | nvrhi::rt::AccelStructBuildFlags::PerformUpdate;
    }
    recorded_ops_.push_back([handle, geometries = std::move(*geos), flags](nvrhi::ICommandList& cmd) {
        cmd.buildBottomLevelAccelStruct(handle, geometries.data(), geometries.size(), flags);
    });
}

void RhiCommandListVk::build_top_level_as(AccelStructHandle tlas,
                                          std::span<const TlasInstanceDesc> instances) {
    if (recorded_error_.has_value() ||
        !check_feature(device_.capabilities().ray_query_supported, "Ray query")) {
        return;
    }
    if (!is_open_ || is_closed_ || in_render_pass_) {
        set_error(ErrorCode::InvalidArgument,
                  "build_top_level_as requires an open command list outside any render pass.");
        return;
    }
    const auto* as = device_.get_accel_struct(tlas);
    if (!as || !as->as || !as->is_top_level) {
        set_error(ErrorCode::InvalidArgument, "Invalid top-level acceleration structure handle.");
        return;
    }
    if (instances.size() > as->tlas_desc.max_instances) {
        set_error(ErrorCode::InvalidArgument, "TLAS instance count exceeds max_instances.");
        return;
    }

    std::vector<nvrhi::rt::InstanceDesc> nvrhi_instances;
    nvrhi_instances.reserve(instances.size());
    for (const auto& inst : instances) {
        const auto* blas = device_.get_accel_struct(inst.blas);
        if (!blas || !blas->as || blas->is_top_level) {
            set_error(ErrorCode::InvalidArgument, "TLAS instance references an invalid BLAS.");
            return;
        }
        retained_resources_.push_back(blas->as);
        nvrhi::rt::InstanceDesc d;
        d.setBLAS(blas->as.Get())
            .setInstanceID(inst.instance_id)
            .setInstanceMask(inst.mask)
            .setFlags(inst.force_opaque ? nvrhi::rt::InstanceFlags::ForceOpaque
                                        : nvrhi::rt::InstanceFlags::None);
        std::memcpy(d.transform, inst.transform.data(), sizeof(d.transform));
        nvrhi_instances.push_back(d);
    }
    retained_resources_.push_back(as->as);

    nvrhi::rt::AccelStructHandle handle = as->as;
    recorded_ops_.push_back([handle, list = std::move(nvrhi_instances)](nvrhi::ICommandList& cmd) {
        cmd.buildTopLevelAccelStruct(handle, list.data(), list.size(),
                                     nvrhi::rt::AccelStructBuildFlags::PreferFastTrace);
    });
}

void RhiCommandListVk::set_accel_struct(u32 set, u32 binding, AccelStructHandle handle) {
    if (!check_feature(device_.capabilities().ray_query_supported, "Ray query")) {
        return;
    }
    if (!is_open_ || is_closed_) {
        set_error(ErrorCode::InvalidArgument, "Command list must be open to set acceleration structure.");
        return;
    }
    const auto* as = device_.get_accel_struct(handle);
    if (!as || !as->as || !as->is_top_level) {
        set_error(ErrorCode::InvalidArgument, "set_accel_struct requires a valid top-level AS handle.");
        return;
    }
    retained_resources_.push_back(as->as);
    bound_accel_structs_[{set, binding}] = handle;
}

} // namespace yr::rhi
