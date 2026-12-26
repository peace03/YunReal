// asset.import / asset.apply / material.write: an AI agent builds and binds PBR materials and
// models with MCP calls only. Every write is confined (tool_paths::confine), extension
// whitelisted and atomic.

#include "mcp_asset_internal.hpp"

namespace yr::ai_bridge {

void register_asset_tools(IMcpToolRegistry& registry,
                          const McpEngineHooks& hooks,
                          std::function<std::filesystem::path()> scene_dir) {
    using namespace asset_tools_detail;
    const auto notify = [](const McpEngineHooks& h, std::string_view tool,
                           const Result<std::string>& result) {
        if (result && h.on_live_sync) {
            h.on_live_sync(tool, *result);
        }
    };

    registry.register_tool(
        McpToolInfo{
            .name = "asset.import",
            .description =
                "Imports a texture (.png/.jpg/.tga/.bmp, BC5/BC7 .dds), .hdr environment map or model (.gltf/.glb with its buffers and "
                "images) into dest_dir, from source_path or inline data_base64 (textures, padded "
                "RFC 4648 without whitespace). "
                "Relative paths are relative to the scene folder. Never overwrites a different file. "
                "glTF without TANGENT gets UV tangents and KHR_texture_transform is baked into TEXCOORD_0. "
                "Models: `process` writes <stem>.processed.glb for the prefab: include_nodes (pick glTF nodes), leaf-card thinning "
                "(card_keep_ratio / card_target_count, seeded, cards grown to hold coverage), simplify_ratio for "
                "solid parts, exclude_materials, vertex_colors (keep|drop|wind_tree|wind_plant: foliage reads "
                "COLOR_0 as wind weights), alpha_maps / auto_alpha_maps (separate opacity image -> RGBA, MASK), "
                "alpha_to_mask (BLEND -> MASK) and alpha_cutoff, material_alpha_modes (material -> OPAQUE|MASK|BLEND "
                "written to the processed glTF) and material_uv_transforms (material -> {offset, scale, rotation "
                "radians}, glTF KHR_texture_transform order, baked into TEXCOORD_0 with tangents, e.g. a texture "
                "atlas region). For a transform kept in the material instead, use material.write uv_transform.",
            .input_schema_json = R"({"type":"object","properties":{"source_path":{"type":"string"},"data_base64":{"type":"string"},"file_name":{"type":"string"},"dest_dir":{"type":"string"},"generate_prefab":{"type":"boolean","default":true},"target_height_meters":{"type":"number","default":0},"process":{"type":"object","properties":{"include_nodes":{"type":"array","items":{"type":"string"}},"card_keep_ratio":{"type":"number","exclusiveMinimum":0,"maximum":1,"default":1},"card_target_count":{"type":"integer","minimum":0,"default":0},"card_grow":{"type":"number","minimum":0,"maximum":10,"default":0},"card_seed":{"type":"integer","minimum":0,"default":1},"card_materials":{"type":"array","items":{"type":"string"}},"simplify_ratio":{"type":"number","exclusiveMinimum":0,"maximum":1,"default":1},"exclude_materials":{"type":"array","items":{"type":"string"}},"vertex_colors":{"type":"string","enum":["keep","drop","wind_tree","wind_plant"],"default":"keep"},"alpha_to_mask":{"type":"boolean","default":false},"alpha_cutoff":{"type":"number","exclusiveMinimum":0,"exclusiveMaximum":1,"default":0.5},"alpha_maps":{"type":"object","additionalProperties":{"type":"string"}},"auto_alpha_maps":{"type":"boolean","default":false},"material_alpha_modes":{"type":"object","additionalProperties":{"type":"string","enum":["OPAQUE","MASK","BLEND"]}},"material_uv_transforms":{"type":"object","additionalProperties":{"type":"object","properties":{"offset":{"type":"array","items":{"type":"number"},"minItems":2,"maxItems":2},"scale":{"type":"array","items":{"type":"number"},"minItems":2,"maxItems":2},"rotation":{"type":"number"}},"additionalProperties":false}}},"additionalProperties":false}},"required":["dest_dir"]})",
        },
        [hooks, scene_dir, notify](std::string_view params_json) -> Result<std::string> {
            // Refused before parsing copies the payload; the slack covers the other fields.
            if (params_json.size() > base64_length(kMaxAssetBytes) + 65536u) {
                return make_error(ErrorCode::InvalidArgument, "asset.import request is too large.");
            }
            auto p = parse_params<ImportParams>(params_json, "asset.import");
            if (!p) {
                return std::unexpected(p.error());
            }
            auto result = import_asset(hooks, scene_dir(), *p);
            notify(hooks, "asset.import", result);
            return result;
        });

    registry.register_tool(
        McpToolInfo{
            .name = "asset.condition",
            .description =
                "Item 195 Asset Conditioner for a .gltf/.glb: license gate (CC0-1.0, CC-BY-4.0 + author, MIT, Apache-2.0, "
                "BSD-2/3-Clause, OFL-1.1, self-generated), unit heuristic (m / cm / mm) or target_height_m, pivot "
                "(bottom|center|origin), LOD chain triangle counts, collision proxy (auto: tightest box / capsule / "
                "sphere within 1.6x the solid volume, else V-HACD convex hull compound for dynamic bodies or a static "
                "triangle mesh; dynamic triangle meshes are refused) and PBR range fixes. Writes <name>.entity.json, "
                "<name>.collision.glb, <name>.provenance.json and <name>.condition_report.json into dest_dir. auto_lod (item "
                "211) adds attribute-aware 50% / 25% LODs with measured error (auto_lod in the report). trim_sheet (Phase H-d, a trim_sheet.json) also writes "
                "<name>.trim.glb with every planar face mapped to the strip of its role (trim_role, or trim_part_roles "
                "{name part: role}) at the sheet's constant texel density; the entity then uses the sheet's material.",
            .input_schema_json = R"({"type":"object","properties":{"source_path":{"type":"string"},"dest_dir":{"type":"string"},"name":{"type":"string"},"target_height_m":{"type":"number","default":0},"pivot":{"type":"string","enum":["bottom","center","origin"],"default":"bottom"},"motion":{"type":"string","enum":["static","kinematic","dynamic"],"default":"static"},"collider":{"type":"string","enum":["auto","box","sphere","capsule","convex","decompose","mesh","none"],"default":"auto"},"max_hulls":{"type":"integer","minimum":1,"maximum":64,"default":8},"max_hull_vertices":{"type":"integer","minimum":8,"maximum":256,"default":32},"mass_kg":{"type":"number","minimum":0,"default":0},"auto_lod":{"type":"boolean","default":false},"trim_sheet":{"type":"string"},"trim_role":{"type":"string","enum":["auto","wall_panel","bevel_edge","baseboard","door_frame","pipe","vent","bolt_strip","floor_panel"],"default":"auto"},"trim_part_roles":{"type":"object","additionalProperties":{"type":"string"}},"license":{"type":"object","properties":{"spdx":{"type":"string"},"author":{"type":"string"},"source_url":{"type":"string"},"title":{"type":"string"}},"required":["spdx"]}},"required":["source_path","dest_dir","license"]})",
        },
        [hooks, scene_dir](std::string_view params_json) -> Result<std::string> {
            return condition_asset_tool(hooks, scene_dir(), params_json);
        });

    registry.register_tool(
        McpToolInfo{
            .name = "asset.convert_generated",
            .description =
                "Offline conversion of a generated (e.g. TRELLIS.2) PBR .glb: decimates to max_triangles, "
                "converts textures to BC5/BC7 .dds and writes <name>.glb, <name>.yun.mat.json and a prefab "
                "into dest_dir. textures overrides slots with .png/.jpg files. Bind the result with "
                "asset.apply (mesh + material). No network access.",
            .input_schema_json = R"({"type":"object","properties":{"source_path":{"type":"string"},"dest_dir":{"type":"string"},"name":{"type":"string"},"max_triangles":{"type":"integer","minimum":100,"maximum":2000000,"default":30000},"textures":{"type":"object","properties":{"albedo":{"type":"string"},"normal":{"type":"string"},"metallic_roughness":{"type":"string"},"emissive":{"type":"string"},"occlusion":{"type":"string"}},"additionalProperties":false},"generate_prefab":{"type":"boolean","default":true},"target_height_meters":{"type":"number","default":0},"overwrite":{"type":"boolean","default":false}},"required":["source_path","dest_dir"]})",
        },
        [hooks, scene_dir, notify](std::string_view params_json) -> Result<std::string> {
            auto p = parse_params<ConvertParams>(params_json, "asset.convert_generated");
            if (!p) {
                return std::unexpected(p.error());
            }
            auto result = convert_generated(hooks, scene_dir(), *p);
            notify(hooks, "asset.convert_generated", result);
            return result;
        });

    registry.register_tool(
        McpToolInfo{
            .name = "material.write",
            .description =
                "Creates or updates a .yun.mat.json PBR material (texture slots + factors). "
                "alpha_mode OPAQUE|MASK|BLEND (glTF alphaMode; \"\" removes it) with alpha_cutoff (MASK, (0, 1]; "
                "foliage tests BLEND at 0.5 for coverage) overrides the mesh's mode; uv_transform {offset, scale, "
                "rotation (radians)} (glTF KHR_texture_transform order T*R*S) maps TEXCOORD_0 for every slot but the "
                "detail layer, on top of any transform baked at import (e.g. a scan atlas region on leaf cards); "
                "reset_uv_transform removes it. per_instance_variation [0, 1] (0 = off) gives each placement of an "
                "instanced mesh (windows, planks, posts, props) its own albedo hue / value and roughness offset "
                "(opaque G-buffer only). merge=true keeps the other fields. "
                "Live entities using it re-render with it immediately.",
            .input_schema_json = R"({"type":"object","properties":{"material_path":{"type":"string"},"textures":{"type":"object","properties":{"albedo":{"type":["string","null"]},"normal":{"type":["string","null"]},"metallic_roughness":{"type":["string","null"]},"emissive":{"type":["string","null"]},"occlusion":{"type":["string","null"]},"detail_albedo":{"type":["string","null"]},"detail_normal":{"type":["string","null"]},"height":{"type":["string","null"]}},"additionalProperties":false},"base_color_factor":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":4},"metallic_factor":{"type":"number"},"roughness_factor":{"type":"number"},"per_instance_variation":{"type":"number","minimum":0,"maximum":1},"emissive_factor":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"double_sided":{"type":"boolean"},"alpha_mode":{"type":"string","enum":["OPAQUE","MASK","BLEND","opaque","mask","blend",""]},"alpha_cutoff":{"type":"number"},"uv_transform":{"type":"object","properties":{"offset":{"type":"array","items":{"type":"number"},"minItems":2,"maxItems":2,"default":[0,0]},"scale":{"type":"array","items":{"type":"number"},"minItems":2,"maxItems":2,"default":[1,1]},"rotation":{"type":"number","default":0}},"additionalProperties":false},"reset_uv_transform":{"type":"boolean","default":false},"scalars":{"type":"object"},"vectors":{"type":"object"},"merge":{"type":"boolean","default":true}},"required":["material_path"]})",
        },
        [hooks, scene_dir, notify](std::string_view params_json) -> Result<std::string> {
            auto p = parse_params<MaterialParams>(params_json, "material.write");
            if (!p) {
                return std::unexpected(p.error());
            }
            auto result = write_material(hooks, scene_dir(), *p);
            notify(hooks, "material.write", result);
            return result;
        });

    registry.register_tool(
        McpToolInfo{
            .name = "asset.apply",
            .description = "Binds a mesh and/or .yun.mat.json to a live entity's MeshRenderer "
                           "(material \"\" removes the override).",
            .input_schema_json = R"({"type":"object","properties":{"entity_id":{"type":"string"},"mesh":{"type":"string"},"material":{"type":"string"}},"required":["entity_id"]})",
        },
        [hooks, scene_dir, notify](std::string_view params_json) -> Result<std::string> {
            auto p = parse_params<ApplyParams>(params_json, "asset.apply");
            if (!p) {
                return std::unexpected(p.error());
            }
            auto result = apply_asset(hooks, scene_dir(), std::move(*p));
            notify(hooks, "asset.apply", result);
            return result;
        });
}

} // namespace yr::ai_bridge
