// 2.5-B3 waterfall pass: per waterfall one triangle-list draw of the resampled sheet (no vertex
// buffer, rows in a storage buffer) and an optional pool foam disc, premultiplied-alpha blended over
// hdr_lit with a manual depth test against the scene depth (the water surfaces included). The
// pipeline compiles on first use, so scenes without waterfalls never pay for it.
#include "pbr_internal.hpp"
#include "pbr_shader_utils.hpp"
#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/core/log.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace yr::render {

namespace {

[[nodiscard]] f32 finite_max(f32 v, f32 lo, f32 fallback) noexcept {
    return std::isfinite(v) ? std::max(v, lo) : fallback;
}

[[nodiscard]] f32 unit(f32 v, f32 fallback) noexcept {
    return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : fallback;
}

} // namespace

void PbrPipeline::set_waterfalls(std::vector<PbrWaterfallData> falls) {
    if (!impl_) return;
    if (falls.size() > kMaxWaterfalls) falls.resize(kMaxWaterfalls);
    impl_->waterfall.falls = std::move(falls);
}

u32 PbrPipeline::last_waterfall_draw_count() const noexcept {
    return impl_ ? impl_->waterfall.last_draw_count : 0u;
}

void PbrPipeline::Impl::destroy_waterfalls(rhi::IRhiDevice& device) {
    auto& w = waterfall;
    if (w.pso.is_valid()) device.destroy_pipeline(w.pso);
    for (rhi::ShaderHandle* s : {&w.vs, &w.fs}) {
        if (s->is_valid()) device.destroy_shader(*s);
    }
    w = {};
}

Result<void> PbrPipeline::Impl::render_waterfalls(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd_list,
                                                  const PbrCameraData& camera, const PbrLightData& lights,
                                                  const IblResources& ibl, rhi::TextureHandle depth,
                                                  rhi::TextureHandle hdr_lit, u32 width, u32 height) {
    auto& wf = waterfall;
    wf.last_draw_count = 0;
    if (wf.falls.empty() || wf.failed) return {};
    if (!wf.pso.is_valid()) {
        auto compiled = [&]() -> Result<void> {
            auto dir = pbr_detail::resolve_pbr_shader_dir();
            if (!dir) return std::unexpected(dir.error());
            auto compiler = asset::create_slang_compiler();
            if (!compiler) return std::unexpected(compiler.error());
            for (auto [dst, entry, stage, name] :
                 {std::tuple{&wf.vs, "vs_main", rhi::ShaderStage::Vertex, "pbr_waterfall_vs"},
                  std::tuple{&wf.fs, "fs_main", rhi::ShaderStage::Fragment, "pbr_waterfall_fs"}}) {
                auto res = pbr_detail::compile_pbr_shader(device, **compiler, *dir, "waterfall.slang", entry, stage, name,
                                                          desc.reversed_z);
                if (!res) return std::unexpected(res.error());
                *dst = *res;
            }
            using K = rhi::BindingKind;
            std::vector<rhi::ResourceBindingDesc> bindings = {
                {.binding = 0, .kind = K::ConstantBuffer}, {.binding = 1, .kind = K::ConstantBuffer},
                {.binding = 2, .kind = K::StorageBufferSrv}};
            for (u32 b = 3; b <= 6; ++b) bindings.push_back({.binding = b, .is_texture = true, .kind = K::TextureSrv});
            for (u32 b = 7; b <= 9; ++b) bindings.push_back({.binding = b, .kind = K::Sampler});
            auto pso = device.create_graphics_pipeline({
                .vertex_shader = wf.vs,
                .fragment_shader = wf.fs,
                .bindings = std::move(bindings),
                .color_formats = {rhi::Format::RGBA16_FLOAT},
                .depth_test = false,
                .depth_write = false,
                .cull_back = false,
                .debug_name = "pbr_waterfall_pso",
                .blend_enable = true,
                .blend_equation = rhi::BlendEquation::Premultiplied,
            });
            if (!pso) return std::unexpected(pso.error());
            wf.pso = *pso;
            return {};
        }();
        if (!compiled) {
            log_warn("Waterfall pipeline compile failed; waterfalls are not drawn: " + compiled.error().message);
            std::vector<PbrWaterfallData> keep = std::move(wf.falls);
            destroy_waterfalls(device);
            wf.falls = std::move(keep);
            wf.failed = true;
            return {};
        }
    }

    Vec3 sun_ray(lights.sun_direction[0], lights.sun_direction[1], lights.sun_direction[2]);
    const f32 sun_len = glm::length(sun_ray);
    const Vec3 l_to_sun = (std::isfinite(sun_len) && sun_len > 1e-5f) ? (-sun_ray / sun_len)
                                                                       : glm::normalize(Vec3(-0.4f, 0.8f, -0.3f));
    const f32 sun_scale = std::max(0.0f, lights.sun.intensity_lux) / 30000.0f;
    const bool has_ibl = ibl.irradiance_cubemap.is_valid() && ibl.prefilter_cubemap.is_valid();
    const bool has_csm = last_csm.cascade_count > 0u && last_csm.shadow_array_tex.is_valid();
    // View direction from the view matrix (column-major: third row of the rotation, negated).
    const auto& vm = camera.view;
    const Vec3 fwd = glm::normalize(-Vec3(vm[2], vm[6], vm[10]));
    pbr_detail::WaterfallConstantsGpu c{
        .view_proj = camera.view_proj,
        .light_view_proj = last_csm.light_view_proj,
        .camera_pos_near = {camera.position[0], camera.position[1], camera.position[2], camera.near_plane},
        .sun_dir_far = {l_to_sun.x, l_to_sun.y, l_to_sun.z, camera.far_plane},
        .sun_radiance_time = {lights.sun.color[0] * sun_scale, lights.sun.color[1] * sun_scale,
                              lights.sun.color[2] * sun_scale, 0.0f},
        .screen = {1.0f / static_cast<f32>(width), 1.0f / static_cast<f32>(height), prefilter_max_mip_for(ibl),
                   std::bit_cast<f32>(has_ibl ? 1u : 0u)},
        .sky_params = pbr_detail::sky_params_of(camera),
        .csm_splits = last_csm.split_depths,
        .csm_params = {has_csm ? static_cast<f32>(std::min(last_csm.cascade_count, CsmCascadeData::kMaxCascades)) : 0.0f,
                       last_csm_texel, 0.0f, 0.0f},
        .camera_forward = {fwd.x, fwd.y, fwd.z, 0.0f},
    };

    bool begun = false;
    for (const PbrWaterfallData& w : wf.falls) {
        const auto rows = waterfall::build_rows(w);
        if (rows.empty()) continue;
        c.sun_radiance_time[3] = std::isfinite(w.time_seconds) ? w.time_seconds : 0.0f;
        auto cb = ubo_arena.upload(device, pbr_detail::as_bytes(c));
        if (!cb) return std::unexpected(cb.error());
        std::vector<pbr_detail::WaterfallRowGpu> gpu(rows.size());
        for (usize i = 0; i < rows.size(); ++i) {
            const auto& r = rows[i];
            gpu[i] = {.pos_flow = {r.position.x, r.position.y, r.position.z, r.flow_y},
                      .tangent_speed = {r.tangent.x, r.tangent.y, r.tangent.z, r.speed_mps},
                      .side_half = {r.side.x, r.side.y, r.side.z, r.half_width_m},
                      .normal_drop = {r.normal.x, r.normal.y, r.normal.z, r.drop_m}};
        }
        auto rows_buf = instance_arena.upload(
            device, std::span<const u8>(reinterpret_cast<const u8*>(gpu.data()), gpu.size() * sizeof(gpu[0])));
        if (!rows_buf) return std::unexpected(rows_buf.error());
        const Vec3 foot = rows.back().position;
        const f32 v0 = std::max(finite_max(w.lip_speed_mps, 0.0f, 1.5f), 0.05f);
        pbr_detail::WaterfallDrawGpu d{
            .draw_params = {static_cast<f32>(rows.size()), static_cast<f32>(pbr_detail::kWaterfallColumns), 0.0f,
                            std::max(finite_max(w.flow_cycle_s, 0.0f, 1.0f), 0.05f)},
            .look_params = {std::max(finite_max(w.streak_scale_m, 0.0f, 0.5f), 0.02f), unit(w.opacity, 0.9f),
                            unit(w.foam, 0.85f), finite_max(w.foam_depth_m, 0.0f, 0.6f)},
            .water_tint = {unit(w.water_color[0], 0.45f), unit(w.water_color[1], 0.56f), unit(w.water_color[2], 0.52f), v0},
            .pool = {foot.x, foot.y + 0.03f, foot.z, finite_max(w.pool_foam_radius_m, 0.0f, 0.0f)},
            .sheet_params = {std::isfinite(w.bulge_m) ? w.bulge_m : 0.0f, rows.back().drop_m,
                             std::max(finite_max(w.width_m, 0.0f, 3.0f), 0.01f), 0.0f},
        };
        if (!begun) {
            cmd_list.begin_render_pass({
                .color_targets = {hdr_lit},
                .clear_colors = {{.should_clear = false}},
                .width = width,
                .height = height,
                .debug_name = "pbr_waterfall",
            });
            cmd_list.set_pipeline(wf.pso);
            cmd_list.set_texture(0, 3, depth);
            cmd_list.set_texture(0, 4, has_ibl ? ibl.prefilter_cubemap : fallback_cube_tex);
            cmd_list.set_texture(0, 5, has_ibl ? ibl.irradiance_cubemap : fallback_cube_tex);
            cmd_list.set_texture(0, 6, has_csm ? last_csm.shadow_array_tex : fallback_shadow_array_tex);
            cmd_list.set_sampler(0, 7, linear_clamp_sampler);
            cmd_list.set_sampler(0, 8, point_clamp_sampler);
            cmd_list.set_sampler(0, 9, shadow_cmp_sampler);
            begun = true;
        }
        cmd_list.set_uniform_buffer(0, 0, cb->buffer, cb->offset_bytes, cb->size_bytes);
        cmd_list.set_storage_buffer(0, 2, rows_buf->buffer, rows_buf->offset_bytes, rows_buf->size_bytes);
        // Pool disc first (it lies under the sheet's foot), then the sheet.
        for (u32 mode = (d.pool[3] > 0.0f ? 1u : 0u) + 1u; mode-- > 0u;) {
            d.draw_params[2] = static_cast<f32>(mode);
            auto dcb = ubo_arena.upload(device, pbr_detail::as_bytes(d));
            if (!dcb) {
                cmd_list.end_render_pass();
                return std::unexpected(dcb.error());
            }
            cmd_list.set_uniform_buffer(0, 1, dcb->buffer, dcb->offset_bytes, dcb->size_bytes);
            const u32 quads = mode == 1u ? 1u : static_cast<u32>(rows.size() - 1u) * pbr_detail::kWaterfallColumns;
            cmd_list.draw({.vertex_count = quads * 6u});
            ++wf.last_draw_count;
        }
    }
    if (begun) cmd_list.end_render_pass();
    return {};
}

} // namespace yr::render
