// ECR-G05/G06 runtime ocean: converts the first visible WaterSurface into PbrWaterData each frame.
#include "runtime_internal.hpp"

#include "yunreal/core/log.hpp"

#include <algorithm>
#include <cmath>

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
    };
}

} // namespace detail

void EngineRuntime::Impl::update_water_rt_scene() {
#ifdef YR_RUNTIME_HAS_PHASE3
    if (!device) {
        return;
    }
    const ecs::WaterSurface* surface = nullptr;
    world.raw().each([&](const ecs::WaterSurface& w) {
        if (surface == nullptr && w.visible) {
            surface = &w;
        }
    });
    const bool wants = surface != nullptr && surface->reflection_mode == "rt";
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
        log_warn("WaterSurface rt reflection: RT scene setup failed, using ssr: " + r.error().message);
        rt_gi_water_failed = true;
        return;
    }
    rt_gi_initialized = true;
    rt_gi_water_only = true;
#endif
}

void EngineRuntime::Impl::update_water_render() {
    const ecs::WaterSurface* surface = nullptr;
    // ponytail: one global ocean (the first visible); lakes/pools need per-body instances later.
    world.raw().each([&](const ecs::WaterSurface& w) {
        if (surface == nullptr && w.visible) {
            surface = &w;
        }
    });
    if (surface == nullptr || !device) {
        pbr_pipeline.set_water(std::nullopt);
        return;
    }
    if (surface->wave_mode != "gerstner" && surface->wave_mode != "fft" && !warned_water_mode) {
        log_warn("WaterSurface.wave_mode '" + surface->wave_mode + "' is unknown; using gerstner.");
        warned_water_mode = true;
    }
    // Deterministic 60 Hz clock (like the transparent pass), wrapped so f32 phases stay precise.
    const auto time = static_cast<f32>(
        std::fmod(static_cast<f64>(frame_index) / 60.0, static_cast<f64>(render::water::kRepeatSeconds)));
    render::PbrWaterData data = detail::water_render_data(*surface, time);
    const auto texture = [&](const std::string& key) {
        return key.empty() ? rhi::TextureHandle{}
                           : get_or_upload_texture(detail::resolve_scene_asset_path(active_scene_dir, key), false);
    };
    data.foam_tex = texture(surface->foam_texture);
    data.detail_normal_tex = texture(surface->detail_normal_texture);
    if (!surface->shore_foam_mask.empty()) {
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
            data.shore_foam_mask_tex = water_foam_mask_texture(surface->shore_foam_mask);
            data.shore_foam_mask_rect = {tr->position[0], tr->position[2],
                                         static_cast<f32>(terrain->heightmap_width - 1u) * terrain->sample_spacing_m,
                                         static_cast<f32>(terrain->heightmap_height - 1u) * terrain->sample_spacing_m};
        } else if (!warned_water_foam_mask) {
            log_warn("WaterSurface.shore_foam_mask needs a Terrain with sample_spacing_m > 0 (its splat UV); "
                     "the mask is ignored.");
            warned_water_foam_mask = true;
        }
    }
    if (surface->shore_foam_mask.empty()) destroy_water_foam_mask();
    pbr_pipeline.set_water(data);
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
