// Mesh shader pipeline and ray query acceleration structure creation (VK_EXT_mesh_shader,
// VK_KHR_acceleration_structure, VK_KHR_ray_query).
#include "rhi_device_vk.hpp"

namespace yr::rhi {

Result<MeshletPipelineHandle> RhiDeviceVk::create_meshlet_pipeline(
    const MeshletPipelineDesc& desc) {
    const auto* ms = shaders_.get(desc.mesh_shader);
    if (!ms || !ms->shader || ms->desc.stage != ShaderStage::Mesh) {
        return make_error(ErrorCode::InvalidArgument, "Invalid mesh shader handle for pipeline.");
    }
    const auto* ps = shaders_.get(desc.fragment_shader);
    if (!ps || !ps->shader || ps->desc.stage != ShaderStage::Fragment) {
        return make_error(ErrorCode::InvalidArgument, "Invalid fragment shader handle for pipeline.");
    }
    const InternalShader* ts = nullptr;
    if (desc.task_shader.is_valid()) {
        ts = shaders_.get(desc.task_shader);
        if (!ts || !ts->shader || ts->desc.stage != ShaderStage::Task) {
            return make_error(ErrorCode::InvalidArgument, "Invalid task shader handle for pipeline.");
        }
    }
    auto pipeline = build_meshlet(desc, ts != nullptr ? ts->shader.Get() : nullptr, ms->shader, ps->shader);
    if (!pipeline) {
        return std::unexpected(pipeline.error());
    }
    const std::scoped_lock lock(shader_pools_mutex_);
    return meshlet_pipelines_.allocate(std::move(*pipeline));
}

Result<InternalMeshletPipeline> RhiDeviceVk::build_meshlet(const MeshletPipelineDesc& desc, nvrhi::IShader* ts,
                                                           nvrhi::IShader* ms, nvrhi::IShader* ps) {
    if (!caps_.mesh_shaders_supported) {
        return make_error(ErrorCode::UnsupportedFeature,
                          "VK_EXT_mesh_shader is not supported or not enabled on this device.");
    }
    if (desc.color_formats.empty() && desc.depth_format == Format::Unknown) {
        return make_error(ErrorCode::InvalidArgument,
                          "Meshlet pipeline requires at least one color or depth format.");
    }

    nvrhi::FramebufferInfo fb_info;
    for (const auto& fmt : desc.color_formats) {
        const nvrhi::Format nf = to_nvrhi_format(fmt);
        if (nf == nvrhi::Format::UNKNOWN || is_depth_format(fmt)) {
            return make_error(ErrorCode::InvalidArgument, "Invalid meshlet pipeline color format.");
        }
        fb_info.addColorFormat(nf);
    }
    if (desc.depth_format != Format::Unknown) {
        if (!is_depth_format(desc.depth_format)) {
            return make_error(ErrorCode::InvalidArgument, "Invalid meshlet pipeline depth format.");
        }
        fb_info.setDepthFormat(to_nvrhi_format(desc.depth_format));
    }

    nvrhi::MeshletPipelineDesc nvrhi_desc;
    nvrhi_desc.MS = ms;
    nvrhi_desc.PS = ps;
    nvrhi_desc.AS = ts;

    auto& rs = nvrhi_desc.renderState;
    switch (desc.cull_mode) {
    case CullMode::None:
        rs.rasterState.cullMode = nvrhi::RasterCullMode::None;
        break;
    case CullMode::Front:
        rs.rasterState.cullMode = nvrhi::RasterCullMode::Front;
        break;
    case CullMode::Back:
    default:
        rs.rasterState.cullMode = nvrhi::RasterCullMode::Back;
        break;
    }

    if (desc.blend_mode == BlendMode::AlphaBlend) {
        for (size_t i = 0; i < desc.color_formats.size(); ++i) {
            rs.blendState.targets[i]
                .setBlendEnable(true)
                .setSrcBlend(nvrhi::BlendFactor::SrcAlpha)
                .setDestBlend(nvrhi::BlendFactor::InvSrcAlpha)
                .setSrcBlendAlpha(nvrhi::BlendFactor::One)
                .setDestBlendAlpha(nvrhi::BlendFactor::InvSrcAlpha);
        }
    }

    const bool has_depth = desc.depth_format != Format::Unknown;
    rs.depthStencilState.depthTestEnable = has_depth && desc.depth_test;
    rs.depthStencilState.depthWriteEnable = has_depth && desc.depth_write;
    rs.depthStencilState.depthFunc = to_nvrhi_compare_func(desc.depth_compare);

    auto layouts_res = build_binding_layouts(nvrhi_device_.Get(), desc.binding_layouts, true);
    if (!layouts_res) {
        return std::unexpected(layouts_res.error());
    }
    for (const auto& info : *layouts_res) {
        nvrhi_desc.addBindingLayout(info.layout);
    }

    const PipelineCreateTimer timer(*this);
    nvrhi::MeshletPipelineHandle pipeline = nvrhi_device_->createMeshletPipeline(nvrhi_desc, fb_info);
    if (!pipeline) {
        return make_error(ErrorCode::RhiError, "Failed to create NVRHI meshlet pipeline.");
    }
    return InternalMeshletPipeline{
        .pipeline = std::move(pipeline),
        .binding_layouts = std::move(*layouts_res),
        .desc = desc,
    };
}

Result<std::vector<nvrhi::rt::GeometryDesc>> RhiDeviceVk::make_blas_geometries(
    const BlasDesc& desc) const {
    if (desc.geometries.empty()) {
        return make_error(ErrorCode::InvalidArgument, "BLAS requires at least one geometry.");
    }
    std::vector<nvrhi::rt::GeometryDesc> out;
    out.reserve(desc.geometries.size());
    for (const auto& g : desc.geometries) {
        const auto* vb = buffers_.get(g.vertex_buffer);
        if (!vb || !vb->buffer || !vb->desc.accel_struct_build_input) {
            return make_error(ErrorCode::InvalidArgument,
                              "BLAS vertex buffer is invalid or lacks accel_struct_build_input.");
        }
        const nvrhi::Format vfmt = to_nvrhi_format(g.vertex_format);
        if (vfmt == nvrhi::Format::UNKNOWN || g.vertex_count == 0 || g.vertex_stride_bytes == 0) {
            return make_error(ErrorCode::InvalidArgument, "Invalid BLAS vertex layout.");
        }

        if (g.vertex_offset_bytes % 4 != 0 ||
            g.vertex_offset_bytes + u64{g.vertex_count} * g.vertex_stride_bytes >
                vb->desc.size_bytes) {
            return make_error(ErrorCode::InvalidArgument,
                              "BLAS vertex range exceeds buffer size or is misaligned.");
        }

        nvrhi::rt::GeometryTriangles tri;
        tri.setVertexBuffer(vb->buffer)
            .setVertexFormat(vfmt)
            .setVertexOffset(g.vertex_offset_bytes)
            .setVertexCount(g.vertex_count)
            .setVertexStride(g.vertex_stride_bytes);
        if (g.index_buffer.is_valid()) {
            const auto* ib = buffers_.get(g.index_buffer);
            if (!ib || !ib->buffer || !ib->desc.accel_struct_build_input || g.index_count == 0) {
                return make_error(ErrorCode::InvalidArgument,
                                  "BLAS index buffer is invalid or lacks accel_struct_build_input.");
            }
            const u64 idx_size = g.index_32bit ? 4 : 2;
            if (g.index_count % 3 != 0 || g.index_offset_bytes % idx_size != 0 ||
                g.index_offset_bytes + u64{g.index_count} * idx_size > ib->desc.size_bytes) {
                return make_error(ErrorCode::InvalidArgument,
                                  "BLAS index range exceeds buffer size or is misaligned.");
            }
            tri.setIndexBuffer(ib->buffer)
                .setIndexFormat(g.index_32bit ? nvrhi::Format::R32_UINT : nvrhi::Format::R16_UINT)
                .setIndexOffset(g.index_offset_bytes)
                .setIndexCount(g.index_count);
        } else {
            tri.setIndexCount(0);
        }

        nvrhi::rt::GeometryDesc geo;
        geo.setTriangles(tri).setFlags(g.opaque ? nvrhi::rt::GeometryFlags::Opaque
                                                : nvrhi::rt::GeometryFlags::None);
        out.push_back(geo);
    }
    return out;
}

Result<AccelStructHandle> RhiDeviceVk::create_bottom_level_as(const BlasDesc& desc) {
    if (!caps_.ray_query_supported) {
        return make_error(ErrorCode::UnsupportedFeature,
                          "VK_KHR_ray_query / acceleration structure is not supported.");
    }
    auto geos = make_blas_geometries(desc);
    if (!geos) {
        return std::unexpected(geos.error());
    }

    nvrhi::rt::AccelStructDesc as_desc;
    for (const auto& g : *geos) {
        as_desc.addBottomLevelGeometry(g);
    }
    auto build_flags = desc.prefer_fast_trace ? nvrhi::rt::AccelStructBuildFlags::PreferFastTrace
                                              : nvrhi::rt::AccelStructBuildFlags::PreferFastBuild;
    if (desc.allow_update) build_flags = build_flags | nvrhi::rt::AccelStructBuildFlags::AllowUpdate;
    as_desc.setBuildFlags(build_flags).setDebugName(desc.debug_name);

    nvrhi::rt::AccelStructHandle as = nvrhi_device_->createAccelStruct(as_desc);
    if (!as) {
        return make_error(ErrorCode::RhiError, "Failed to create NVRHI bottom-level AS.");
    }
    note_accel_struct(*as, false, desc.debug_name);
    return accel_structs_.allocate(InternalAccelStruct{
        .as = std::move(as), .is_top_level = false, .blas_desc = desc, .tlas_desc = {}});
}

Result<AccelStructHandle> RhiDeviceVk::create_top_level_as(const TlasDesc& desc) {
    if (!caps_.ray_query_supported) {
        return make_error(ErrorCode::UnsupportedFeature,
                          "VK_KHR_ray_query / acceleration structure is not supported.");
    }
    if (desc.max_instances == 0) {
        return make_error(ErrorCode::InvalidArgument, "TLAS max_instances must be non-zero.");
    }

    nvrhi::rt::AccelStructDesc as_desc;
    as_desc.setTopLevelMaxInstances(desc.max_instances)
        .setBuildFlags(nvrhi::rt::AccelStructBuildFlags::PreferFastTrace)
        .setDebugName(desc.debug_name);

    nvrhi::rt::AccelStructHandle as = nvrhi_device_->createAccelStruct(as_desc);
    if (!as) {
        return make_error(ErrorCode::RhiError, "Failed to create NVRHI top-level AS.");
    }
    note_accel_struct(*as, true, desc.debug_name);
    return accel_structs_.allocate(InternalAccelStruct{
        .as = std::move(as), .is_top_level = true, .blas_desc = {}, .tlas_desc = desc});
}

void RhiDeviceVk::destroy_meshlet_pipeline(MeshletPipelineHandle handle) {
    const std::scoped_lock lock(shader_pools_mutex_);
    meshlet_pipelines_.free(handle);
}

void RhiDeviceVk::destroy_accel_struct(AccelStructHandle handle) {
    if (const auto* as = accel_structs_.get(handle); as && as->as) {
        note_accel_struct_destroyed(as->as->getDeviceAddress());
    }
    accel_structs_.free(handle);
}

} // namespace yr::rhi
