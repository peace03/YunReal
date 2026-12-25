#include "pbr_internal.hpp"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace yr::render {

namespace {

[[nodiscard]] f32 distance_sq_to_camera(const PbrDrawItem& draw, const PbrCameraData& camera) noexcept {
    const std::array<f32, 16>& m = draw.instances.empty() ? draw.model_matrix : draw.instances.front().model;
    const f32 dx = m[12] - camera.position[0];
    const f32 dy = m[13] - camera.position[1];
    const f32 dz = m[14] - camera.position[2];
    return dx * dx + dy * dy + dz * dz;
}

[[nodiscard]] f32 finite_clamp(f32 v, f32 lo, f32 hi, f32 fallback) noexcept {
    return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback;
}

} // namespace

Result<void> PbrPipeline::render_transparent(rhi::IRhiDevice& device,
                                             rhi::IRhiCommandList& cmd_list,
                                             const PbrCameraData& camera,
                                             const PbrLightData& lights,
                                             std::span<const PbrDrawItem> draws,
                                             const IblResources& ibl,
                                             rhi::TextureHandle depth_tex,
                                             rhi::TextureHandle hdr_lit,
                                             const PbrTransparentRange& range) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument,
                          "PbrPipeline must be initialized before render_transparent.");
    }
    // Free resize leftovers no in-flight submission can still read. The epoch only moves at
    // submit/wait_idle, so it is stable while this command list records.
    const u64 completed = device.completed_submission_count();
    std::erase_if(impl_->retired_scene_copies, [&](const Impl::RetiredTexture& r) {
        if (completed < r.ready_epoch) {
            return false;
        }
        device.destroy_texture(r.handle);
        return true;
    });

    // Back-to-front by object origin. ponytail: instances inside one instanced draw keep their
    // order; split them into separate draws if overlapping instanced glass must sort.
    std::vector<std::pair<f32, usize>> order;
    for (usize i = 0; i < draws.size(); ++i) {
        if (!draws[i].material.is_transparent()) {
            continue;
        }
        // NaN sorts and windows as +inf: in exactly one of the caller's [near, far) windows (the one
        // ending at +inf), so the default range keeps every draw, as before the range existed.
        const f32 raw = distance_sq_to_camera(draws[i], camera);
        const f32 d = std::isnan(raw) ? std::numeric_limits<f32>::infinity() : raw;
        if (d >= range.near_sq && (d < range.far_sq || std::isinf(range.far_sq))) {
            order.emplace_back(d, i);
        }
    }
    const bool water = range.water && impl_->water_drawable();
    const bool falls = range.water && !impl_->waterfall.falls.empty();
    if (range.water) impl_->waterfall.last_draw_count = 0;
    if (order.empty() && !water && !falls) {
        if (range.water) impl_->water.last_patch_count = 0;
        return {}; // opaque-only frame: no copy, no draw
    }
    if (!depth_tex.is_valid() || !hdr_lit.is_valid()) {
        return make_error(ErrorCode::InvalidArgument,
                          "render_transparent requires valid depth and hdr_lit textures.");
    }
    const UVec2 extent = device.texture_extent(hdr_lit);
    const u32 width = (std::max)(extent.x != 0u ? extent.x : camera.width, 1u);
    const u32 height = (std::max)(extent.y != 0u ? extent.y : camera.height, 1u);

    // The ocean is always the farthest transparent layer: it draws first and writes depth, so the
    // glass below re-snapshots hdr_lit (refracting the water) and is depth-tested against it.
    if (range.water) {
        if (auto r = impl_->render_water(device, cmd_list, camera, lights, ibl, depth_tex, hdr_lit, width, height); !r) {
            return r;
        }
        // 2.5-B3 waterfalls over the water they pour into (depth-tested against its surface).
        if (falls) {
            if (auto r = impl_->render_waterfalls(device, cmd_list, camera, lights, ibl, depth_tex, hdr_lit, width, height);
                !r) {
                return r;
            }
        }
    }
    if (order.empty()) {
        return {};
    }
    std::ranges::sort(order, [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<PbrDrawItem> sorted;
    sorted.reserve(order.size());
    for (const auto& entry : order) {
        sorted.push_back(draws[entry.second]);
    }

    // Refraction reads the opaque scene while the pass writes hdr_lit: snapshot it first.
    if (auto r = impl_->snapshot_texture(device, cmd_list, impl_->scene_color_copy, hdr_lit, width, height,
                                         rhi::Format::RGBA16_FLOAT, "pbr_scene_color_copy");
        !r) {
        return r;
    }

    auto instances = pbr_detail::upload_draw_instances(device, impl_->instance_arena, sorted);
    if (!instances) {
        return std::unexpected(instances.error());
    }

    Vec3 sun_ray(lights.sun_direction[0], lights.sun_direction[1], lights.sun_direction[2]);
    const f32 sun_len = glm::length(sun_ray);
    const Vec3 l_to_sun = (std::isfinite(sun_len) && sun_len > 1e-5f) ? (-sun_ray / sun_len)
                                                                       : glm::normalize(Vec3(-0.4f, 0.8f, -0.3f));
    const f32 sun_scale = (std::max)(0.0f, lights.sun.intensity_lux) / 30000.0f;
    const bool has_ibl = ibl.irradiance_cubemap.is_valid() && ibl.prefilter_cubemap.is_valid() &&
                         ibl.brdf_lut.is_valid();

    // Deterministic 60 Hz clock from the frame counter (the camera carries no wall time).
    const f32 time_sec = static_cast<f32>(camera.frame_index) * (1.0f / 60.0f);
    const pbr_detail::TransparentFrameConstantsGpu frame_const{
        .view_proj = camera.view_proj,
        .view = camera.view,
        .camera_pos_near = {camera.shading_eye()[0], camera.shading_eye()[1], camera.shading_eye()[2], camera.near_plane},
        .sun_dir_far = {l_to_sun.x, l_to_sun.y, l_to_sun.z, camera.far_plane},
        .sun_radiance = {lights.sun.color[0] * sun_scale, lights.sun.color[1] * sun_scale,
                         lights.sun.color[2] * sun_scale, time_sec},
        .inv_resolution = {1.0f / static_cast<f32>(width), 1.0f / static_cast<f32>(height)},
        .prefilter_max_mip = impl_->prefilter_max_mip_for(ibl),
        .flags = has_ibl ? 1u : 0u,
        .ibl_params = {pbr_detail::light_scale(camera.ibl_intensity), 0.0f, 0.0f, 0.0f},
    };
    auto frame_slice = impl_->ubo_arena.upload(device, pbr_detail::as_bytes(frame_const));
    if (!frame_slice) {
        return std::unexpected(frame_slice.error());
    }

    cmd_list.begin_render_pass({
        .color_targets = {hdr_lit},
        .clear_colors = {{.rgba = {0.0f, 0.0f, 0.0f, 1.0f}, .should_clear = false}},
        .width = width,
        .height = height,
        .debug_name = "pbr_transparent_forward",
    });
    cmd_list.set_pipeline(impl_->transparent_pso);
    cmd_list.set_uniform_buffer(0, 0, frame_slice->buffer, frame_slice->offset_bytes, frame_slice->size_bytes);
    cmd_list.set_sampler(0, 6, impl_->linear_repeat_sampler);
    cmd_list.set_storage_buffer(0, 7, instances->slice.buffer, instances->slice.offset_bytes,
                                instances->slice.size_bytes);
    cmd_list.set_texture(0, 8, impl_->scene_color_copy);
    cmd_list.set_texture(0, 9, depth_tex);
    cmd_list.set_texture(0, 10, has_ibl ? ibl.prefilter_cubemap : impl_->fallback_cube_tex);
    cmd_list.set_texture(0, 11, has_ibl ? ibl.irradiance_cubemap : impl_->fallback_cube_tex);
    cmd_list.set_texture(0, 12, has_ibl ? ibl.brdf_lut : impl_->fallback_brdf_tex);
    cmd_list.set_sampler(0, 13, impl_->linear_clamp_sampler);
    cmd_list.set_sampler(0, 14, impl_->point_clamp_sampler);

    rhi::PipelineHandle bound_pso = impl_->transparent_pso;
    for (usize i = 0; i < sorted.size(); ++i) {
        const PbrDrawItem& draw = sorted[i];
        if (instances->count[i] == 0u) {
            continue;
        }
        rhi::PipelineHandle pso = impl_->transparent_pso;
        if (draw.material.fx) { // Phase I-4 shield / cloak / see-through
            auto fx_pso = impl_->bind_fx_transparent(device, cmd_list, draw);
            if (!fx_pso) {
                cmd_list.end_render_pass();
                return std::unexpected(fx_pso.error());
            }
            pso = *fx_pso;
        }
        if (!(pso == bound_pso)) {
            cmd_list.set_pipeline(pso);
            bound_pso = pso;
        }
        const PbrMaterialData& mat = draw.material;
        const bool has_normal = mat.normal_tex.is_valid();
        const bool has_emissive = mat.emissive_tex.is_valid();
        const pbr_detail::TransparentDrawConstantsGpu draw_const{
            .base_color_factor = mat.base_color_factor,
            .pbr_factors = {mat.metallic_factor, mat.roughness_factor,
                            has_normal ? mat.normal_scale : 0.0f, has_emissive ? 1.0f : 0.0f},
            .emissive_factor = {mat.emissive_factor[0], mat.emissive_factor[1], mat.emissive_factor[2], 0.0f},
            .transmission = {std::clamp(mat.transmission, 0.0f, 1.0f), (std::max)(mat.ior, 1.0f),
                             (std::max)(mat.absorption_distance, 1e-3f),
                             finite_clamp(mat.max_refraction_path, 0.01f, 50.0f, 1.0f)},
            .instance_params = {instances->first[i], pbr_detail::is_bc5(device, mat.normal_tex), 0u, 0u},
            .water_params = {finite_clamp(mat.water_foam_depth, 0.0f, 50.0f, 0.0f),
                             finite_clamp(mat.water_normal_scroll_speed, 0.0f, 10.0f, 0.0f),
                             finite_clamp(mat.ssr_reflection, 0.0f, 1.0f, 0.0f),
                             finite_clamp(mat.env_reflection, 0.0f, 4.0f, 1.0f)},
            .uv_matrix = pbr_detail::uv_matrix_of(mat),
            .uv_offset = pbr_detail::uv_offset_of(mat),
        };
        auto draw_slice = impl_->ubo_arena.upload(device, pbr_detail::as_bytes(draw_const));
        if (!draw_slice) {
            cmd_list.end_render_pass();
            return std::unexpected(draw_slice.error());
        }
        cmd_list.set_uniform_buffer(0, 1, draw_slice->buffer, draw_slice->offset_bytes, draw_slice->size_bytes);
        cmd_list.set_texture(0, 2, mat.albedo_tex.is_valid() ? mat.albedo_tex : impl_->fallback_white_tex);
        cmd_list.set_texture(0, 3, has_normal ? mat.normal_tex : impl_->fallback_normal_tex);
        cmd_list.set_texture(0, 4, mat.metallic_roughness_tex.is_valid() ? mat.metallic_roughness_tex
                                                                          : impl_->fallback_white_tex);
        cmd_list.set_texture(0, 5, has_emissive ? mat.emissive_tex : impl_->fallback_black_tex);
        cmd_list.set_vertex_buffer(0, draw.vertex_buffer, 0);
        cmd_list.set_index_buffer(draw.index_buffer, 0, true);
        cmd_list.draw_indexed({.index_count = draw.index_count,
                               .instance_count = instances->count[i],
                               .first_index = draw.first_index});
    }
    cmd_list.end_render_pass();
    return {};
}

void PbrPipeline::set_late_transparents(bool late) noexcept {
    if (impl_) impl_->late_transparents = late;
}

void PbrPipeline::set_external_lighting(PbrExternalLighting lighting) {
    if (impl_) impl_->external_lighting = std::move(lighting);
}

Result<void> PbrPipeline::Impl::snapshot_texture(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd_list,
                                                 rhi::TextureHandle& dst, rhi::TextureHandle src, u32 width,
                                                 u32 height, rhi::Format format, const char* name) {
    if (dst.is_valid()) {
        const UVec2 copy_extent = device.texture_extent(dst);
        if (copy_extent.x != width || copy_extent.y != height) {
            // The previous frame (in flight) and this unsubmitted list may still use it: retire
            // until both submissions after the current completed count have finished.
            retired_scene_copies.push_back({dst, device.completed_submission_count() + 2u});
            dst = {};
        }
    }
    if (!dst.is_valid()) {
        auto tex = device.create_texture({.width = width, .height = height, .format = format, .debug_name = name});
        if (!tex) {
            return std::unexpected(tex.error());
        }
        dst = *tex;
    }
    cmd_list.copy_texture(dst, src);
    return {};
}

} // namespace yr::render
