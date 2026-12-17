// Stage 2.5 runtime grass: hands the GrassField of the rendered Terrain entity to the PBR pipeline
// every frame with this frame's wind and interactors (update_wind_frame). Nothing is built on the
// CPU: placement, culling and the interaction render target live on the GPU.
#include "runtime_internal.hpp"

#include "yunreal/render/grass.hpp"

namespace yr::runtime {

void EngineRuntime::Impl::update_grass_render() {
    grass_state.rendered = false;
    const ecs::Terrain* terrain = nullptr;
    const ecs::GrassField* field = nullptr;
    // The rendered terrain is the first one (update_terrain_render); its entity carries the field.
    world.raw().each([&](flecs::entity e, const ecs::Terrain& c) {
        if (terrain == nullptr) {
            terrain = &c;
            field = e.try_get<ecs::GrassField>();
        }
    });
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
                           .delta_time_s = foliage_wind.dt};
    grass_state.prev_wind = wind;
    grass_state.has_prev = true;
    pbr_pipeline.set_grass(std::move(d));
    grass_state.rendered = true;
}

ai_bridge::GrassFrameReport EngineRuntime::Impl::grass_frame_report() {
    if (!device || !grass_state.rendered) return {};
    const render::GrassStats s = pbr_pipeline.last_grass_stats(*device);
    if (!s.valid) return {};
    return {.valid = true, .near_blades = s.near_blades, .far_blades = s.far_blades, .dropped = s.dropped,
            .grid_cells = s.grid_cells};
}

} // namespace yr::runtime
