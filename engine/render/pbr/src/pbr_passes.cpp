#include "pbr_internal.hpp"
#include "pbr_shader_utils.hpp"
#include "yunreal/render/clip_cull.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

namespace yr::render {

namespace {

/// A cullable draw whose world bounds miss the pass's clip volume draws nothing there.
[[nodiscard]] bool outside_pass(const PbrDrawItem& draw, const Mat4& view_proj) noexcept {
    const auto& b = draw.world_bounds;
    return draw.cullable &&
           aabb_outside_clip(view_proj, Vec3(b[0], b[1], b[2]), Vec3(b[3], b[4], b[5]), kDrawCullMargin);
}

} // namespace

u32 PbrPipeline::csm_resolution(const PbrLightData& lights, u32 fallback) noexcept {
    return lights.sun.shadow_resolution == 0u ? fallback : std::clamp(lights.sun.shadow_resolution, 256u, 4096u);
}

void PbrPipeline::compute_csm_cascades(const PbrCameraData& camera,
                                       const PbrLightData& lights,
                                       u32 shadow_map_resolution,
                                       CsmCascadeData& out_csm) {
    pbr_detail::compute_csm_cascades(camera, lights, shadow_map_resolution, out_csm);
}

Result<void> PbrPipeline::render_shadow_cascades(rhi::IRhiDevice& device,
                                                 rhi::IRhiCommandList& cmd_list,
                                                 const PbrCameraData& camera,
                                                 const PbrLightData& lights,
                                                 std::span<const PbrDrawItem> draws,
                                                 CsmCascadeData& out_csm) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument,
                          "PbrPipeline must be initialized before render_shadow_cascades.");
    }

    // The RDG may hand in a shadow array sized by the .yun.rdg.json, not by desc: snap to its texels.
    const u32 rdg_res = out_csm.shadow_array_tex.is_valid() ? device.texture_extent(out_csm.shadow_array_tex).x : 0u;
    const u32 shadow_res = rdg_res != 0u ? rdg_res : impl_->desc.shadow_map_resolution;
    pbr_detail::compute_csm_cascades(camera, lights, shadow_res, out_csm);

    if (!out_csm.shadow_array_tex.is_valid()) {
        if (!impl_->owned_shadow_array_tex.is_valid()) {
            auto tex_res = device.create_texture({
                .width = shadow_res,
                .height = shadow_res,
                .mip_levels = 1,
                .format = rhi::Format::D32_FLOAT,
                .render_target = true,
                .debug_name = "pbr_owned_csm_shadow_array",
                .array_size = CsmCascadeData::kMaxCascades,
            });
            if (!tex_res) {
                return std::unexpected(tex_res.error());
            }
            impl_->owned_shadow_array_tex = *tex_res;
        }
        out_csm.shadow_array_tex = impl_->owned_shadow_array_tex;
    }

    const bool draw_casters = impl_->desc.enable_csm && lights.sun.cast_shadows && !draws.empty();
    pbr_detail::InstanceUpload instances{};
    if (draw_casters) {
        // One upload serves all cascades: every cascade reads the same transforms.
        auto inst_res = pbr_detail::upload_draw_instances(device, impl_->instance_arena, draws);
        if (!inst_res) {
            return std::unexpected(inst_res.error());
        }
        instances = std::move(*inst_res);
    }

    const bool sun_casts = impl_->desc.enable_csm && lights.sun.cast_shadows;
    auto foliage_ctx = impl_->foliage_context(device);
    if (sun_casts) {
        if (auto r = impl_->foliage.cull_shadows(foliage_ctx, cmd_list, camera, out_csm); !r) return r;
    }
    for (u32 c = 0; c < out_csm.cascade_count; ++c) {
        cmd_list.begin_render_pass({
            .depth_target = out_csm.shadow_array_tex,
            .clear_depth = true,
            .depth_clear_value = 1.0f,
            .width = 0,
            .height = 0,
            .debug_name = "csm_cascade_" + std::to_string(c),
            .depth_mip_level = 0,
            .depth_array_slice = c,
        });

        if (draw_casters) {
            rhi::PipelineHandle bound_pso{};
            const Mat4 cascade_view_proj = pbr_detail::mat4_from_array(out_csm.light_view_proj[c]);
            for (usize i = 0; i < draws.size(); ++i) {
                const PbrDrawItem& draw = draws[i];
                // ponytail: transparent surfaces cast no CSM shadow (no colored/partial shadows).
                if (instances.count[i] == 0u || draw.material.is_transparent()) {
                    continue;
                }
                bool masked = draw.material.alpha_cutoff > 0.0f;
                pbr_detail::ShadowDrawConstantsGpu draw_const{
                    .light_view_proj = out_csm.light_view_proj[c],
                    .mask_params = {draw.material.alpha_cutoff, draw.material.base_color_factor[3],
                                    draw.material.uv_transform[4], draw.material.uv_transform[5]},
                    .instance_params = {instances.first[i], 0u, 0u, 0u},
                    .uv_matrix = pbr_detail::uv_matrix_of(draw.material),
                };
                if (draw.deform.vat_frames.is_valid()) { // item 202 VAT (shadow_deform.slang)
                    draw_const.instance_params[1] = draw.deform.vat_vertex_count;
                    draw_const.instance_params[2] = draw.deform.vat_frame_count;
                }
                auto slice_res = impl_->ubo_arena.upload(device, pbr_detail::as_bytes(draw_const));
                if (!slice_res) {
                    cmd_list.end_render_pass();
                    return std::unexpected(slice_res.error());
                }
                // Culled after the upload: the ring offsets of later draws stay view-independent.
                if (outside_pass(draw, cascade_view_proj)) {
                    continue;
                }
                rhi::PipelineHandle pso = masked ? impl_->shadow_mask_pso : impl_->shadow_pso;
                if (draw.deform.vat_frames.is_valid() || draw.deform.face_shade.is_valid()) {
                    auto vat_pso = impl_->bind_deform_shadow(device, cmd_list, draw, instances.count[i]);
                    if (!vat_pso) {
                        cmd_list.end_render_pass();
                        return std::unexpected(vat_pso.error());
                    }
                    if (vat_pso->is_valid()) {
                        pso = *vat_pso;
                        masked = false;
                    }
                }
                if (draw.material.fx) { // Phase I-4: the caster is cut by the same mask
                    auto fx_pso = impl_->bind_fx_shadow(device, cmd_list, draw);
                    if (!fx_pso) {
                        cmd_list.end_render_pass();
                        return std::unexpected(fx_pso.error());
                    }
                    if (fx_pso->is_valid()) {
                        pso = *fx_pso;
                        masked = true; // the mask texture and sampler are part of its bindings
                    }
                }
                if (!(pso == bound_pso)) {
                    cmd_list.set_pipeline(pso);
                    bound_pso = pso;
                }
                cmd_list.set_uniform_buffer(0, 0, slice_res->buffer, slice_res->offset_bytes, slice_res->size_bytes);
                cmd_list.set_storage_buffer(0, 3, instances.slice.buffer, instances.slice.offset_bytes,
                                            instances.slice.size_bytes);
                if (masked) {
                    cmd_list.set_texture(0, 1, draw.material.albedo_tex.is_valid()
                                                   ? draw.material.albedo_tex
                                                   : impl_->fallback_white_tex);
                    cmd_list.set_sampler(0, 2, impl_->linear_repeat_sampler);
                }
                cmd_list.set_vertex_buffer(0, draw.vertex_buffer, 0);
                cmd_list.set_index_buffer(draw.index_buffer, 0, true);
                // SV_InstanceID is 0-based; the draw's base comes from instance_params.x.
                const bool shadow_lod = draw.deform.shadow_range[1] != 0u;
                cmd_list.draw_indexed({.index_count = shadow_lod ? draw.deform.shadow_range[1] : draw.index_count,
                                       .instance_count = instances.count[i],
                                       .first_index = shadow_lod ? draw.deform.shadow_range[0] : draw.first_index});
            }
        }

        cmd_list.end_render_pass();
        // Terrain casters in their own pass (timed as terrain_shadow_<c>); also for terrain-only scenes.
        if (sun_casts) {
            if (auto r = impl_->render_terrain_shadow(device, cmd_list, camera, out_csm.light_view_proj[c],
                                                      out_csm.shadow_array_tex, c);
                !r) {
                return r;
            }
            if (auto r = impl_->foliage.render_shadow(foliage_ctx, cmd_list, camera, out_csm.light_view_proj[c],
                                                      lights.sun_direction, out_csm.shadow_array_tex, c);
                !r) {
                return r;
            }
        }
    }

    return {};
}

Result<void> PbrPipeline::render_gbuffer(rhi::IRhiDevice& device,
                                         rhi::IRhiCommandList& cmd_list,
                                         const PbrCameraData& camera,
                                         std::span<const PbrDrawItem> draws,
                                         const PbrGbufferTargets& targets) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument,
                          "PbrPipeline must be initialized before render_gbuffer.");
    }
    if (!targets.albedo.is_valid() || !targets.normal.is_valid() ||
        !targets.roughness_metallic.is_valid() || !targets.velocity.is_valid() ||
        !targets.depth.is_valid()) {
        return make_error(ErrorCode::InvalidArgument,
                          "PbrGbufferTargets must provide valid albedo, normal, roughness_metallic, velocity, and depth textures.");
    }

    const u32 width = (std::max)(camera.width, 1u);
    const u32 height = (std::max)(camera.height, 1u);

    const auto wet = pbr_detail::water_wet_constants(impl_->water.data);
    const auto eye = camera.shading_eye(); // view vectors only (rim, parallax, interiors)
    pbr_detail::GbufferFrameConstantsGpu frame_const{
        .view_proj = camera.view_proj,
        .prev_view_proj = camera.prev_view_proj,
        .jitter = camera.jitter,
        .inv_resolution = {1.0f / static_cast<f32>(width), 1.0f / static_cast<f32>(height)},
        .camera_pos = {eye[0], eye[1], eye[2], 1.0f},
        .wet0 = wet[0],
        .wet1 = wet[1],
        .wet = pbr_detail::surface_wetness_constants(impl_->wetness),
    };
    // Terrain under meshes for the extended surface's terrain blend (no terrain: spacing 0 = off).
    const std::optional<PbrTerrainData>& terrain = impl_->terrain.data;
    const bool tb_layers = terrain.has_value() && terrain->heights.is_valid() && terrain->width >= 2u &&
                           terrain->depth >= 2u && terrain->layer_albedo_height.is_valid() &&
                           terrain->layer_normal.is_valid() && terrain->layer_orm.is_valid() && terrain->layer_count > 0u;
    if (tb_layers) {
        const PbrTerrainData& t = *terrain;
        const u32 splats = !t.splatmaps[0].is_valid() ? 0u : (t.splatmaps[1].is_valid() ? 2u : 1u);
        frame_const.tb_origin_spacing = {t.origin[0], t.origin[1], t.origin[2], t.sample_spacing_m};
        frame_const.tb_extent = {static_cast<f32>(t.width - 1u) * t.sample_spacing_m,
                                 static_cast<f32>(t.depth - 1u) * t.sample_spacing_m, static_cast<f32>(t.width),
                                 static_cast<f32>(t.depth)};
        frame_const.tb_material = {static_cast<f32>((std::min)(t.layer_count, PbrTerrainData::kMaxLayers)),
                                   (std::max)(t.blend_depth, 1e-3f), t.macro_albedo.is_valid() ? 1.0f : 0.0f,
                                   static_cast<f32>(splats)};
        std::copy(t.layer_tiling_m.begin(), t.layer_tiling_m.end(), frame_const.tb_tiling_m.begin());
        frame_const.tb_misc = {t.anti_tiling ? 1.0f : 0.0f, std::clamp(t.macro_tint_strength, 0.0f, 1.0f), 0.0f, 0.0f};
    }
    frame_const.tb_misc[2] = impl_->desc.reversed_z ? 1.0f : 0.0f;
    frame_const.tb_misc[3] = std::clamp(impl_->surface_finish.surface_detail, 0.0f, 1.0f);
    auto frame_slice = impl_->ubo_arena.upload(device, pbr_detail::as_bytes(frame_const));
    if (!frame_slice) {
        return std::unexpected(frame_slice.error());
    }

    auto instances = pbr_detail::upload_draw_instances(device, impl_->instance_arena, draws);
    if (!instances) {
        return std::unexpected(instances.error());
    }

    const bool has_emissive_target = targets.emissive.is_valid();
    std::vector<rhi::TextureHandle> color_targets = {
        targets.albedo,
        targets.normal,
        targets.roughness_metallic,
        targets.velocity,
    };
    std::vector<rhi::ClearColor> clear_colors = {
        {.rgba = {0.0f, 0.0f, 0.0f, 0.0f}, .should_clear = true},
        {.rgba = {0.0f, 0.0f, 0.0f, 0.0f}, .should_clear = true},
        {.rgba = {0.0f, 1.0f, 0.0f, 0.0f}, .should_clear = true},
        {.rgba = {0.0f, 0.0f, 0.0f, 0.0f}, .should_clear = true},
    };
    if (has_emissive_target) {
        color_targets.push_back(targets.emissive);
        clear_colors.push_back({.rgba = {0.0f, 0.0f, 0.0f, 0.0f}, .should_clear = true});
    }
    cmd_list.begin_render_pass({
        .color_targets = std::move(color_targets),
        .clear_colors = std::move(clear_colors),
        .depth_target = targets.depth,
        .clear_depth = true,
        .depth_clear_value = impl_->desc.reversed_z ? 0.0f : 1.0f,
        .width = width,
        .height = height,
        .debug_name = "pbr_gbuffer",
    });

    cmd_list.set_pipeline(has_emissive_target ? impl_->gbuffer_pso : impl_->gbuffer_legacy_pso);
    cmd_list.set_uniform_buffer(0, 0, frame_slice->buffer, frame_slice->offset_bytes, frame_slice->size_bytes);
    cmd_list.set_sampler(0, 6, impl_->linear_repeat_sampler);
    cmd_list.set_storage_buffer(0, 7, instances->slice.buffer, instances->slice.offset_bytes,
                                instances->slice.size_bytes);
    {
        const auto layer_or = [&](rhi::TextureHandle h) { return tb_layers && h.is_valid() ? h : impl_->terrain.fallback_layers; };
        const PbrTerrainData* t = tb_layers ? &*terrain : nullptr;
        cmd_list.set_texture(0, 12, t ? t->heights : impl_->fallback_white_tex);
        cmd_list.set_texture(0, 13, t && t->splatmaps[0].is_valid() ? t->splatmaps[0] : impl_->fallback_black_tex);
        cmd_list.set_texture(0, 14, t && t->splatmaps[1].is_valid() ? t->splatmaps[1] : impl_->fallback_black_tex);
        cmd_list.set_texture(0, 15, layer_or(t ? t->layer_albedo_height : rhi::TextureHandle{}));
        cmd_list.set_texture(0, 16, layer_or(t ? t->layer_normal : rhi::TextureHandle{}));
        cmd_list.set_texture(0, 17, layer_or(t ? t->layer_orm : rhi::TextureHandle{}));
        cmd_list.set_texture(0, 18, t && t->macro_albedo.is_valid() ? t->macro_albedo : impl_->fallback_white_tex);
        cmd_list.set_sampler(0, 19, impl_->linear_clamp_sampler);
    }
    const rhi::PipelineHandle base_pso = has_emissive_target ? impl_->gbuffer_pso : impl_->gbuffer_legacy_pso;
    rhi::PipelineHandle bound_pso = base_pso;

    const Mat4 camera_view_proj = pbr_detail::mat4_from_array(camera.view_proj); // jittered, as rasterized
    for (usize i = 0; i < draws.size(); ++i) {
        const PbrDrawItem& draw = draws[i];
        if (instances->count[i] == 0u || draw.material.is_transparent()) {
            continue; // drawn later by render_transparent
        }
        const bool has_normal = draw.material.normal_tex.is_valid();
        const bool has_emissive = draw.material.emissive_tex.is_valid();

        pbr_detail::GbufferDrawConstantsGpu draw_const{
            .base_color_factor = draw.material.base_color_factor,
            .pbr_factors = {
                draw.material.metallic_factor,
                draw.material.roughness_factor,
                has_normal ? draw.material.normal_scale : 0.0f,
                has_emissive ? 1.0f : 0.0f,
            },
            .emissive_factor = {
                draw.material.emissive_factor[0],
                draw.material.emissive_factor[1],
                draw.material.emissive_factor[2],
                draw.material.alpha_cutoff,
            },
            .instance_params = {instances->first[i], pbr_detail::is_bc5(device, draw.material.normal_tex), 0u, 0u},
            .detail_params = {
                draw.material.detail_tiling[0],
                draw.material.detail_tiling[1],
                draw.material.detail_strength,
                draw.material.translucency,
            },
            .triplanar_params = {
                draw.material.triplanar_slope_threshold,
                draw.material.triplanar_strength,
                draw.material.double_sided ? 1.0f : 0.0f,
                draw.material.trust_winding ? 0.0f : 1.0f,
            },
            .highlight = draw.material.highlight,
            .layering = pbr_detail::layering_constants(draw.material.layering),
            .uv_matrix = pbr_detail::uv_matrix_of(draw.material),
            .uv_offset = pbr_detail::uv_offset_of(draw.material),
        };
        const bool ext = draw.material.needs_surface_ext();
        if (ext) {
            const auto se = pbr_detail::surface_ext_constants(draw.material);
            draw_const.surface0 = se[0];
            draw_const.surface1 = se[1];
        }
        draw_const.surface1[3] = (std::max)(draw.material.surface_detail, 0.0f);
        draw_const.layering[3][2] = std::clamp(draw.material.per_instance_variation, 0.0f, 1.0f);
        draw_const.interior = pbr_detail::interior_constants(draw.material);
        if (draw.deform.vat_frames.is_valid()) { // item 202 VAT: vertex / frame count (gbuffer_deform.slang)
            draw_const.instance_params[2] = draw.deform.vat_vertex_count;
            draw_const.instance_params[3] = draw.deform.vat_frame_count;
        } else if (draw.deform.face_shade.is_valid()) { // item 225 (gbuffer_face.slang)
            draw_const.instance_params[2] = draw.deform.face_history ? 0u : 1u;
        }
        auto draw_slice = impl_->ubo_arena.upload(device, pbr_detail::as_bytes(draw_const));
        if (!draw_slice) {
            cmd_list.end_render_pass();
            return std::unexpected(draw_slice.error());
        }
        if (outside_pass(draw, camera_view_proj)) {
            continue; // after the upload, like the CSM passes
        }

        rhi::PipelineHandle pso = base_pso;
        if (ext) {
            const bool pdo = draw.material.pixel_depth_offset && draw_const.surface1[0] > 0.0f;
            pso = pdo ? (has_emissive_target ? impl_->gbuffer_pdo_pso : impl_->gbuffer_pdo_legacy_pso)
                      : (has_emissive_target ? impl_->gbuffer_ext_pso : impl_->gbuffer_ext_legacy_pso);
        }
        if (draw.material.per_instance_variation > 0.0f && // deform / fx below replace it: no variation there
            !(ext && draw.material.pixel_depth_offset && draw_const.surface1[0] > 0.0f)) {
            pso = impl_->gbuffer_var_pso[(ext ? 2u : 0u) + (has_emissive_target ? 0u : 1u)];
        }
        if (draw.deform.prev_positions.is_valid() || draw.deform.vat_frames.is_valid() || draw.deform.face_shade.is_valid()) {
            auto deform_pso = impl_->bind_deform_gbuffer(device, cmd_list, draw, instances->count[i], has_emissive_target);
            if (!deform_pso) {
                cmd_list.end_render_pass();
                return std::unexpected(deform_pso.error());
            }
            if (deform_pso->is_valid()) pso = *deform_pso;
        }
        if (draw.material.fx && has_emissive_target) { // Phase I-4 dissolve / fluid layer
            auto fx_pso = impl_->bind_fx_gbuffer(device, cmd_list, draw,
                                                 draw.material.pixel_depth_offset && draw_const.surface1[0] > 0.0f);
            if (!fx_pso) {
                cmd_list.end_render_pass();
                return std::unexpected(fx_pso.error());
            }
            if (fx_pso->is_valid()) pso = *fx_pso;
        }
        if (pso != bound_pso) {
            cmd_list.set_pipeline(pso);
            bound_pso = pso;
        }
        cmd_list.set_uniform_buffer(0, 1, draw_slice->buffer, draw_slice->offset_bytes, draw_slice->size_bytes);
        cmd_list.set_texture(0, 11, draw.material.height_tex.is_valid() ? draw.material.height_tex : impl_->fallback_white_tex);
        cmd_list.set_texture(0, 2, draw.material.albedo_tex.is_valid() ? draw.material.albedo_tex : impl_->fallback_white_tex);
        cmd_list.set_texture(0, 3, has_normal ? draw.material.normal_tex : impl_->fallback_normal_tex);
        cmd_list.set_texture(0, 4, draw.material.metallic_roughness_tex.is_valid() ? draw.material.metallic_roughness_tex : impl_->fallback_white_tex);
        cmd_list.set_texture(0, 5, has_emissive ? draw.material.emissive_tex : impl_->fallback_black_tex);
        cmd_list.set_texture(0, 8, draw.material.detail_albedo_tex.is_valid() ? draw.material.detail_albedo_tex : impl_->fallback_white_tex);
        cmd_list.set_texture(0, 9, draw.material.detail_normal_tex.is_valid() ? draw.material.detail_normal_tex : impl_->fallback_normal_tex);
        cmd_list.set_texture(0, 10, draw.material.occlusion_tex.is_valid() ? draw.material.occlusion_tex : impl_->fallback_white_tex);
        cmd_list.set_vertex_buffer(0, draw.vertex_buffer, 0);
        cmd_list.set_index_buffer(draw.index_buffer, 0, true);
        cmd_list.draw_indexed({.index_count = draw.index_count,
                               .instance_count = instances->count[i],
                               .first_index = draw.first_index});
    }

    cmd_list.end_render_pass();
    if (auto r = impl_->render_terrain_gbuffer(device, cmd_list, camera, targets); !r) return r;
    auto foliage_ctx = impl_->foliage_context(device); // GPU-culled foliage after all opaque casters of the Hi-Z
    if (auto r = impl_->foliage.render_gbuffer(foliage_ctx, cmd_list, camera, targets); !r) return r;
    // Grass last: thin blades never feed the foliage Hi-Z.
    if (!impl_->terrain.data.has_value()) return {};
    pbr_detail::GrassContext grass_ctx{.device = device, .ubo = impl_->ubo_arena,
                                       .clamp_sampler = impl_->linear_clamp_sampler,
                                       .white = impl_->fallback_white_tex,
                                       .fallback_layers = impl_->terrain.fallback_layers,
                                       .reversed_z = impl_->desc.reversed_z};
    return impl_->grass.render_gbuffer(grass_ctx, cmd_list, camera, targets, *impl_->terrain.data);
}

Result<void> PbrPipeline::render_gtao(rhi::IRhiDevice& device,
                                      rhi::IRhiCommandList& cmd_list,
                                      const PbrCameraData& camera,
                                      rhi::TextureHandle depth_tex,
                                      rhi::TextureHandle normal_tex,
                                      rhi::TextureHandle out_ao_tex) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument,
                          "PbrPipeline must be initialized before render_gtao.");
    }
    if (!depth_tex.is_valid() || !normal_tex.is_valid() || !out_ao_tex.is_valid()) {
        return make_error(ErrorCode::InvalidArgument,
                          "render_gtao requires valid depth, normal, and output AO textures.");
    }

    // Run at the AO target's resolution (half-res in the default graph): the shader reads
    // full-res depth/normal through UVs, so only the output grid shrinks.
    const UVec2 ao_extent = device.texture_extent(out_ao_tex);
    const u32 width = (std::max)(ao_extent.x != 0u ? ao_extent.x : camera.width, 1u);
    const u32 height = (std::max)(ao_extent.y != 0u ? ao_extent.y : camera.height, 1u);

    pbr_detail::GtaoConstantsGpu gtao_const{
        .inv_view_proj = camera.inv_view_proj,
        .view = camera.view,
        .proj = camera.proj,
        .inv_resolution = {1.0f / static_cast<f32>(width), 1.0f / static_cast<f32>(height)},
        .width = width,
        .height = height,
        .near_plane = camera.signed_near((std::max)(camera.near_distance(), 0.01f)),
        .far_plane = (std::max)(camera.far_plane, camera.near_distance() + 1.0f),
        .radius = (std::max)(camera.gtao_radius, 0.05f),
        .intensity = impl_->desc.enable_gtao ? (std::max)(camera.gtao_intensity, 0.0f) : 0.0f,
        .frame_index = camera.frame_index,
        .min_radius_px = std::isfinite(camera.gtao_min_radius_px) ? std::clamp(camera.gtao_min_radius_px, 0.0f, 64.0f) : 0.0f,
    };

    auto slice_res = impl_->ubo_arena.upload(device, pbr_detail::as_bytes(gtao_const));
    if (!slice_res) {
        return std::unexpected(slice_res.error());
    }

    cmd_list.set_compute_pipeline(impl_->gtao_pso);
    cmd_list.set_uniform_buffer(0, 0, slice_res->buffer, slice_res->offset_bytes, slice_res->size_bytes);
    cmd_list.set_texture(0, 1, depth_tex);
    cmd_list.set_texture(0, 2, normal_tex);
    cmd_list.set_sampler(0, 3, impl_->point_clamp_sampler);
    cmd_list.set_storage_texture(0, 4, out_ao_tex, 0, 0);
    cmd_list.dispatch((width + 7u) / 8u, (height + 7u) / 8u, 1u, "pbr_gtao");
    return {};
}

Result<void> PbrPipeline::render_deferred_lighting(rhi::IRhiDevice& device,
                                                   rhi::IRhiCommandList& cmd_list,
                                                   const PbrCameraData& camera,
                                                   const PbrLightData& lights,
                                                   const PbrGbufferTargets& gbuffer,
                                                   const IblResources& ibl,
                                                   const CsmCascadeData& csm,
                                                   rhi::TextureHandle out_hdr_lit) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument,
                          "PbrPipeline must be initialized before render_deferred_lighting.");
    }
    if (!gbuffer.albedo.is_valid() || !gbuffer.normal.is_valid() ||
        !gbuffer.roughness_metallic.is_valid() || !gbuffer.depth.is_valid() ||
        !out_hdr_lit.is_valid()) {
        return make_error(ErrorCode::InvalidArgument,
                          "render_deferred_lighting requires valid G-Buffer and output HDR textures.");
    }

    const u32 width = (std::max)(camera.width, 1u);
    const u32 height = (std::max)(camera.height, 1u);

    const size_t pl_count_raw = (std::min)(lights.point_lights.size(), lights.point_light_positions.size());
    const u32 pl_count = static_cast<u32>((std::min)(pl_count_raw, static_cast<size_t>(pbr_detail::kMaxPointLightsPerDraw)));

    std::vector<pbr_detail::PointLightGpu> gpu_lights((std::max)(pl_count, 1u));
    constexpr f32 kLumensToRadiance = 1.0f / (4.0f * std::numbers::pi_v<f32> * 25.0f);
    for (u32 i = 0; i < pl_count; ++i) {
        const auto& pl = lights.point_lights[i];
        const auto& pos = lights.point_light_positions[i];
        gpu_lights[i] = pbr_detail::PointLightGpu{
            .position_radius = {pos[0], pos[1], pos[2], (std::max)(pl.radius, 0.05f)},
            .color_intensity = {
                pl.color[0],
                pl.color[1],
                pl.color[2],
                (std::max)(0.0f, pl.intensity_lumens) * kLumensToRadiance,
            },
        };
    }

    const auto pl_bytes = std::span<const u8>(
        reinterpret_cast<const u8*>(gpu_lights.data()),
        gpu_lights.size() * sizeof(pbr_detail::PointLightGpu));
    auto pl_slice = impl_->point_light_arena.upload(device, pl_bytes);
    if (!pl_slice) {
        return std::unexpected(pl_slice.error());
    }

    Vec3 sun_ray(lights.sun_direction[0], lights.sun_direction[1], lights.sun_direction[2]);
    const f32 sun_len = glm::length(sun_ray);
    const Vec3 l_to_sun = (std::isfinite(sun_len) && sun_len > 1e-5f) ? (-sun_ray / sun_len)
                                                                       : glm::normalize(Vec3(-0.4f, 0.8f, -0.3f));
    const f32 sun_scale = (std::max)(0.0f, lights.sun.intensity_lux) / 30000.0f;

    const bool has_csm = impl_->desc.enable_csm && csm.shadow_array_tex.is_valid() && csm.cascade_count > 0u;
    const bool has_gtao = impl_->desc.enable_gtao && gbuffer.gtao.is_valid();
    const bool has_ibl = ibl.env_cubemap.is_valid() && ibl.irradiance_cubemap.is_valid() &&
                         ibl.prefilter_cubemap.is_valid() && ibl.brdf_lut.is_valid();

    u32 flags = 0u;
    if (has_csm) flags |= 1u;
    if (has_gtao) flags |= 2u;
    if (has_ibl) flags |= 4u;
    if (has_ibl && ibl.is_custom_hdri) flags |= 8u;
    if (gbuffer.emissive.is_valid()) flags |= 16u;
    // 2026 lighting: probe irradiance replaces the IBL irradiance where covered; ReSTIR DI radiance
    // replaces the point-light loop.
    const PbrExternalLighting& ext = impl_->external_lighting;
    if (ext.diffuse_irradiance.is_valid()) flags |= 32u;
    if (ext.direct_radiance.is_valid()) flags |= 64u;

    pbr_detail::DeferredConstantsGpu def_const{};
    def_const.inv_view_proj = camera.inv_view_proj;
    def_const.view = camera.view;
    def_const.view_proj = camera.view_proj;
    const auto eye = camera.shading_eye();
    def_const.camera_pos_near = {eye[0], eye[1], eye[2], camera.near_plane};
    def_const.sun_dir_far = {l_to_sun.x, l_to_sun.y, l_to_sun.z, camera.far_plane};
    def_const.sun_radiance_shadows = {
        lights.sun.color[0] * sun_scale,
        lights.sun.color[1] * sun_scale,
        lights.sun.color[2] * sun_scale,
        lights.sun.cast_shadows ? 1.0f : 0.0f,
    };
    def_const.csm_split_depths = csm.split_depths;
    def_const.light_view_proj = csm.light_view_proj;
    def_const.point_light_count = ext.direct_radiance.is_valid() ? 0u : pl_count;
    def_const.cascade_count = (std::min)(csm.cascade_count, CsmCascadeData::kMaxCascades);
    def_const.flags = flags;
    def_const.prefilter_max_mip = impl_->prefilter_max_mip_for(ibl);
    const u32 csm_res = has_csm ? device.texture_extent(csm.shadow_array_tex).x : 0u;
    const u32 shadow_res = csm_res != 0u ? csm_res : impl_->desc.shadow_map_resolution;
    def_const.shadow_texel_size = 1.0f / static_cast<f32>((std::max)(shadow_res, 64u));
    // 2.5-B3 waterfalls (forward, later in this pass) sample the same cascades.
    impl_->last_csm = csm;
    if (!has_csm || !lights.sun.cast_shadows) impl_->last_csm.cascade_count = 0u;
    impl_->last_csm_texel = def_const.shadow_texel_size;
    def_const.frame_index = camera.frame_index;
    def_const.contact_shadow_max_length =
        camera.contact_shadows_enabled && std::isfinite(camera.contact_shadow_max_length_m)
            ? (std::max)(camera.contact_shadow_max_length_m, 0.0f)
            : 0.0f;
    def_const.micro_shadow_intensity = std::isfinite(camera.micro_shadow_intensity)
                                           ? std::clamp(camera.micro_shadow_intensity, 0.0f, 1.0f)
                                           : 0.0f;
    def_const.sky_params = pbr_detail::sky_params_of(camera);
    def_const.ssr_params = {std::isfinite(camera.ssr_sky_occlusion) ? std::clamp(camera.ssr_sky_occlusion, 0.0f, 1.0f) : 0.0f,
                            std::isfinite(camera.foliage_transmission) ? std::clamp(camera.foliage_transmission, 0.0f, 1.0f)
                                                                       : 0.0f,
                            0.0f, 0.0f};

    auto ubo_slice = impl_->ubo_arena.upload(device, pbr_detail::as_bytes(def_const));
    if (!ubo_slice) {
        return std::unexpected(ubo_slice.error());
    }
    // ECR-G06 underwater caustics. The FFT Laplacian is last frame's resolve (the FFT runs in the
    // water pass, after this one): a one-frame lag nobody can see.
    const auto& fft = impl_->water.fft;
    const bool fft_ready = fft.resolved && fft.slope_div.is_valid();
    // Interactive ripples step here, so this frame's lighting and water share one state.
    if (auto r = impl_->update_water_ripple(device, cmd_list, camera, lights); !r) return r;
    const auto& ripple = impl_->water.ripple;
    const bool ripple_light = ripple.active && ripple.ready && ripple.light_ready;
    const auto fx_const = pbr_detail::water_fx_constants(impl_->water.data, impl_->water.extra, fft_ready,
                                                         ripple_light ? &ripple : nullptr);
    auto fx_slice = impl_->ubo_arena.upload(device, pbr_detail::as_bytes(fx_const));
    if (!fx_slice) {
        return std::unexpected(fx_slice.error());
    }

    // ECR-G07 cloud shadow on the direct sun term (strength 0 / clouds off = untouched lighting).
    const auto cloud_c = pbr_detail::cloud_shadow_constants(impl_->atmo.frame);
    auto cloud_slice = impl_->ubo_arena.upload(device, pbr_detail::as_bytes(cloud_c));
    if (!cloud_slice) {
        return std::unexpected(cloud_slice.error());
    }

    cmd_list.begin_render_pass({
        .color_targets = {out_hdr_lit},
        .clear_colors = {{.rgba = {0.0f, 0.0f, 0.0f, 1.0f}, .should_clear = false}},
        .width = width,
        .height = height,
        .debug_name = "pbr_deferred_lighting",
    });

    cmd_list.set_pipeline(impl_->deferred_pso);
    cmd_list.set_uniform_buffer(0, 0, ubo_slice->buffer, ubo_slice->offset_bytes, ubo_slice->size_bytes);
    cmd_list.set_texture(0, 1, gbuffer.albedo);
    cmd_list.set_texture(0, 2, gbuffer.normal);
    cmd_list.set_texture(0, 3, gbuffer.roughness_metallic);
    cmd_list.set_texture(0, 4, gbuffer.depth);
    cmd_list.set_texture(0, 5, has_gtao ? gbuffer.gtao : impl_->fallback_white_tex);
    cmd_list.set_texture(0, 6, has_ibl ? ibl.env_cubemap : impl_->fallback_cube_tex);
    cmd_list.set_texture(0, 7, has_ibl ? ibl.irradiance_cubemap : impl_->fallback_cube_tex);
    cmd_list.set_texture(0, 8, has_ibl ? ibl.prefilter_cubemap : impl_->fallback_cube_tex);
    cmd_list.set_texture(0, 9, has_ibl ? ibl.brdf_lut : impl_->fallback_brdf_tex);
    cmd_list.set_texture(0, 10, has_csm ? csm.shadow_array_tex : impl_->fallback_shadow_array_tex);
    cmd_list.set_storage_buffer(0, 11, pl_slice->buffer, pl_slice->offset_bytes, pl_slice->size_bytes);
    cmd_list.set_sampler(0, 12, impl_->linear_clamp_sampler);
    cmd_list.set_sampler(0, 13, impl_->point_clamp_sampler);
    cmd_list.set_sampler(0, 14, impl_->shadow_cmp_sampler);
    cmd_list.set_texture(0, 15, gbuffer.emissive.is_valid() ? gbuffer.emissive : impl_->fallback_black_tex);
    cmd_list.set_uniform_buffer(0, 16, fx_slice->buffer, fx_slice->offset_bytes, fx_slice->size_bytes);
    // Only body 0 (the primary, when its caustics are on) may read the FFT Laplacian.
    cmd_list.set_texture(0, 17, fx_const.bodies[0].wind[2] > 0.5f ? fft.slope_div : impl_->water.fallback_fft);
    cmd_list.set_sampler(0, 18, impl_->linear_repeat_sampler);
    cmd_list.set_uniform_buffer(0, 19, cloud_slice->buffer, cloud_slice->offset_bytes, cloud_slice->size_bytes);
    cmd_list.set_texture(0, 20, pbr_detail::cloud_shadow_on(impl_->atmo.frame) ? impl_->atmo.frame.cloud_shadow
                                                                              : impl_->fallback_white_tex);
    cmd_list.set_texture(0, 21, ext.diffuse_irradiance.is_valid() ? ext.diffuse_irradiance : impl_->fallback_black_tex);
    cmd_list.set_texture(0, 22, ext.direct_radiance.is_valid() ? ext.direct_radiance : impl_->fallback_black_tex);
    cmd_list.set_texture(0, 23, ripple_light ? ripple.light : impl_->fallback_white_tex);
    cmd_list.draw({.vertex_count = 3});
    cmd_list.end_render_pass();

    return {};
}

} // namespace yr::render
