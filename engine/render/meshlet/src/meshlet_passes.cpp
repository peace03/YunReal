#include "meshlet_internal.hpp"

#include <algorithm>
#include <cmath>

namespace yr::render {

using namespace meshlet_detail;


namespace {

[[nodiscard]] u32 groups_of(u32 count, u32 group_size) noexcept {
    return (std::max)((count + group_size - 1u) / group_size, 1u);
}

// Gribb-Hartmann frustum planes (world space, inward normals) for a column-major RH_ZO view-projection.
// The 0 <= z <= w pair is convention-agnostic: under Reversed-Z the two planes just swap near/far roles.
void extract_planes(const std::array<f32, 16>& vp, std::array<std::array<f32, 4>, 6>& planes) noexcept {
    auto row = [&](u32 i) { return std::array<f32, 4>{vp[i], vp[4 + i], vp[8 + i], vp[12 + i]}; };
    const auto r0 = row(0), r1 = row(1), r2 = row(2), r3 = row(3);
    for (u32 k = 0; k < 4; ++k) {
        planes[0][k] = r3[k] + r0[k]; // left
        planes[1][k] = r3[k] - r0[k]; // right
        planes[2][k] = r3[k] + r1[k]; // bottom
        planes[3][k] = r3[k] - r1[k]; // top
        planes[4][k] = r2[k];         // z >= 0: near (standard Z) / far (Reversed-Z)
        planes[5][k] = r3[k] - r2[k]; // z <= w: far (standard Z) / near (Reversed-Z)
    }
    for (auto& p : planes) {
        const f32 len = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
        if (len > 1e-8f) {
            for (auto& v : p) {
                v /= len;
            }
        }
    }
}

[[nodiscard]] FrameConstants make_constants(const MeshletFrameState& fs, u32 meshlet_count, u32 counter_index) {
    FrameConstants c{};
    c.view_proj = fs.camera.view_proj;
    c.camera_pos = {fs.camera.position[0], fs.camera.position[1], fs.camera.position[2], 1.0f};
    extract_planes(fs.camera.view_proj, c.frustum_planes);
    c.counts = {meshlet_count, fs.width, fs.height, fs.hiz_mips};
    c.raster = {fs.width, fs.height, counter_index, 0};
    c.params = {1e-5f, 0, 0, 0};
    return c;
}

} // namespace

Result<void> MeshletPipeline::Impl::record_frustum_cull(rhi::IRhiCommandList& cmd, const MeshletFrameState& fs) {
    auto ubo = upload_ubo(bytes_of(make_constants(fs, meshlet_count, 0)));
    if (!ubo) {
        return std::unexpected(ubo.error());
    }
    cmd.set_storage_buffer(0, 4, counters);
    cmd.set_compute_pipeline(cp_reset);
    cmd.dispatch(1, 1, 1);

    cmd.set_uniform_buffer(0, 0, ubo->buffer, ubo->offset, kUboSlice);
    cmd.set_storage_buffer(0, 1, meshlet_buf);
    cmd.set_storage_buffer(0, 2, instance_buf);
    cmd.set_storage_buffer(0, 3, list_a);
    cmd.set_compute_pipeline(cp_cull_frustum);
    cmd.dispatch(groups_of(meshlet_count, 64), 1, 1, "meshlet_cull_frustum");

    cmd.set_storage_buffer(0, 7, args);
    cmd.set_compute_pipeline(cp_build_args);
    cmd.dispatch(1, 1, 1);
    return {};
}

void MeshletPipeline::Impl::bind_geometry(rhi::IRhiCommandList& cmd, const UboSlice& ubo, rhi::BufferHandle visible) {
    cmd.set_uniform_buffer(0, 0, ubo.buffer, ubo.offset, kUboSlice);
    cmd.set_storage_buffer(0, 1, meshlet_buf);
    cmd.set_storage_buffer(0, 2, instance_buf);
    cmd.set_storage_buffer(0, 3, vertex_buf);
    cmd.set_storage_buffer(0, 4, meshlet_vertex_buf);
    cmd.set_storage_buffer(0, 5, meshlet_triangle_buf);
    cmd.set_storage_buffer(0, 6, visible);
    if (use_mesh_shader) {
        cmd.set_storage_buffer(0, 7, counters);
    }
}

void MeshletPipeline::Impl::draw_visible(rhi::IRhiCommandList& cmd, bool depth_only, bool final_list) {
    if (use_mesh_shader) {
        cmd.set_meshlet_pipeline(depth_only ? mesh_depth_pso : mesh_color_pso);
        cmd.dispatch_mesh_indirect(args, final_list ? kArgsMeshB : kArgsMeshA, 1);
    } else {
        cmd.set_pipeline(depth_only ? vs_depth_pso : vs_color_pso);
        cmd.set_index_buffer(identity_indices, 0, true);
        cmd.draw_indexed_indirect(args, final_list ? kArgsDrawB : kArgsDrawA, 1);
    }
}

Result<void> MeshletPipeline::Impl::record_cull_prepass(rhi::IRhiCommandList& cmd, const MeshletFrameState& fs,
                                       rhi::TextureHandle prepass_depth) {
    if (auto r = record_frustum_cull(cmd, fs); !r) {
        return r;
    }
    auto ubo = upload_ubo(bytes_of(make_constants(fs, meshlet_count, 0)));
    if (!ubo) {
        return std::unexpected(ubo.error());
    }
    cmd.begin_render_pass({.depth_target = prepass_depth, .clear_depth = true,
                           .depth_clear_value = desc.reversed_z ? 0.0f : 1.0f, .width = fs.width,
                           .height = fs.height, .debug_name = "meshlet_depth_prepass"});
    bind_geometry(cmd, *ubo, list_a);
    draw_visible(cmd, true, false);
    cmd.end_render_pass();
    return {};
}

Result<void> MeshletPipeline::Impl::record_hiz(rhi::IRhiCommandList& cmd, const MeshletFrameState& fs, rhi::TextureHandle depth,
                              rhi::TextureHandle hiz) {
    for (u32 mip = 0; mip < fs.hiz_mips; ++mip) {
        const u32 dw = (std::max)(fs.width >> mip, 1u);
        const u32 dh = (std::max)(fs.height >> mip, 1u);
        const u32 sw = mip == 0 ? dw : (std::max)(fs.width >> (mip - 1), 1u);
        const u32 sh = mip == 0 ? dh : (std::max)(fs.height >> (mip - 1), 1u);
        const HizConstants hc{.src_dim = {sw, sh, 0, 0}, .dst_dim = {dw, dh, 0, 0}};
        auto ubo = upload_ubo(bytes_of(hc));
        if (!ubo) {
            return std::unexpected(ubo.error());
        }
        cmd.set_uniform_buffer(0, 0, ubo->buffer, ubo->offset, kUboSlice);
        if (mip == 0) {
            cmd.set_texture(0, 1, depth);
            cmd.set_compute_pipeline(cp_hiz_copy);
        } else {
            cmd.set_texture_subresource(0, 2, hiz, {.base_mip = mip - 1, .mip_levels = 1});
            cmd.set_compute_pipeline(cp_hiz_down);
        }
        cmd.set_storage_texture(0, 3, hiz, mip);
        cmd.dispatch(groups_of(dw, 8), groups_of(dh, 8), 1, mip == 0 ? "meshlet_hiz_build" : std::string_view{});
    }
    return {};
}

Result<void> MeshletPipeline::Impl::record_visibility(rhi::IRhiCommandList& cmd, const MeshletFrameState& fs, rhi::TextureHandle hiz,
                                     rhi::TextureHandle meshlet_id, rhi::TextureHandle overdraw,
                                     rhi::TextureHandle depth) {
    const bool two_pass = desc.two_pass_occlusion;
    rhi::BufferHandle final_list = list_a;
    u32 final_counter = 0;
    if (two_pass) {
        auto ubo = upload_ubo(bytes_of(make_constants(fs, meshlet_count, 0)));
        if (!ubo) {
            return std::unexpected(ubo.error());
        }
        cmd.set_uniform_buffer(0, 0, ubo->buffer, ubo->offset, kUboSlice);
        cmd.set_storage_buffer(0, 1, meshlet_buf);
        cmd.set_storage_buffer(0, 2, instance_buf);
        cmd.set_storage_buffer(0, 3, list_b);
        cmd.set_storage_buffer(0, 4, counters);
        cmd.set_storage_buffer(0, 5, list_a);
        cmd.set_texture(0, 6, hiz);
        cmd.set_compute_pipeline(cp_cull_occlusion);
        cmd.dispatch(groups_of(meshlet_count, 64), 1, 1, "meshlet_cull_occlusion");
        cmd.set_storage_buffer(0, 7, args);
        cmd.set_compute_pipeline(cp_build_args);
        cmd.dispatch(1, 1, 1);
        final_list = list_b;
        final_counter = 1;
    } else if (auto r = record_frustum_cull(cmd, fs); !r) {
        return r;
    }

    auto ubo = upload_ubo(bytes_of(make_constants(fs, meshlet_count, final_counter)));
    if (!ubo) {
        return std::unexpected(ubo.error());
    }
    const rhi::ClearColor clear{.rgba = {0.0f, 0.0f, 0.0f, 0.0f}, .should_clear = true};
    cmd.begin_render_pass({.color_targets = {meshlet_id, overdraw},
                           .clear_colors = {clear, clear},
                           .depth_target = depth,
                           .clear_depth = true,
                           .depth_clear_value = desc.reversed_z ? 0.0f : 1.0f,
                           .width = fs.width,
                           .height = fs.height,
                           .debug_name = "meshlet_visibility"});
    bind_geometry(cmd, *ubo, final_list);
    draw_visible(cmd, false, two_pass);
    cmd.end_render_pass();

    cmd.set_storage_buffer(0, 4, counters);
    cmd.set_storage_texture(0, 8, stats_tex, 0);
    cmd.set_compute_pipeline(cp_write_stats);
    cmd.dispatch(1, 1, 1);
    stats.used_mesh_shader = use_mesh_shader;
    stats.meshlets_total = meshlet_count;
    stats_dirty = true;
    return {};
}

} // namespace yr::render
