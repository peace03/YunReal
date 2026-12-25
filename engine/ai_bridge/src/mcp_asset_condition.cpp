// Item 195 (Phase C2): MCP asset.condition -> yr::asset::condition_asset (license gate, unit /
// pivot normalisation, LODs, collision proxy incl. V-HACD hull compounds, PBR range checks).

#include "mcp_asset_internal.hpp"

#include "yunreal/asset/asset_conditioner.hpp"

namespace yr::ai_bridge::asset_tools_detail {

struct ConditionLicenseParams {
    std::string spdx;
    std::string author;
    std::string source_url;
    std::string title;
};

struct ConditionParams {
    std::string source_path;
    std::string dest_dir;
    std::string name;
    f32 target_height_m = 0.0f;
    std::string pivot = "bottom";
    std::string motion = "static";
    std::string collider = "auto";
    u32 max_hulls = 8;
    u32 max_hull_vertices = 32;
    f32 mass_kg = 0.0f;
    bool auto_lod = false;
    std::string trim_sheet;
    std::string trim_role = "auto";
    std::vector<std::pair<std::string, std::string>> trim_part_roles;
    ConditionLicenseParams license;
};

Result<std::string> condition_asset_tool(const McpEngineHooks& hooks, const fs::path& scene_dir,
                                         std::string_view params_json) {
    auto p = parse_params<ConditionParams>(params_json, "asset.condition");
    if (!p) return std::unexpected(p.error());
    auto src = tool_paths::confine(hooks, from_utf8(p->source_path), scene_dir, base_dir(scene_dir));
    if (!src) return std::unexpected(src.error());
    auto dest = tool_paths::confine(hooks, from_utf8(p->dest_dir), scene_dir, base_dir(scene_dir));
    if (!dest) return std::unexpected(dest.error());
    std::string trim_sheet;
    if (!p->trim_sheet.empty()) {
        auto sheet = tool_paths::confine(hooks, from_utf8(p->trim_sheet), scene_dir, base_dir(scene_dir));
        if (!sheet) return std::unexpected(sheet.error());
        trim_sheet = tool_paths::to_utf8(*sheet);
    }
    asset::AssetConditionOptions o{.source_path = tool_paths::to_utf8(*src),
                                   .output_dir = tool_paths::to_utf8(*dest),
                                   .name = p->name,
                                   .reference_dir = tool_paths::to_utf8(scene_dir),
                                   .target_height_m = p->target_height_m,
                                   .pivot = p->pivot,
                                   .motion = p->motion,
                                   .collider = p->collider,
                                   .max_hulls = p->max_hulls,
                                   .max_hull_vertices = p->max_hull_vertices,
                                   .mass_kg = p->mass_kg,
                                   .auto_lod = p->auto_lod,
                                   .trim_sheet = std::move(trim_sheet),
                                   .trim_role = p->trim_role,
                                   .trim_part_roles = p->trim_part_roles,
                                   .license = {.spdx = p->license.spdx,
                                               .author = p->license.author,
                                               .source_url = p->license.source_url,
                                               .title = p->license.title}};
    auto rep = asset::condition_asset(o);
    if (!rep) return std::unexpected(rep.error());
    return asset::to_json(*rep);
}

} // namespace yr::ai_bridge::asset_tools_detail
