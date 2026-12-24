// Phase H-b MCP grass.set / grass.get: live biome look of the rendered terrain's GrassField.
#include "runtime_internal.hpp"

#include "yunreal/ecs/grass_biome.hpp"

#include <glaze/glaze.hpp>

#include <optional>
#include <string>
#include <vector>

namespace yr::runtime {

namespace grass_mcp {

struct SetParams {
    std::string preset;
    std::string preset_path;
    std::optional<glz::raw_json> params;
    std::optional<bool> visible;
    bool reset = false;
};

struct Biome {
    std::string name;
    std::string description;
};

struct Response {
    bool ok = true;
    bool exists = false;
    std::string entity;
    ecs::GrassField field{};
    std::vector<Biome> presets;
    /// Counters of the last completed GPU frame (0 before one was rendered).
    u32 near_blades = 0;
    u32 far_blades = 0;
    u32 dropped = 0;
};

} // namespace grass_mcp

Result<std::string> EngineRuntime::Impl::grass_get_json() {
    grass_mcp::Response r;
    const flecs::entity e = rendered_terrain_entity();
    if (e.is_valid() && e.has<ecs::GrassField>()) {
        r.exists = true;
        r.entity = e.name().c_str();
        r.field = e.get<ecs::GrassField>();
    }
    for (auto& b : ecs::list_grass_biomes(ecs::grass_biome_dir())) {
        r.presets.push_back({.name = std::move(b.name), .description = std::move(b.description)});
    }
    const ai_bridge::GrassFrameReport s = grass_frame_report();
    r.near_blades = s.near_blades;
    r.far_blades = s.far_blades;
    r.dropped = s.dropped;
    std::string out;
    if (glz::write_json(r, out)) return make_error(ErrorCode::ParseError, "Failed to serialize grass.get.");
    return out;
}

Result<std::string> EngineRuntime::Impl::grass_set_json(std::string_view params) {
    grass_mcp::SetParams p;
    const std::string text(params);
    if (!text.empty()) {
        if (const auto e = glz::read_json(p, text)) {
            return make_error(ErrorCode::ParseError, "grass.set: " + glz::format_error(e, text));
        }
    }
    const flecs::entity e = rendered_terrain_entity();
    if (!e.is_valid()) return make_error(ErrorCode::NotFound, "grass.set: the scene has no Terrain.");
    ecs::GrassField field = e.has<ecs::GrassField>() && !p.reset ? e.get<ecs::GrassField>() : ecs::GrassField{};
    if (!p.preset.empty() || !p.preset_path.empty()) {
        std::filesystem::path path;
        if (!p.preset_path.empty()) {
            path = detail::resolve_scene_asset_path(active_scene_dir, p.preset_path);
            if (path.empty()) return make_error(ErrorCode::NotFound, "grass.set: preset file not found.", p.preset_path);
        } else {
            for (const auto& b : ecs::list_grass_biomes(ecs::grass_biome_dir())) {
                if (b.name == p.preset) path = b.path;
            }
            if (path.empty()) {
                return make_error(ErrorCode::NotFound, "grass.set: unknown preset (grass.get lists them).", p.preset);
            }
        }
        auto biome = ecs::load_grass_biome(path);
        if (!biome) return std::unexpected(biome.error());
        if (auto r = ecs::apply_grass_params(field, biome->params_json); !r) return std::unexpected(r.error());
    }
    if (p.params) {
        if (auto r = ecs::apply_grass_params(field, p.params->str); !r) return std::unexpected(r.error());
    }
    if (p.visible) field.visible = *p.visible;
    e.set<ecs::GrassField>(field);
    return grass_get_json();
}

} // namespace yr::runtime
