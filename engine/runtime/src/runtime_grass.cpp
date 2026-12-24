// Stage 2.5 runtime grass: hands the GrassField of the rendered Terrain entity to the PBR pipeline
// every frame with this frame's wind and interactors (update_wind_frame). Nothing is built on the
// CPU: placement, culling and the interaction render target live on the GPU.
#include "runtime_internal.hpp"

#include <optional>

#include "yunreal/render/grass.hpp"

namespace yr::runtime {

// The rendered terrain is the first one (update_terrain_render); its entity carries the field.
flecs::entity EngineRuntime::Impl::rendered_terrain_entity() {
    flecs::entity out;
    world.raw().each([&](flecs::entity e, const ecs::Terrain&) {
        if (!out.is_valid()) out = e;
    });
    return out;
}

void EngineRuntime::Impl::update_grass_render() {
    grass_state.rendered = false;
    const flecs::entity owner = rendered_terrain_entity();
    const ecs::Terrain* terrain = owner.is_valid() ? owner.try_get<ecs::Terrain>() : nullptr;
    const ecs::GrassField* field = owner.is_valid() ? owner.try_get<ecs::GrassField>() : nullptr;
    if (field == nullptr || !device || !pbr_initialized || !field->visible || !terrain->visible) {
        if (grass_state.has_prev) pbr_pipeline.set_grass(std::nullopt);
        grass_state = {};
        return;
    }
    const render::FoliageWindState& wind = foliage_wind.wind;
    render::PbrGrassData d{.field = *field,
                           .wind = wind,
                           .prev_wind = grass_state.has_prev ? grass_state.prev_wind : wind,
                           .interactors = foliage_wind.interactors,
                           .to_sun = grass_state.to_sun,
                           .delta_time_s = foliage_wind.dt};
    grass_state.prev_wind = wind;
    grass_state.has_prev = true;
    pbr_pipeline.set_grass(std::move(d));
    grass_state.rendered = true;
}

// 2.5-B2: the first enabled SurfaceWetness (rain ripples run on the simulated clock); none = off.
void EngineRuntime::Impl::update_wetness_render() {
    if (!pbr_initialized) return;
    render::PbrSurfaceWetness w{};
    std::optional<ecs::SurfaceWetness> src;
    world.raw().each([&](const ecs::SurfaceWetness& c) {
        if (!src && c.enabled) src = c;
    });
    // Item 181: rain wets the ground (on a copy; a scene without SurfaceWetness gets the defaults).
    if (frame_weather && (frame_weather->wetness > 0.0f || frame_weather->rain > 0.0f)) {
        ecs::SurfaceWetness base = src.value_or(ecs::SurfaceWetness{.wetness = 0.0f, .puddle_coverage = 0.0f});
        ecs::apply_weather(base, *frame_weather);
        src = base;
    }
    if (src) {
        const ecs::SurfaceWetness& c = *src;
        w = {.enabled = true, .wetness = c.wetness, .puddle_coverage = c.puddle_coverage,
             .puddle_scale_m = c.puddle_scale_m, .hollow_radius_m = c.hollow_radius_m,
             .hollow_depth_m = c.hollow_depth_m, .puddle_roughness = c.puddle_roughness,
             .puddle_min_normal_y = c.puddle_min_normal_y, .rain_intensity = c.rain_intensity,
             .ripple_size_m = c.ripple_size_m, .ripple_strength = c.ripple_strength,
             .time_seconds = sim_time_seconds};
    }
    pbr_pipeline.set_surface_wetness(w);
}

ai_bridge::GrassFrameReport EngineRuntime::Impl::grass_frame_report() {
    if (!device || !grass_state.rendered) return {};
    const render::GrassStats s = pbr_pipeline.last_grass_stats(*device);
    if (!s.valid) return {};
    return {.valid = true, .near_blades = s.near_blades, .far_blades = s.far_blades, .dropped = s.dropped,
            .grid_cells = s.grid_cells};
}

} // namespace yr::runtime
