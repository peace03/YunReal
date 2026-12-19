#include "runtime_internal.hpp"
#include "yunreal/core/log.hpp"

#include <algorithm>
#include <cmath>

namespace yr::runtime {

#ifdef YR_RUNTIME_HAS_PHASE3
render::PbrExternalLighting EngineRuntime::Impl::prepare_rt_lighting(const ecs::PostProcessVolume& vol,
                                                                     const render::IblResources& env,
                                                                     bool has_rt_draws) {
    const bool wanted = vol.probe_gi_enabled || vol.many_lights_enabled;
    if (!wanted) {
        if (rt_lighting.initialized()) rt_lighting.destroy(*device); // waits; only when switched off
        return {};
    }
    if (rt_lighting_failed || !rt_gi_initialized || !has_rt_draws) {
        return {};
    }
    if (!rt_lighting.initialized()) {
        if (auto r = rt_lighting.initialize(*device, true); !r) {
            log_warn("PostProcessVolume probe GI / many lights disabled: " + r.error().message);
            rt_lighting_failed = true;
            return {};
        }
    }
    rt_lighting.set_environment(env);
    if (rendered_terrain && rendered_terrain->heights.is_valid()) {
        const render::PbrTerrainData& t = *rendered_terrain;
        rt_lighting.set_terrain(render::RtLightingTerrain{
            .heights = t.heights,
            .splatmap0 = t.splatmaps[0],
            .layer_albedo = t.layer_albedo_height,
            .macro_albedo = t.vt_physical.is_valid() ? rhi::TextureHandle{} : t.macro_albedo,
            .origin = t.origin,
            .width = t.width,
            .depth = t.depth,
            .spacing_m = t.sample_spacing_m,
            .layer_count = t.layer_count,
        });
    } else {
        rt_lighting.set_terrain(std::nullopt);
    }
    const render::ProbeGiSettings probe{
        .enabled = vol.probe_gi_enabled,
        .method = vol.probe_gi_method == 1u ? render::ProbeGiMethod::HashCache : render::ProbeGiMethod::Probes,
        .spacing_m = std::isfinite(vol.probe_gi_spacing_m) ? std::clamp(vol.probe_gi_spacing_m, 0.25f, 64.0f) : 2.0f,
        .rays_per_probe = std::clamp(vol.probe_gi_rays, 32u, 128u),
        .intensity = std::isfinite(vol.probe_gi_intensity) ? (std::max)(vol.probe_gi_intensity, 0.0f) : 1.0f,
        .ground_bounce = vol.probe_gi_ground_bounce,
        .tint = vol.probe_gi_tint,
        .ibl_mix = vol.probe_gi_ibl_mix,
    };
    const render::ManyLightsSettings lights{
        .enabled = vol.many_lights_enabled,
        .candidates = std::clamp(vol.many_lights_candidates, 1u, 32u),
        .spatial_samples = vol.many_lights_reuse ? 3u : 0u,
        .temporal_reuse = vol.many_lights_reuse,
    };
    auto out = rt_lighting.prepare(*device, config.width, config.height, probe, lights);
    if (!out) {
        log_warn("PostProcessVolume probe GI / many lights disabled: " + out.error().message);
        rt_lighting_failed = true;
        return {};
    }
    return *out;
}
#endif

} // namespace yr::runtime
