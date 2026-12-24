#include "rt_lighting_internal.hpp"

#include "yunreal/core/log.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <numbers>
#include <span>

namespace yr::render {

namespace {

constexpr f32 kLumensToRadiance = 1.0f / (4.0f * std::numbers::pi_v<f32> * 25.0f); // as pbr_passes.cpp
constexpr f32 kLuxToRadiance = 1.0f / 30000.0f;

struct Binder {
    RtLightingPipeline::Impl& s;
    rhi::IRhiCommandList& cmd;
    const RdgExecutionContext& ctx;
    const PbrRayScene& scene;
    rhi::BufferHandle lights{};
    u64 lights_offset = 0;
    u64 lights_size = 0;

    void defaults(const RtBufferSlice& ubo) {
        cmd.set_uniform_buffer(0, 0, ubo.buffer, ubo.offset_bytes, ubo.size_bytes);
        cmd.set_texture(0, 1, ctx.texture("depth"));
        cmd.set_texture(0, 2, ctx.texture("gbuffer_normal"));
        cmd.set_texture(0, 3, ctx.texture("gbuffer_roughness_metallic"));
        cmd.set_texture(0, 4, ctx.texture("gbuffer_albedo"));
        const rhi::TextureHandle vel = ctx.texture("gbuffer_velocity");
        cmd.set_texture(0, 5, vel.is_valid() ? vel : s.fb_tex);
        cmd.set_sampler(0, 6, s.point_sampler);
        cmd.set_sampler(0, 7, s.linear_sampler);
        if (s.software) {
            const bool any = s.soft.instance_count > 0u;
            cmd.set_storage_buffer(0, 8, any ? s.soft.nodes : s.fb_buffer);
            cmd.set_storage_buffer(0, 9, any ? s.soft.materials : s.fb_buffer);
            cmd.set_storage_buffer(0, 28, any ? s.soft.triangles : s.fb_buffer);
            cmd.set_storage_buffer(0, 29, any ? s.soft.top_nodes : s.fb_buffer);
            cmd.set_storage_buffer(0, 30, any ? s.soft.instances : s.fb_buffer);
        } else {
            cmd.set_accel_struct(0, 8, scene.tlas);
            cmd.set_storage_buffer(0, 9, scene.instances, scene.instances_offset_bytes, scene.instances_size_bytes);
        }
        const bool env = s.environment.prefilter_cubemap.is_valid();
        cmd.set_texture(0, 10, env ? s.environment.prefilter_cubemap : s.fb_cube);
        cmd.set_texture(0, 11, s.environment.irradiance_cubemap.is_valid() ? s.environment.irradiance_cubemap : s.fb_cube);
        const RtLightingTerrain* t = s.terrain ? &*s.terrain : nullptr;
        cmd.set_texture(0, 12, t && t->heights.is_valid() ? t->heights : s.fb_r32);
        cmd.set_texture(0, 13, t && t->splatmap0.is_valid() ? t->splatmap0 : s.fb_tex);
        cmd.set_texture(0, 14, t && t->layer_albedo.is_valid() ? t->layer_albedo : s.fb_array);
        cmd.set_texture(0, 15, t && t->macro_albedo.is_valid() ? t->macro_albedo : s.fb_tex);
        cmd.set_texture(0, 16, s.irr_atlas.is_valid() ? s.irr_atlas : s.fb_tex);
        cmd.set_texture(0, 17, s.dist_atlas.is_valid() ? s.dist_atlas : s.fb_tex);
        if (s.probe_state.is_valid()) {
            cmd.set_storage_buffer(0, 18, s.probe_state);
        } else {
            cmd.set_storage_buffer(0, 18, s.fb_buffer);
        }
        if (lights.is_valid()) {
            cmd.set_storage_buffer(0, 19, lights, lights_offset, lights_size);
        } else {
            cmd.set_storage_buffer(0, 19, s.fb_buffer);
        }
        cmd.set_storage_buffer(0, 20, s.tile_lights.is_valid() ? s.tile_lights : s.fb_buffer);
        cmd.set_texture(0, 21, s.fb_tex);
        cmd.set_texture(0, 22, s.fb_tex);
        cmd.set_storage_buffer(0, 23, s.fb_buffer);
        cmd.set_storage_texture(0, 24, s.fb_uav, 0, 0);
        cmd.set_storage_texture(0, 25, s.fb_uav, 0, 0);
        cmd.set_storage_buffer(0, 26, s.fb_buffer);
        cmd.set_storage_buffer(0, 27, s.fb_buffer);
    }
};

Result<RtBufferSlice> upload_constants(RtLightingPipeline::Impl& s, rhi::IRhiDevice& device, const rtl::ConstantsGpu& c) {
    return s.ubo_arena.upload(device, std::span<const u8>(reinterpret_cast<const u8*>(&c), sizeof(c)));
}

} // namespace

Result<void> RtLightingPipeline::register_with_rdg(RenderGraph& graph, const PbrCameraData& camera,
                                                   const PbrLightData& lights,
                                                   std::function<PbrRayScene()> scene) {
    auto& s = *impl_;
    if (!s.initialized) return make_error(ErrorCode::InvalidArgument, "RtLightingPipeline is not initialized.");
    if (!s.probe_settings.enabled && !s.light_settings.enabled) return {};
    for (const char* name : {"rt_lighting_token", "rt_accel_token"}) {
        auto r = graph.add_resource({.name = name, .format = "R16_FLOAT", .fixed_width = 1u, .fixed_height = 1u, .uav = true});
        if (!r && r.error().code != ErrorCode::AlreadyExists) return r;
    }
    struct State {
        PbrCameraData camera;
        PbrLightData lights;
        std::function<PbrRayScene()> scene;
    };
    auto state = std::make_shared<State>(State{camera, lights, std::move(scene)});
    const RdgPassDesc pass{.name = "rt_lighting",
                           .type = RdgPassType::Compute,
                           .reads = {"depth", "gbuffer_normal", "gbuffer_roughness_metallic", "gbuffer_albedo",
                                     "gbuffer_velocity", "rt_accel_token"},
                           .writes = {"rt_lighting_token"}};
    auto cb = [this, state](rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx) -> Result<void> {
        if (!ctx.device) return make_error(ErrorCode::InvalidArgument, "RDG execution context has null device.");
        PbrCameraData cam = state->camera;
        if (ctx.width > 0u && ctx.height > 0u) {
            cam.width = ctx.width;
            cam.height = ctx.height;
        }
        const PbrRayScene sc = state->scene ? state->scene() : PbrRayScene{};
        return rtl_record(*impl_, *ctx.device, cmd, cam, state->lights, sc, ctx);
    };
    auto added = graph.add_pass_before("deferred_lighting", pass, cb);
    if (!added && added.error().code == ErrorCode::NotFound) added = graph.add_pass(pass, cb);
    return added;
}

Result<void> rtl_record(RtLightingPipeline::Impl& s, rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd,
                        const PbrCameraData& camera, const PbrLightData& lights, const PbrRayScene& scene,
                        const RdgExecutionContext& ctx) {
    if (!s.software && (!scene.tlas.is_valid() || !scene.instances.is_valid())) {
        return {}; // no RT scene this frame: deferred reads last frame's results
    }
    const u32 w = (std::max)(camera.width, 1u);
    const u32 h = (std::max)(camera.height, 1u);
    if (w != s.width || h != s.height) {
        return make_error(ErrorCode::InvalidArgument, "RtLightingPipeline::prepare size differs from the frame.");
    }
    const ProbeGiSettings& pg = s.probe_settings;
    const ManyLightsSettings& ml = s.light_settings;
    ++s.frame;

    rtl::ConstantsGpu c{};
    c.inv_view_proj = camera.inv_view_proj;
    c.view_proj = camera.view_proj;
    c.prev_view_proj = camera.prev_view_proj;
    c.camera_pos = {camera.position[0], camera.position[1], camera.position[2], camera.near_plane};
    const auto prev = s.has_prev_camera ? s.prev_camera : camera.position;
    c.prev_camera_pos = {prev[0], prev[1], prev[2], 0.0f};
    {
        f32 d[3] = {-lights.sun_direction[0], -lights.sun_direction[1], -lights.sun_direction[2]};
        const f32 len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (!(len > 1e-5f) || !std::isfinite(len)) {
            d[0] = 0.0f;
            d[1] = 1.0f;
            d[2] = 0.0f;
        } else {
            for (f32& v : d) v /= len;
        }
        c.sun_dir = {d[0], d[1], d[2], 0.05f};
        const f32 sun = (std::max)(0.0f, lights.sun.intensity_lux) * kLuxToRadiance;
        c.sun_radiance = {lights.sun.color[0] * sun, lights.sun.color[1] * sun, lights.sun.color[2] * sun,
                          lights.sun.cast_shadows ? 1.0f : 0.0f};
    }
    const bool env = s.environment.prefilter_cubemap.is_valid();
    c.sky = {std::isfinite(camera.ibl_intensity) ? (std::max)(camera.ibl_intensity, 0.0f) : 1.0f, env ? 1.0f : 0.0f, 2.0f,
             256.0f};
    const RtLightingTerrain* t = s.terrain && s.terrain->heights.is_valid() && s.terrain->width > 1 && s.terrain->depth > 1
                                     ? &*s.terrain
                                     : nullptr;
    c.size = {w, h, s.frame, (!s.software || s.soft.instance_count > 0u ? 1u : 0u) | (t ? 2u : 0u)};
    // Probe windows.
    const u32 rays = std::clamp((pg.rays_per_probe + 31u) / 32u * 32u, 32u, rtl::kMaxRays);
    const u32 period = std::clamp(pg.update_period, 1u, 8u);
    f32 spacing = std::isfinite(pg.spacing_m) ? std::clamp(pg.spacing_m, 0.25f, 64.0f) : 2.0f;
    for (u32 k = 0; k < rtl::kCascades; ++k) {
        const auto base = rtl::cascade_base(camera.position, spacing);
        c.cascade_origin[k] = {0.0f, 0.0f, 0.0f, spacing};
        c.cascade_base[k] = {base[0], base[1], base[2], pg.enabled ? 1 : 0};
        spacing *= 4.0f;
    }
    c.probe_grid = {rtl::kGrid[0], rtl::kGrid[1], rtl::kGrid[2], rtl::kProbesPerCascade};
    c.probe_params = {static_cast<f32>(rays), std::clamp(pg.hysteresis, 0.0f, 0.995f),
                      (std::max)(pg.max_ray_distance_m, 1.0f), (std::max)(pg.intensity, 0.0f)};
    c.probe_sched = {period, s.frame % period, rtl::kAtlasCols, rtl::kProbeCount};
    if (t) {
        u32 mat = 0u;
        if (t->splatmap0.is_valid()) mat |= 1u;
        if (t->layer_albedo.is_valid()) mat |= 2u;
        if (t->macro_albedo.is_valid()) mat |= 4u;
        c.terrain_origin = {t->origin[0], t->origin[1], t->origin[2], (std::max)(t->spacing_m, 1e-3f)};
        c.terrain_size = {static_cast<f32>(t->width), static_cast<f32>(t->depth), static_cast<f32>((std::max)(t->layer_count, 1u)),
                          static_cast<f32>(mat)};
        c.terrain_albedo = {t->albedo[0], t->albedo[1], t->albedo[2], 0.0f};
    }
    // Lights.
    const usize light_count = (std::min)({lights.point_lights.size(), lights.point_light_positions.size(),
                                          static_cast<usize>(rtl::kMaxLights)});
    std::vector<rtl::LightGpu> gpu_lights((std::max)(light_count, usize{1}));
    for (usize i = 0; i < light_count; ++i) {
        const auto& pl = lights.point_lights[i];
        const auto& p = lights.point_light_positions[i];
        const f32 k = (std::max)(0.0f, pl.intensity_lumens) * kLumensToRadiance;
        gpu_lights[i] = {.position_range = {p[0], p[1], p[2], (std::max)(pl.radius, 0.05f)},
                         .radiance = {pl.color[0] * k, pl.color[1] * k, pl.color[2] * k, (std::max)(pl.source_radius, 0.0f)}};
    }
    auto light_slice = s.ssbo_arena.upload(device, std::span<const u8>(reinterpret_cast<const u8*>(gpu_lights.data()),
                                                                     gpu_lights.size() * sizeof(rtl::LightGpu)));
    if (!light_slice) return std::unexpected(light_slice.error());
    const u32 tiles_x = (w + rtl::kTileSize - 1) / rtl::kTileSize;
    const u32 tiles_y = (h + rtl::kTileSize - 1) / rtl::kTileSize;
    u32 lflags = 0u;
    if (ml.temporal_reuse) lflags |= 1u;
    if (ml.shadows) lflags |= 2u;
    if (s.light_history_valid) lflags |= 4u;
    c.light_params = {static_cast<u32>(light_count), std::clamp(ml.candidates, 1u, 32u), (std::min)(ml.spatial_samples, 8u), lflags};
    c.tiles = {tiles_x, tiles_y, rtl::kMaxTileLights, 1u};
    c.lowres = {s.lo_width, s.lo_height, rtl::kLowResScale, rtl::kHcCapacity};
    const bool hash_on = pg.enabled && pg.method == ProbeGiMethod::HashCache && s.hc_keys.is_valid();
    const bool probe_on = hash_on || (pg.enabled && s.irr_atlas.is_valid());
    const bool lights_on = ml.enabled && s.res_init.is_valid();
    const auto finite_or = [](f32 v, f32 lo, f32 hi, f32 fallback) { return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback; };
    c.misc = {0.0f, finite_or(pg.ibl_mix, 0.0f, 1.0f, 0.0f), static_cast<f32>((probe_on ? 1u : 0u) | (lights_on ? 2u : 0u)),
              finite_or(pg.ground_bounce, 0.0f, 4.0f, 1.0f)};
    c.probe_tint = {finite_or(pg.tint[0], 0.0f, 4.0f, 1.0f), finite_or(pg.tint[1], 0.0f, 4.0f, 1.0f),
                    finite_or(pg.tint[2], 0.0f, 4.0f, 1.0f), 0.0f};

    auto ubo = upload_constants(s, device, c);
    if (!ubo) return std::unexpected(ubo.error());
    Binder b{.s = s, .cmd = cmd, .ctx = ctx, .scene = scene, .lights = light_slice->buffer,
             .lights_offset = light_slice->offset_bytes, .lights_size = light_slice->size_bytes};
    auto use = [&](rtl::Pso pso, const RtBufferSlice& u) {
        cmd.set_compute_pipeline(s.psos[pso]);
        b.defaults(u);
    };
    const u32 gx = (w + 7u) / 8u;
    const u32 gy = (h + 7u) / 8u;
    const u32 lx = (s.lo_width + 7u) / 8u;
    const u32 ly = (s.lo_height + 7u) / 8u;

    s.stats = {};
    if (hash_on) {
        s.stats.probe_gi_active = true;
        s.stats.probe_rays = ((w + 3u) / 4u) * ((h + 3u) / 4u);
        use(rtl::kHcTrace, *ubo);
        cmd.set_storage_buffer(0, 26, s.hc_keys);
        cmd.set_storage_buffer(0, 27, s.hc_data);
        cmd.dispatch((w + 31u) / 32u, (h + 31u) / 32u, 1u, "rtl_hc_trace");
        use(rtl::kHcResolve, *ubo);
        cmd.set_storage_buffer(0, 26, s.hc_keys);
        cmd.set_storage_buffer(0, 27, s.hc_data);
        cmd.dispatch(rtl::kHcCapacity / 64u, 1u, 1u, "rtl_hc_resolve");
        use(rtl::kHcSample, *ubo);
        cmd.set_storage_buffer(0, 26, s.hc_keys);
        cmd.set_storage_buffer(0, 27, s.hc_data);
        cmd.set_storage_texture(0, 24, s.probe_lo, 0, 0);
        cmd.dispatch(lx, ly, 1u, "rtl_hc_sample");
    } else if (probe_on) {
        s.stats.probe_gi_active = true;
        s.stats.probes = rtl::kProbeCount;
        s.stats.probe_rays = rtl::kProbeCount / period * rays;
        use(rtl::kDdgiTrace, *ubo);
        cmd.set_storage_texture(0, 24, s.rays, 0, 0);
        cmd.dispatch(rays / 32u, rtl::kProbeCount, 1u, "rtl_ddgi_trace");

        use(rtl::kDdgiUpdateDist, *ubo);
        cmd.set_texture(0, 17, s.fb_tex);
        cmd.set_texture(0, 21, s.rays);
        cmd.set_storage_texture(0, 25, s.dist_atlas, 0, 0);
        cmd.dispatch(rtl::kProbeCount, 1u, 1u, "rtl_ddgi_update_dist");

        use(rtl::kDdgiUpdateIrr, *ubo);
        cmd.set_texture(0, 16, s.fb_tex);
        cmd.set_storage_buffer(0, 18, s.fb_buffer);
        cmd.set_texture(0, 21, s.rays);
        cmd.set_storage_texture(0, 24, s.irr_atlas, 0, 0);
        cmd.set_storage_buffer(0, 26, s.probe_state);
        cmd.dispatch(rtl::kProbeCount, 1u, 1u, "rtl_ddgi_update_irr");

        use(rtl::kDdgiSample, *ubo);
        cmd.set_storage_texture(0, 24, s.probe_lo, 0, 0);
        cmd.dispatch(lx, ly, 1u, "rtl_ddgi_sample");
    }

    rhi::TextureHandle light_lo{};
    if (lights_on) {
        s.stats.many_lights_active = true;
        s.stats.lights = static_cast<u32>(light_count);
        const u32 cur = s.cur;
        const u32 prv = cur ^ 1u;
        use(rtl::kRestirCull, *ubo);
        cmd.set_storage_buffer(0, 20, s.fb_buffer);
        cmd.set_storage_buffer(0, 27, s.tile_lights);
        cmd.dispatch(tiles_x, tiles_y, 1u, "rtl_restir_cull");

        use(rtl::kRestirInitial, *ubo);
        cmd.set_texture(0, 21, s.geom[prv]);
        cmd.set_storage_buffer(0, 23, s.res_final[prv]);
        cmd.set_storage_texture(0, 24, s.geom[cur], 0, 0);
        cmd.set_storage_buffer(0, 26, s.res_init);
        cmd.dispatch(lx, ly, 1u, "rtl_restir_initial");

        use(rtl::kRestirSpatial, *ubo);
        cmd.set_storage_buffer(0, 23, s.res_init);
        cmd.set_storage_buffer(0, 26, s.res_final[cur]);
        cmd.dispatch(lx, ly, 1u, "rtl_restir_spatial");

        use(rtl::kRestirShade, *ubo);
        cmd.set_storage_buffer(0, 23, s.res_final[cur]);
        cmd.set_storage_texture(0, 24, s.noisy, 0, 0);
        cmd.dispatch(lx, ly, 1u, "rtl_restir_shade");

        use(rtl::kRestirTemporal, *ubo);
        cmd.set_texture(0, 21, s.noisy);
        cmd.set_texture(0, 22, s.hist[prv]);
        cmd.set_storage_texture(0, 24, s.hist[cur], 0, 0);
        cmd.dispatch(lx, ly, 1u, "rtl_restir_temporal");

        // A-trous on the low-res radiance; 0 iterations = temporal accumulation only.
        const u32 iters = (std::min)(ml.atrous_iterations, 4u);
        light_lo = s.hist[cur];
        for (u32 i = 0; i < iters; ++i) {
            rtl::ConstantsGpu ci = c;
            ci.tiles[3] = 1u << i;
            auto ui = upload_constants(s, device, ci);
            if (!ui) return std::unexpected(ui.error());
            use(rtl::kRestirAtrous, *ui);
            cmd.set_texture(0, 21, light_lo);
            cmd.set_texture(0, 22, s.geom[cur]);
            cmd.set_storage_texture(0, 24, s.scratch[i & 1u], 0, 0);
            cmd.dispatch(lx, ly, 1u, "rtl_restir_atrous");
            light_lo = s.scratch[i & 1u];
        }
        s.light_history_valid = true;
        s.cur = prv;
    }
    if (probe_on || lights_on) {
        use(rtl::kUpsample, *ubo);
        if (probe_on) {
            cmd.set_texture(0, 21, s.probe_lo);
            cmd.set_storage_texture(0, 24, s.probe_out, 0, 0);
        }
        if (lights_on) {
            cmd.set_texture(0, 22, light_lo);
            cmd.set_storage_texture(0, 25, s.light_out, 0, 0);
        }
        cmd.dispatch(gx, gy, 1u, "rtl_upsample");
    }
    s.prev_camera = camera.position;
    s.has_prev_camera = true;
    return {};
}

} // namespace yr::render
