// look.list_presets and scene.apply_look_preset.

#include "look_live.hpp"
#include "mcp_asset_internal.hpp"

namespace yr::ai_bridge {

namespace look_tools_detail {

using namespace asset_tools_detail;

struct ListParams {
    std::string look_pack_path;
};

struct ListEntry {
    std::string name;
    std::string description;
};

struct ListResponse {
    std::vector<ListEntry> presets;
};

struct LookApplyParams {
    std::string look_preset;
    std::optional<glz::raw_json> look_overrides;
    std::string look_pack_path;
};

struct LookApplyResponse {
    bool ok = true;
    std::string look_preset;
    std::vector<std::string> components_changed;
    std::vector<std::string> entities_created;
};

} // namespace look_tools_detail

void register_look_tools(IMcpToolRegistry& registry,
                         const McpEngineHooks& hooks,
                         ecs::World& world,
                         std::function<std::filesystem::path()> scene_dir) {
    using namespace look_tools_detail;
    registry.register_tool(
        McpToolInfo{
            .name = "look.list_presets",
            .description =
                "Lists the cinematic look presets (built-in plus an optional JSON pack): name and "
                "one-line description. Use the name as look_preset in scene.apply_look_preset, "
                "render.capture_aov or render.capture_review_pack.",
            .input_schema_json = R"({"type":"object","properties":{"look_pack_path":{"type":"string","description":"Optional .json preset pack inside the project."}}})",
        },
        [hooks, scene_dir](std::string_view params_json) -> Result<std::string> {
            auto p = parse_params<ListParams>(params_json.empty() ? "{}" : params_json, "look.list_presets");
            if (!p) {
                return std::unexpected(p.error());
            }
            auto reg = look_live::load_registry(hooks, scene_dir(), p->look_pack_path);
            if (!reg) {
                return std::unexpected(reg.error());
            }
            ListResponse resp;
            for (const auto& preset : reg->presets()) {
                resp.presets.push_back({preset.name, preset.description});
            }
            return to_json(resp);
        });

    registry.register_tool(
        McpToolInfo{
            .name = "scene.apply_look_preset",
            .description =
                "Applies a named look preset to the live scene (PostProcessVolume, SkyAtmosphere, "
                "DirectionalLight and sun angle); look_overrides replaces single fields of the preset. "
                "The change stays in the scene.",
            .input_schema_json = R"({"type":"object","properties":{"look_preset":{"type":"string"},"look_overrides":{"type":"object","description":"Partial override: {sun_elevation_deg, sun_azimuth_deg, post_process_volume:{..}, sky_atmosphere:{..}, directional_light:{..}}"},"look_pack_path":{"type":"string"}},"required":["look_preset"]})",
        },
        [&world, hooks, scene_dir](std::string_view params_json) -> Result<std::string> {
            auto p = parse_params<LookApplyParams>(params_json, "scene.apply_look_preset");
            if (!p) {
                return std::unexpected(p.error());
            }
            look_live::LookRequest req{.preset = p->look_preset,
                                       .overrides_json = p->look_overrides ? p->look_overrides->str : std::string{},
                                       .pack_path = p->look_pack_path};
            auto report = look_live::apply_permanently(world, hooks, scene_dir(), req);
            if (!report) {
                return std::unexpected(report.error());
            }
            auto out = to_json(LookApplyResponse{.look_preset = p->look_preset,
                                             .components_changed = std::move(report->components_changed),
                                             .entities_created = std::move(report->entities_created)});
            if (out && hooks.on_live_sync) {
                hooks.on_live_sync("scene.apply_look_preset", *out);
            }
            return out;
        });
}

} // namespace yr::ai_bridge
