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

void RhiCommandListVk::dispatch_indirect(BufferHandle indirect_buffer, u64 offset_bytes,
                                         std::string_view debug_name) {
    DiagScope diag(*this, "dispatch_indirect", offset_bytes);
    if (!debug_name.empty()) {
        diag.name = debug_name;
    }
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
    state.setPipeline(bound_compute_).setIndirectParams(args);
    if (!build_binding_sets(cp->binding_layouts, state.bindings, "dispatch_indirect", BindPoint::Compute)) {
        return;
    }
    const auto offset = static_cast<uint32_t>(offset_bytes);
    nvrhi::TimerQueryHandle timer;
    if (!debug_name.empty()) {
        timer = device_.create_timer_query();
        pending_timings_.push_back(
            PendingTiming{.pass_name = std::string(debug_name), .draw_calls = 1, .triangles = 0, .timer_query = timer});
    }
    recorded_ops_.push_back([this, vol = volatile_ops_, state, offset, timer](nvrhi::ICommandList& cmd) {
        if (timer) {
            cmd.beginTimerQuery(timer);
        }
        apply_volatile_ops(cmd, vol);
        cmd.setComputeState(state);
        cmd.dispatchIndirect(offset);
        if (timer) {
            cmd.endTimerQuery(timer);
        }
    });
}

void RhiCommandListVk::draw_indirect(BufferHandle indirect_buffer, u64 offset_bytes) {
    const DiagScope diag(*this, "draw_indirect", offset_bytes);
    if (recorded_error_.has_value()) {
        return;
    }
    if (!is_open_ || is_closed_ || !in_render_pass_) {
        set_error(ErrorCode::InvalidArgument, "draw_indirect requires an open command list inside a render pass.");
        return;
    }
    const auto* pipeline = device_.get_pipeline(current_pipeline_);
    if (!pipeline || !pipeline->pipeline) {
        set_error(ErrorCode::InvalidArgument, "No valid graphics pipeline bound for draw_indirect.");
        return;
    }
    nvrhi::BufferHandle args = resolve_indirect_buffer(indirect_buffer, "draw_indirect");
    if (!args) {
        return;
    }
    if (offset_bytes % 4 != 0 || offset_bytes > std::numeric_limits<u32>::max() ||
        offset_bytes + sizeof(nvrhi::DrawIndirectArguments) > device_.get_buffer(indirect_buffer)->desc.size_bytes) {
        set_error(ErrorCode::InvalidArgument, "draw_indirect arguments exceed buffer bounds.");
        return;
    }

    current_graphics_state_.vertexBuffers.resize(0);
    for (size_t i = 0; i < vertex_buffer_slots_.size(); ++i) {
        if (vertex_buffer_active_[i]) {
            current_graphics_state_.vertexBuffers.push_back(vertex_buffer_slots_[i]);
        }
    }
    current_graphics_state_.setIndexBuffer(nvrhi::IndexBufferBinding{});
    current_graphics_state_.setIndirectParams(args);
    if (!build_binding_sets(pipeline->binding_layouts, current_graphics_state_.bindings, "draw_indirect",
                            BindPoint::Graphics)) {
        current_graphics_state_.setIndirectParams(nullptr);
        return;
    }
    const u32 state_index = stash_graphics_state(current_graphics_state_);
    current_graphics_state_.setIndirectParams(nullptr);
    const auto offset = static_cast<uint32_t>(offset_bytes);
    recorded_ops_.push_back([this, vol = volatile_ops_, state_index, offset](nvrhi::ICommandList& cmd) {
        apply_volatile_ops(cmd, vol);
        cmd.setGraphicsState(recorded_graphics_states_[state_index]);
        cmd.drawIndirect(offset);
    });
    ++current_pass_draw_calls_;
}

void RhiCommandListVk::draw_indexed_indirect(BufferHandle indirect_buffer, u64 offset_bytes,
                                             u32 draw_count) {
    const DiagScope diag(*this, "draw_indexed_indirect", offset_bytes, draw_count);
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
    const DiagScope diag(*this, "dispatch_mesh", groups_x, groups_y, groups_z);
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
    const DiagScope diag(*this, "dispatch_mesh_indirect", offset_bytes, max_draw_count);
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
    const DiagScope diag(*this, "record_blas_build");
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
    const DiagScope diag(*this, "build_top_level_as", instances.size());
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

void RhiCommandListVk::decompress_memory_gdeflate(std::span<const MemoryDecompressRegion> regions,
                                                  std::string_view debug_name) {
    DiagScope diag(*this, "decompress_memory_gdeflate", regions.size());
    diag.name = debug_name;
    if (recorded_error_.has_value() ||
        !check_feature(device_.capabilities().memory_decompression_gdeflate_supported,
                       "VK_NV_memory_decompression (GDeflate 1.0)")) {
        return;
    }
    if (!is_open_ || is_closed_ || in_render_pass_) {
        set_error(ErrorCode::InvalidArgument,
                  "decompress_memory_gdeflate requires an open command list outside any render pass.");
        return;
    }
    if (regions.empty()) {
        set_error(ErrorCode::InvalidArgument, "decompress_memory_gdeflate requires at least one region.");
        return;
    }
    PFN_vkCmdDecompressMemoryNV fn = device_.vk_cmd_decompress_memory_nv();
    if (!fn) {
        set_error(ErrorCode::UnsupportedFeature, "vkCmdDecompressMemoryNV function pointer is null.");
        return;
    }

    struct ResolvedRegion {
        nvrhi::BufferHandle src;
        nvrhi::BufferHandle dst;
        VkDecompressMemoryRegionNV vk_region{};
    };
    std::vector<ResolvedRegion> resolved;
    resolved.reserve(regions.size());
    std::vector<nvrhi::BufferHandle> unique_src;
    std::vector<nvrhi::BufferHandle> unique_dst;

    auto add_unique = [](std::vector<nvrhi::BufferHandle>& vec, const nvrhi::BufferHandle& h) {
        if (std::find(vec.begin(), vec.end(), h) == vec.end()) {
            vec.push_back(h);
        }
    };

    for (const auto& r : regions) {
        const auto* src_b = device_.get_buffer(r.src_buffer);
        const auto* dst_b = device_.get_buffer(r.dst_buffer);
        if (!src_b || !src_b->buffer || !dst_b || !dst_b->buffer) {
            set_error(ErrorCode::InvalidArgument, "decompress_memory_gdeflate: invalid src or dst buffer handle.");
            return;
        }
        if (r.compressed_size_bytes == 0 || r.decompressed_size_bytes == 0) {
            set_error(ErrorCode::InvalidArgument, "decompress_memory_gdeflate: region sizes must be non-zero.");
            return;
        }
        if (r.src_offset_bytes > src_b->desc.size_bytes ||
            r.compressed_size_bytes > src_b->desc.size_bytes - r.src_offset_bytes ||
            r.dst_offset_bytes > dst_b->desc.size_bytes ||
            r.decompressed_size_bytes > dst_b->desc.size_bytes - r.dst_offset_bytes) {
            set_error(ErrorCode::InvalidArgument, "decompress_memory_gdeflate: region exceeds buffer bounds.");
            return;
        }
        const u64 src_addr = src_b->buffer->getGpuVirtualAddress();
        const u64 dst_addr = dst_b->buffer->getGpuVirtualAddress();
        if (src_addr == 0 || dst_addr == 0) {
            set_error(ErrorCode::RhiError, "decompress_memory_gdeflate: buffer lacks a GPU device address.");
            return;
        }
        retained_resources_.push_back(src_b->buffer);
        retained_resources_.push_back(dst_b->buffer);
        add_unique(unique_src, src_b->buffer);
        add_unique(unique_dst, dst_b->buffer);

        VkDecompressMemoryRegionNV vk_r{};
        vk_r.srcAddress = src_addr + r.src_offset_bytes;
        vk_r.dstAddress = dst_addr + r.dst_offset_bytes;
        vk_r.compressedSize = r.compressed_size_bytes;
        vk_r.decompressedSize = r.decompressed_size_bytes;
        vk_r.decompressionMethod = VK_MEMORY_DECOMPRESSION_METHOD_GDEFLATE_1_0_BIT_NV;
        resolved.push_back(ResolvedRegion{.src = src_b->buffer, .dst = dst_b->buffer, .vk_region = vk_r});
    }

    std::vector<VkDecompressMemoryRegionNV> vk_regions;
    vk_regions.reserve(resolved.size());
    for (const auto& item : resolved) {
        vk_regions.push_back(item.vk_region);
    }

    nvrhi::TimerQueryHandle timer;
    if (!debug_name.empty()) {
        timer = device_.create_timer_query();
        pending_timings_.push_back(PendingTiming{
            .pass_name = std::string(debug_name),
            .draw_calls = static_cast<u64>(vk_regions.size()),
            .triangles = 0,
            .timer_query = timer,
        });
    }

    recorded_ops_.push_back([fn, unique_src = std::move(unique_src), unique_dst = std::move(unique_dst),
                             vk_regions = std::move(vk_regions), timer](nvrhi::ICommandList& cmd) {
        for (const auto& b : unique_src) {
            cmd.setBufferState(b, nvrhi::ResourceStates::CopySource);
        }
        for (const auto& b : unique_dst) {
            cmd.setBufferState(b, nvrhi::ResourceStates::UnorderedAccess);
        }
        cmd.commitBarriers();

        const auto vk_cmd = static_cast<VkCommandBuffer>(cmd.getNativeObject(nvrhi::ObjectTypes::VK_CommandBuffer));
        VkMemoryBarrier2 pre_barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        pre_barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        pre_barrier.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
        pre_barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        pre_barrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
        VkDependencyInfo pre_dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        pre_dep.memoryBarrierCount = 1;
        pre_dep.pMemoryBarriers = &pre_barrier;
        vkCmdPipelineBarrier2(vk_cmd, &pre_dep);

        if (timer) cmd.beginTimerQuery(timer);
        fn(vk_cmd, static_cast<uint32_t>(vk_regions.size()), vk_regions.data());
        if (timer) cmd.endTimerQuery(timer);

        VkMemoryBarrier2 post_barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        post_barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        post_barrier.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
        post_barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        post_barrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
        VkDependencyInfo post_dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        post_dep.memoryBarrierCount = 1;
        post_dep.pMemoryBarriers = &post_barrier;
        vkCmdPipelineBarrier2(vk_cmd, &post_dep);
        cmd.clearState();
    });
}

// Phase G4-b.
RhiCommandListVk::DiagScope::DiagScope(RhiCommandListVk& list, const char* kind, u64 a, u64 b, u64 c) noexcept
    : list_(list), kind_(kind), args_{a, b, c}, first_op_(list.recorded_ops_.size()) {}

RhiCommandListVk::DiagScope::~DiagScope() {
    GpuDiag* diag = list_.device_.gpu_diag();
    auto& ops = list_.recorded_ops_;
    if (diag == nullptr || ops.size() == first_op_) return; // off, or the command recorded nothing
    try {
        const std::string_view kind(kind_);
        const std::string_view pass = name.empty() ? std::string_view(list_.current_pass_name_) : name;
        const std::string* pipeline = nullptr;
        ShaderHandle handles[3]{};
        if (kind.starts_with("dispatch_mesh")) {
            if (const auto* p = list_.device_.get_meshlet_pipeline(list_.current_meshlet_pipeline_)) {
                pipeline = &p->desc.debug_name;
                handles[0] = p->desc.task_shader;
                handles[1] = p->desc.mesh_shader;
                handles[2] = p->desc.fragment_shader;
            }
        } else if (kind.starts_with("dispatch")) {
            if (const auto* p = list_.device_.get_compute_pipeline(list_.current_compute_pipeline_)) {
                pipeline = &p->desc.debug_name;
                handles[0] = p->desc.compute_shader;
            }
        } else if (kind.starts_with("draw")) {
            if (const auto* p = list_.device_.get_pipeline(list_.current_pipeline_)) {
                pipeline = &p->desc.debug_name;
                handles[0] = p->desc.vertex_shader;
                handles[1] = p->desc.fragment_shader;
            }
        }
        // Key: kind, pass name, pipeline and the SPIR-V it runs (a hot swap changes the buffer).
        u64 key = 14695981039346656037ull;
        const auto mix = [&key](u64 v) { key = (key ^ v) * 1099511628211ull; };
        const std::hash<std::string_view> hash_text;
        mix(hash_text(kind));
        mix(hash_text(pass));
        mix(reinterpret_cast<std::uintptr_t>(pipeline));
        for (const ShaderHandle handle : handles) {
            const auto* s = list_.device_.get_shader(handle);
            mix(s ? reinterpret_cast<std::uintptr_t>(s->desc.spirv.data()) : 0u);
        }
        const GpuDiag::CommandInfo* info = diag->find_info(key);
        if (info == nullptr) {
            GpuDiag::CommandInfo fresh;
            fresh.label = std::string(kind) + " pass='" + std::string(pass) + "'";
            if (pipeline) fresh.label += " pipeline='" + *pipeline + "'";
            for (const ShaderHandle handle : handles) {
                if (const auto* s = list_.device_.get_shader(handle)) {
                    fresh.shaders.push_back(diag->note_shader(s->desc));
                    fresh.label += " " + diag->shader_text(fresh.shaders.back());
                }
            }
            info = diag->add_info(key, std::move(fresh));
        }
        const u32 id = diag->add_command(*info, args_[0], args_[1], args_[2]);
        const auto native = [](nvrhi::ICommandList& cmd) {
            return static_cast<VkCommandBuffer>(cmd.getNativeObject(nvrhi::ObjectTypes::VK_CommandBuffer));
        };
        ops.insert(ops.begin() + static_cast<std::ptrdiff_t>(first_op_),
                   [diag, id, native](nvrhi::ICommandList& cmd) { diag->begin_command(native(cmd), id); });
        ops.push_back([diag, id, native](nvrhi::ICommandList& cmd) { diag->end_command(native(cmd), id); });
    } catch (const std::exception&) {
        // Out of memory while labelling: the command itself is already recorded.
    }
}

} // namespace yr::rhi
