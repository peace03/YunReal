// ECR-G05/G06 runtime water: converts every visible WaterSurface (up to render::kMaxWaterBodies)
// into PbrWaterData each frame.
#include "runtime_internal.hpp"

#include "yunreal/core/log.hpp"
#include "yunreal/ecs/transform_math.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace yr::runtime {

namespace detail {

render::PbrWaterData water_render_data(const ecs::WaterSurface& s, f32 time_seconds) {
    const auto reflection = [&] {
        if (s.reflection_mode == "ibl") return render::WaterReflectionMode::Ibl;
        if (s.reflection_mode == "planar") return render::WaterReflectionMode::Planar;
        if (s.reflection_mode == "rt") return render::WaterReflectionMode::Rt;
        return render::WaterReflectionMode::Ssr; // "ssr" and unknown values
    }();
    return render::PbrWaterData{
        .sea_level_y = s.sea_level_y,
        .time_seconds = time_seconds,
        .wave_mode = s.wave_mode == "fft" ? render::WaterWaveMode::Fft : render::WaterWaveMode::Gerstner,
        .wave_height_m = s.wave_height_m,
        .wave_length_m = s.wave_length_m,
        .wind_speed_mps = s.wind_speed_mps,
        .wind_dir_deg = s.wind_dir_deg,
        .wind_spread = s.wind_spread,
        .choppiness = s.choppiness,
        .wave_speed_scale = s.wave_speed_scale,
        .wave_seed = s.wave_seed,
        .absorption_rgb = s.absorption_rgb,
        .scatter_color = s.scatter_color,
        .scatter_strength = s.scatter_strength,
        .max_depth_m = s.max_depth_m,
        .edge_fade_m = s.edge_fade_m,
        .shore_foam_depth_m = s.shore_foam_depth_m,
        .shore_foam_intensity = s.shore_foam_intensity,
        .crest_foam_threshold = s.crest_foam_threshold,
        .crest_foam_intensity = s.crest_foam_intensity,
        .clipmap_levels = std::clamp(s.clipmap_levels, 1u, 12u),
        .clipmap_cell_m = s.clipmap_cell_m,
        .reflection_mode = reflection,
        .reflection_strength = s.reflection_strength,
        .caustics_intensity = s.caustics_intensity,
        .caustics_scale_m = s.caustics_scale_m,
        .caustics_max_depth_m = s.caustics_max_depth_m,
        .wet_band_m = s.wet_band_m,
        .wet_runup_m = s.wet_runup_m,
        .wet_darken = s.wet_darken,
        .wet_roughness_drop = s.wet_roughness_drop,
        .bounds_xz = s.bounds_xz,
        .edge_softness_m = s.edge_softness_m,
        .wave_spectrum = s.wave_spectrum == "jonswap"    ? render::WaterSpectrum::Jonswap
                         : s.wave_spectrum == "phillips" ? render::WaterSpectrum::Phillips
                                                         : render::WaterSpectrum::Manual,
        .fetch_km = s.fetch_km,
        .detiling = s.detiling,
        .shallow_depth_m = s.shallow_depth_m,
        .ssr_max_distance_m = s.ssr_max_distance_m,
        .foam_decay_s = s.foam_decay_s,
        .whitecaps_from_wind = s.whitecaps_from_wind,
    };
}

} // namespace detail

void EngineRuntime::Impl::update_water_rt_scene() {
#ifdef YR_RUNTIME_HAS_PHASE3
    if (!device) {
        return;
    }
    bool wants = false;
    world.raw().each([&](const ecs::WaterSurface& w) { wants = wants || (w.visible && w.reflection_mode == "rt"); });
    wants = wants || rt_lighting_wanted; // 2026 lighting traces the same acceleration structures
    if (rt_gi_water_only && !wants) {
        rt_gi_pipeline.destroy(*device); // waits for the GPU; only on a mode/scene switch
        rt_gi_initialized = false;
        rt_gi_water_only = false;
        return;
    }
    if (!wants || rt_gi_initialized || rt_gi_water_failed || !device->capabilities().ray_query_supported) {
        return; // no ray query: the water warns once and renders "rt" as "ssr"
    }
    if (auto r = rt_gi_pipeline.initialize(*device, {.enable_shadows = false,
                                                     .enable_reflections = false,
                                                     .enable_diffuse_gi = false,
                                                     .reversed_z = true});
        !r) {
        log_warn("RT scene setup failed (water rt reflection uses ssr, probe GI / many lights stay off): " +
                 r.error().message);
        rt_gi_water_failed = true;
        return;
    }
    rt_gi_initialized = true;
    rt_gi_water_only = true;
#endif
}

void EngineRuntime::Impl::update_water_render() {
    // Every visible body: unbounded oceans first (the primary body drives shore wetness/caustics),
    // then bounded lakes/pools, each in entity order.
    std::vector<const ecs::WaterSurface*> surfaces;
    std::vector<std::array<f32, 2>> centers; // world XZ of each entity (disc center)
    world.raw().each([&](flecs::entity e, const ecs::WaterSurface& w) {
        if (!w.visible) return;
        surfaces.push_back(&w);
        const Mat4 m = ecs::world_matrix(e);
        centers.push_back({m[3][0], m[3][2]});
    });
    std::vector<usize> order(surfaces.size());
    for (usize i = 0; i < order.size(); ++i) order[i] = i;
    const auto bounded = [&](usize i) {
        const ecs::WaterSurface* s = surfaces[i];
        return s->radius_m > 0.0f || (s->bounds_xz[2] > s->bounds_xz[0] && s->bounds_xz[3] > s->bounds_xz[1]);
    };
    std::ranges::stable_sort(order, [&](usize a, usize b) { return !bounded(a) && bounded(b); });
    {
        std::vector<const ecs::WaterSurface*> s2;
        std::vector<std::array<f32, 2>> c2;
        for (const usize i : order) {
            s2.push_back(surfaces[i]);
            c2.push_back(centers[i]);
        }
        surfaces = std::move(s2);
        centers = std::move(c2);
    }
    if (surfaces.size() > render::kMaxWaterBodies) {
        if (!warned_water_count) {
            log_warn("More than " + std::to_string(render::kMaxWaterBodies) +
                     " visible WaterSurface entities; the rest are not rendered.");
            warned_water_count = true;
        }
        surfaces.resize(render::kMaxWaterBodies);
        centers.resize(render::kMaxWaterBodies);
    }
    if (surfaces.empty() || !device) {
        pbr_pipeline.set_water(std::nullopt);
        destroy_water_foam_mask();
        return;
    }
    // Deterministic 60 Hz clock (like the transparent pass), wrapped so f32 phases stay precise.
    const auto time = static_cast<f32>(
        std::fmod(static_cast<f64>(frame_index) / 60.0, static_cast<f64>(render::water::kRepeatSeconds)));
    const auto texture = [&](const std::string& key) {
        return key.empty() ? rhi::TextureHandle{}
                           : get_or_upload_texture(detail::resolve_scene_asset_path(active_scene_dir, key), false);
    };
    std::vector<render::PbrWaterData> bodies;
    bodies.reserve(surfaces.size());
    for (usize bi = 0; bi < surfaces.size(); ++bi) {
        const ecs::WaterSurface* surface = surfaces[bi];
        if (surface->wave_mode != "gerstner" && surface->wave_mode != "fft" && !warned_water_mode) {
            log_warn("WaterSurface.wave_mode '" + surface->wave_mode + "' is unknown; using gerstner.");
            warned_water_mode = true;
        }
        if (surface->wave_spectrum != "manual" && surface->wave_spectrum != "jonswap" &&
            surface->wave_spectrum != "phillips" && !warned_water_spectrum) {
            log_warn("WaterSurface.wave_spectrum '" + surface->wave_spectrum + "' is unknown; using manual.");
            warned_water_spectrum = true;
        }
        render::PbrWaterData data = detail::water_render_data(*surface, time);
        if (frame_weather) {
            // Item 181: rougher water under wind / rain without rebuilding the spectrum (the h0 rebuild
            // costs a CPU spike and re-tiles the pattern): amplitude, chop and whitecaps follow.
            const ecs::WaterWeather ww = ecs::weather_water(*surface, *frame_weather);
            data.choppiness = ww.choppiness;
            data.weather_wind_mps = ww.wind_speed_mps;
            data.amplitude_scale = render::water::weather_amplitude_scale(data, ww.wind_speed_mps);
            if (bi == 0) weather_frame_info.water_wind_mps = ww.wind_speed_mps;
        }
        data.foam_tex = texture(surface->foam_texture);
        data.detail_normal_tex = texture(surface->detail_normal_texture);
        if (surface->radius_m > 0.0f) data.disc_xz_radius = {centers[bi][0], centers[bi][1], surface->radius_m};
        bodies.push_back(data);
    }
    const ecs::WaterSurface& primary = *surfaces.front();
    if (!primary.shore_foam_mask.empty()) {
        // Same UV as Terrain.splatmaps / FoliageField.placement_masks: the first Terrain's extent.
        const ecs::Transform* tr = nullptr;
        const ecs::Terrain* terrain = nullptr;
        world.raw().each([&](const ecs::Transform& t, const ecs::Terrain& c) {
            if (terrain == nullptr) {
                tr = &t;
                terrain = &c;
            }
        });
        // Same validity rule as update_terrain_render (a 0 / negative / non-finite spacing is not rendered).
        if (terrain != nullptr && terrain->heightmap_width > 1u && terrain->heightmap_height > 1u &&
            std::isfinite(terrain->sample_spacing_m) && terrain->sample_spacing_m > 0.0f) {
            bodies.front().shore_foam_mask_tex = water_foam_mask_texture(primary.shore_foam_mask);
            bodies.front().shore_foam_mask_rect = {
                tr->position[0], tr->position[2],
                static_cast<f32>(terrain->heightmap_width - 1u) * terrain->sample_spacing_m,
                static_cast<f32>(terrain->heightmap_height - 1u) * terrain->sample_spacing_m};
        } else if (!warned_water_foam_mask) {
            log_warn("WaterSurface.shore_foam_mask needs a Terrain with sample_spacing_m > 0 (its splat UV); "
                     "the mask is ignored.");
            warned_water_foam_mask = true;
        }
    }
    if (primary.shore_foam_mask.empty()) destroy_water_foam_mask();
    // ponytail: one foam mask texture (the primary body's); other bodies' masks are ignored.
    if (!warned_water_extra_mask &&
        std::any_of(surfaces.begin() + 1, surfaces.end(), [](const ecs::WaterSurface* s) {
            return !s->shore_foam_mask.empty();
        })) {
        log_warn("WaterSurface.shore_foam_mask is only used on the primary (first unbounded) body; ignored on the others.");
        warned_water_extra_mask = true;
    }
    pbr_pipeline.set_waters(std::move(bodies));
}

// 2.5-B3: every enabled Waterfall with a usable path, resolved to world space (first
// render::kMaxWaterfalls), on the same deterministic 60 Hz clock as the water.
void EngineRuntime::Impl::update_waterfall_render() {
    if (!pbr_initialized) return;
    std::vector<render::PbrWaterfallData> falls;
    const auto time = static_cast<f32>(
        std::fmod(static_cast<f64>(frame_index) / 60.0, static_cast<f64>(render::water::kRepeatSeconds)));
    world.raw().each([&](flecs::entity e, const ecs::Waterfall& w) {
        if (!w.enabled || w.path.size() < 2u || falls.size() >= render::kMaxWaterfalls) return;
        const Mat4 m = ecs::world_matrix(e);
        render::PbrWaterfallData d{.width_m = w.width_m, .spread = w.spread, .bulge_m = w.bulge_m,
                                   .lip_speed_mps = w.lip_speed_mps, .stretch = w.stretch,
                                   .streak_scale_m = w.streak_scale_m, .flow_cycle_s = w.flow_cycle_s,
                                   .opacity = w.opacity, .foam = w.foam, .foam_depth_m = w.foam_depth_m,
                                   .water_color = w.water_color, .pool_foam_radius_m = w.pool_foam_radius_m,
                                   .time_seconds = time};
        const usize n = std::min<usize>(w.path.size(), 16u);
        for (usize i = 0; i < n; ++i) {
            const auto& p = w.path[i];
            const Vec4 wp = m * Vec4(p[0], p[1], p[2], 1.0f);
            d.path.push_back({wp.x, wp.y, wp.z});
        }
        const Vec3 side = Vec3(m * Vec4(1.0f, 0.0f, 0.0f, 0.0f));
        d.side = {side.x, side.y, side.z};
        falls.push_back(std::move(d));
    });
    pbr_pipeline.set_waterfalls(std::move(falls));
}

rhi::TextureHandle EngineRuntime::Impl::water_foam_mask_texture(const std::string& key) {
    const std::string signature = detail::path_to_utf8(active_scene_dir) + '|' + key + '#' +
                                  detail::file_stamp(water_foam_mask_files, active_scene_dir, {key},
                                                     config.background_file_checks);
    if (signature != water_foam_mask.signature) {
        destroy_water_foam_mask();
        water_foam_mask.signature = signature;
        water_foam_mask.tex = upload_uncached_texture(detail::resolve_terrain_asset(active_scene_dir, key), false);
    }
    return water_foam_mask.tex; // invalid (unmasked foam) while the file is missing or undecodable
}

void EngineRuntime::Impl::destroy_water_foam_mask() {
    if (device && water_foam_mask.tex.is_valid()) {
        device->wait_idle(); // still referenced by frames in flight
        device->destroy_texture(water_foam_mask.tex);
    }
    water_foam_mask = {};
}

} // namespace yr::runtime
