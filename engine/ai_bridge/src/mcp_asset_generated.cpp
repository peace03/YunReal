// asset.convert_generated: the offline generator-output bridge (yr::asset::convert_generated_asset)
// behind the asset tools' path policy.

#include "mcp_asset_internal.hpp"

#include "yunreal/asset/generated_asset.hpp"

namespace yr::ai_bridge::asset_tools_detail {

namespace generated_tool_detail {

struct ConvertResponse {
    bool ok = true;
    std::string mesh;     ///< scene-relative: asset.apply "mesh"
    std::string material; ///< scene-relative: asset.apply "material"
    std::string prefab;   ///< scene-relative; empty without a prefab
    asset::GeneratedAssetReport report;
};

} // namespace generated_tool_detail

Result<std::string> convert_generated(const McpEngineHooks& hooks, const fs::path& scene_dir,
                                      const ConvertParams& p) {
    auto source = checked_path(hooks, scene_dir, p.source_path, {".glb"}, "source_path");
    if (!source) {
        return std::unexpected(source.error());
    }
    if (p.dest_dir.empty()) {
        return make_error(ErrorCode::InvalidArgument, "dest_dir is required.");
    }
    auto dest = tool_paths::confine(hooks, from_utf8(p.dest_dir), scene_dir, base_dir(scene_dir));
    if (!dest) {
        return std::unexpected(dest.error());
    }
    asset::GeneratedAssetOptions options{.source_glb = to_utf8(*source),
                                         .output_dir = to_utf8(*dest),
                                         .name = p.name,
                                         .max_triangles = p.max_triangles,
                                         .overwrite = p.overwrite,
                                         .generate_prefab = p.generate_prefab,
                                         .target_height_meters = p.target_height_meters};
    if (p.textures) {
        const std::map<std::string_view, std::string*> slots{
            {"albedo", &options.albedo},
            {"normal", &options.normal},
            {"metallic_roughness", &options.metallic_roughness},
            {"emissive", &options.emissive},
            {"occlusion", &options.occlusion}};
        for (const auto& [slot, path] : *p.textures) {
            const auto it = slots.find(slot);
            if (it == slots.end()) {
                return make_error(ErrorCode::InvalidArgument, "Unknown texture slot: " + slot);
            }
            auto resolved = checked_path(hooks, scene_dir, path, {".png", ".jpg", ".jpeg"}, "texture");
            if (!resolved) {
                return std::unexpected(resolved.error());
            }
            *it->second = to_utf8(*resolved);
        }
    }
    auto report = asset::convert_generated_asset(options);
    if (!report) {
        return std::unexpected(report.error());
    }
    const auto relative = [&](const std::string& name) {
        return name.empty() ? std::string{} : scene_relative(*dest / from_utf8(name), scene_dir);
    };
    return to_json(generated_tool_detail::ConvertResponse{.mesh = relative(report->mesh_path),
                                                          .material = relative(report->material_path),
                                                          .prefab = relative(report->prefab_path),
                                                          .report = std::move(*report)});
}

} // namespace yr::ai_bridge::asset_tools_detail
