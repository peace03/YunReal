// Phase H-a: asset.search_polyhaven / asset.fetch_polyhaven. A fetch downloads into the local cache
// (yr::asset::polyhaven), imports into the project (asset.import), runs the Asset Conditioner and
// places the result in the live scene with a JSON patch.

#include "mcp_asset_internal.hpp"

#include "yunreal/asset/asset_conditioner.hpp"
#include "yunreal/asset/polyhaven.hpp"
#include "yunreal/ecs/scene_codec.hpp"

#include <cmath>
#include <format>
#include <numbers>

namespace yr::ai_bridge {

namespace polyhaven = asset::polyhaven;

// Named namespace: glaze reflection needs external linkage.
namespace polyhaven_tools_detail {

struct SearchParams {
    std::string type = "models";
    std::string query;
    std::string category;
    u32 limit = 20;
};

struct FetchParams {
    std::string id;
    std::string resolution = "2k";
    std::string hdri_format = "hdr";
    std::string dest_dir = "polyhaven";
    bool place = true;
    std::string entity_id;                      ///< empty = ph_<id>
    std::array<f32, 3> position{0.0f, 0.0f, 0.0f};
    f32 yaw_deg = 0.0f;
    f32 target_height_m = 0.0f;                 ///< models
    f32 size_m = 8.0f;                          ///< textures: side of the ground patch
    f32 parallax_depth_m = 0.03f;               ///< textures with a displacement map
};

struct FetchResponse {
    bool ok = true;
    std::string id;
    std::string type;
    std::string name;
    std::vector<std::string> authors;
    std::string license;
    std::string source_url;
    std::string resolution;
    std::string cache_dir;
    u64 bytes = 0;
    u32 downloaded = 0;
    std::string path;          ///< scene-relative: the imported .gltf, .yun.mat.json or .hdr
    std::string provenance;    ///< scene-relative
    std::string entity_id;     ///< placed entity (empty for HDRIs and place = false)
    bool placed = false;
    u64 triangles = 0;
    std::vector<std::string> warnings;
    std::string attribution{polyhaven::kAttribution};
};

} // namespace polyhaven_tools_detail

namespace {

using namespace asset_tools_detail;
using polyhaven_tools_detail::FetchParams;
using polyhaven_tools_detail::FetchResponse;
using polyhaven_tools_detail::SearchParams;

[[nodiscard]] polyhaven::Client client_of(const McpEngineHooks& hooks) {
    return polyhaven::Client(
        hooks.polyhaven_cache_dir.empty() ? polyhaven::default_cache_dir() : hooks.polyhaven_cache_dir,
        hooks.polyhaven_http ? hooks.polyhaven_http : polyhaven::HttpGet(polyhaven::http_get));
}

[[nodiscard]] std::string json_string(std::string_view s) {
    std::string out;
    (void)glz::write_json(std::string(s), out);
    return out;
}

[[nodiscard]] std::string vec3(const std::array<f32, 3>& v) {
    return std::format("[{},{},{}]", v[0], v[1], v[2]);
}

/// Adds the entity, or replaces the one with the same id, in the live scene.
[[nodiscard]] Result<void> upsert_entity(const McpEngineHooks& hooks, const ecs::World& world,
                                         const std::string& id, const std::string& entity_json) {
    auto scene = ecs::save_scene_json(world, {});
    if (!scene) return std::unexpected(scene.error());
    glz::generic doc{};
    if (glz::read_json(doc, *scene) || !doc.is_object()) {
        return make_error(ErrorCode::ParseError, "Failed to read the live scene.");
    }
    std::string path = "/entities/-";
    std::string op = "add";
    if (doc.contains("entities") && doc["entities"].is_array()) {
        const auto& entities = doc["entities"].get_array();
        for (usize i = 0; i < entities.size(); ++i) {
            if (entities[i].is_object() && entities[i].contains("id") && entities[i]["id"].is_string() &&
                entities[i]["id"].get_string() == id) {
                path = std::format("/entities/{}", i);
                op = "replace";
                break;
            }
        }
    }
    auto patched = hooks.patch_live_scene(
        std::format(R"([{{"op":"{}","path":"{}","value":{}}}])", op, path, entity_json));
    if (!patched) return std::unexpected(patched.error());
    return {};
}

[[nodiscard]] Result<std::string> fetch_tool(const McpEngineHooks& hooks, ecs::World& world,
                                             const fs::path& scene_dir, const FetchParams& p) {
    const auto finite = [](f32 v) { return std::isfinite(v) && std::abs(v) < 1.0e6f; };
    if (!finite(p.position[0]) || !finite(p.position[1]) || !finite(p.position[2]) || !finite(p.yaw_deg) ||
        !finite(p.target_height_m) || !(p.size_m > 0.0f && p.size_m <= 4096.0f) ||
        !(p.parallax_depth_m >= 0.0f && p.parallax_depth_m <= 0.5f)) {
        return make_error(ErrorCode::InvalidArgument, "position / yaw / size / height out of range.");
    }
    const std::string entity_id = p.entity_id.empty() ? "ph_" + p.id : p.entity_id;
    if (!is_safe_file_name(entity_id)) {
        return make_error(ErrorCode::InvalidArgument, "entity_id must use [A-Za-z0-9_.-]: " + entity_id);
    }
    if (p.place && !hooks.patch_live_scene) {
        return make_error(ErrorCode::UnsupportedFeature, "place = true needs a live scene; pass place = false.");
    }
    // The destination is checked before anything is downloaded.
    auto root = tool_paths::confine(hooks, from_utf8(p.dest_dir), scene_dir, base_dir(scene_dir));
    if (!root) return std::unexpected(root.error());

    polyhaven::Client client = client_of(hooks);
    auto fetched = client.fetch({.id = p.id, .resolution = p.resolution, .hdri_format = p.hdri_format});
    if (!fetched) return std::unexpected(fetched.error());
    const fs::path cache = from_utf8(fetched->dir);
    const fs::path dest = *root / from_utf8(p.id) / from_utf8(p.resolution);
    const std::string dest_utf8 = to_utf8(dest);

    // asset.import may read the cache besides what it could read already.
    McpEngineHooks import_hooks = hooks;
    if (import_hooks.allowed_path_roots.empty()) {
        std::error_code ec;
        import_hooks.allowed_path_roots = hooks.writable_roots;
        import_hooks.allowed_path_roots.push_back(fs::current_path(ec));
        import_hooks.allowed_path_roots.push_back(scene_dir);
    }
    import_hooks.allowed_path_roots.push_back(client.cache_dir());

    FetchResponse resp{.id = fetched->id,
                       .type = fetched->type,
                       .name = fetched->name,
                       .authors = fetched->authors,
                       .license = fetched->license,
                       .source_url = fetched->source_url,
                       .resolution = fetched->resolution,
                       .cache_dir = fetched->dir,
                       .bytes = fetched->bytes,
                       .downloaded = fetched->downloaded};

    const auto import = [&](const fs::path& source) -> Result<fs::path> {
        ImportParams ip{.source_path = to_utf8(source), .dest_dir = dest_utf8, .generate_prefab = false};
        auto r = import_asset(import_hooks, scene_dir, ip);
        if (!r) return std::unexpected(r.error());
        return dest / source.filename();
    };
    std::string authors;
    for (const std::string& a : fetched->authors) authors += authors.empty() ? a : ", " + a;
    const asset::ConditionLicense license{.spdx = fetched->license,
                                          .author = authors,
                                          .source_url = fetched->source_url,
                                          .title = fetched->name};

    if (fetched->type == "models") {
        auto model = import(cache / from_utf8(fetched->files.at("model")));
        if (!model) return std::unexpected(model.error());
        auto report = asset::condition_asset({.source_path = to_utf8(*model),
                                              .output_dir = dest_utf8,
                                              .name = p.id,
                                              .reference_dir = to_utf8(scene_dir),
                                              .target_height_m = p.target_height_m,
                                              .pivot = "origin", // scans are authored with y = 0 on the ground
                                              .license = license});
        if (!report) return std::unexpected(report.error());
        resp.path = scene_relative(*model, scene_dir);
        resp.provenance = scene_relative(from_utf8(report->provenance_path), scene_dir);
        resp.triangles = report->triangles;
        resp.warnings = report->warnings;

        // The conditioner's entity snippet, moved to `position` and turned by `yaw_deg`.
        auto snippet = read_file(from_utf8(report->entity_path));
        if (!snippet) return std::unexpected(snippet.error());
        glz::generic entity{};
        if (glz::read_json(entity, *snippet) || !entity.is_object()) {
            return make_error(ErrorCode::ParseError, "Unreadable entity snippet of the conditioner.");
        }
        const f32 yaw = p.yaw_deg * std::numbers::pi_v<f32> / 180.0f;
        const std::array<f32, 3> o = report->pivot_offset;
        const std::array<f32, 3> at{p.position[0] + o[0] * std::cos(yaw) + o[2] * std::sin(yaw),
                                    p.position[1] + o[1],
                                    p.position[2] - o[0] * std::sin(yaw) + o[2] * std::cos(yaw)};
        entity["id"] = entity_id;
        entity["name"] = fetched->name;
        auto& transform = entity["components"]["Transform"];
        transform["position"] = glz::generic::array_t{static_cast<f64>(at[0]), static_cast<f64>(at[1]),
                                                      static_cast<f64>(at[2])};
        transform["rotation_euler_deg"] = glz::generic::array_t{0.0, static_cast<f64>(p.yaw_deg), 0.0};
        if (p.place) {
            std::string out;
            if (glz::write_json(entity, out)) return make_error(ErrorCode::ParseError, "Failed to write the entity.");
            if (auto r = upsert_entity(hooks, world, entity_id, out); !r) return std::unexpected(r.error());
            resp.placed = true;
            resp.entity_id = entity_id;
        }
    } else if (fetched->type == "textures") {
        asset::ImageSetConditionOptions conditioned{.output_dir = dest_utf8, .name = p.id, .license = license};
        std::map<std::string, std::string> imported; // role -> scene-relative
        for (const auto& [role, relative] : fetched->files) {
            auto file = import(cache / from_utf8(relative));
            if (!file) return std::unexpected(file.error());
            conditioned.maps.emplace_back(role, to_utf8(*file));
            imported[role] = scene_relative(*file, scene_dir);
        }
        auto report = asset::condition_images(conditioned);
        if (!report) return std::unexpected(report.error());
        resp.provenance = scene_relative(from_utf8(report->provenance_path), scene_dir);
        resp.warnings = report->warnings;

        const f32 tile_m = !fetched->dimensions_mm.empty() && fetched->dimensions_mm[0] > 0.0
                               ? static_cast<f32>(fetched->dimensions_mm[0] / 1000.0)
                               : 2.0f;
        const f64 repeat = static_cast<f64>(p.size_m / tile_m);
        const bool arm = imported.contains("arm");
        MaterialParams material{.material_path = to_utf8(dest / from_utf8(p.id + ".yun.mat.json")),
                                .merge = false};
        material.uv_transform = MaterialUvTransformParams{.scale = {repeat, repeat}};
        auto& slots = material.textures.emplace();
        slots["albedo"] = imported.at("albedo");
        slots["normal"] = imported.at("normal");
        // ARM is glTF ORM. Without it a grey roughness map also lands in the metal channel: metal 0.
        if (arm) {
            slots["metallic_roughness"] = imported.at("arm");
            slots["occlusion"] = imported.at("arm");
        } else {
            if (imported.contains("roughness")) slots["metallic_roughness"] = imported.at("roughness");
            if (imported.contains("ao")) slots["occlusion"] = imported.at("ao");
        }
        material.metallic_factor = arm ? 1.0 : 0.0;
        material.roughness_factor = 1.0;
        if (imported.contains("displacement") && p.parallax_depth_m > 0.0f) {
            slots["height"] = imported.at("displacement");
            material.scalars.emplace()["parallax_depth_m"] = static_cast<f64>(p.parallax_depth_m);
        }
        auto written = write_material(import_hooks, scene_dir, material);
        if (!written) return std::unexpected(written.error());
        resp.path = scene_relative(from_utf8(material.material_path), scene_dir);
        if (p.place) {
            // A thin box whose top face is the surface at `position`.
            const std::string entity = std::format(
                R"({{"id":{},"name":{},"components":{{"Transform":{{"position":{},"rotation_euler_deg":[0,{},0],"scale":[{},0.1,{}]}},"MeshRenderer":{{"mesh":"procedural://cube","material":{}}},"RigidBody":{{"motion_type":"static"}},"Collider":{{"shape":"box","half_extents":[{},0.05,{}]}}}}}})",
                json_string(entity_id), json_string(fetched->name),
                vec3({p.position[0], p.position[1] - 0.05f, p.position[2]}), p.yaw_deg, p.size_m, p.size_m,
                json_string(resp.path), p.size_m * 0.5f, p.size_m * 0.5f);
            if (auto r = upsert_entity(hooks, world, entity_id, entity); !r) return std::unexpected(r.error());
            resp.placed = true;
            resp.entity_id = entity_id;
        }
    } else {
        fs::path source = cache / from_utf8(fetched->files.at("hdri"));
        if (p.hdri_format == "exr") {
            fs::path hdr = source;
            hdr.replace_extension(".from_exr.hdr");
            if (auto r = polyhaven::convert_exr_to_hdr(source, hdr); !r) return std::unexpected(r.error());
            source = hdr;
        }
        auto file = import(source);
        if (!file) return std::unexpected(file.error());
        auto report = asset::condition_images(
            {.output_dir = dest_utf8, .name = p.id, .maps = {{"hdri", to_utf8(*file)}}, .license = license});
        if (!report) return std::unexpected(report.error());
        resp.path = scene_relative(*file, scene_dir);
        resp.provenance = scene_relative(from_utf8(report->provenance_path), scene_dir);
        resp.warnings = report->warnings;
        if (p.place) {
            auto patched = hooks.patch_live_scene(std::format(
                R"([{{"op":"add","path":"/settings/environment_hdri","value":{}}}])", json_string(resp.path)));
            if (!patched) return std::unexpected(patched.error());
            resp.placed = true;
        }
    }
    return to_json(resp);
}

} // namespace

void register_polyhaven_tools(IMcpToolRegistry& registry,
                              const McpEngineHooks& hooks,
                              ecs::World& world,
                              std::function<std::filesystem::path()> scene_dir) {
    registry.register_tool(
        McpToolInfo{
            .name = "asset.search_polyhaven",
            .description =
                "Searches the Poly Haven library of CC0 photoscans: type models (glTF scans), textures "
                "(PBR surfaces) or hdris. query = keywords, category = e.g. rocks. Returns ids for "
                "asset.fetch_polyhaven. Uses the live API; credit shown to users: Powered by Poly Haven.",
            .input_schema_json = R"({"type":"object","properties":{"type":{"type":"string","enum":["models","textures","hdris"],"default":"models"},"query":{"type":"string"},"category":{"type":"string"},"limit":{"type":"integer","minimum":1,"maximum":100,"default":20}}})",
        },
        [hooks](std::string_view params_json) -> Result<std::string> {
            auto p = parse_params<SearchParams>(params_json, "asset.search_polyhaven");
            if (!p) return std::unexpected(p.error());
            auto found = client_of(hooks).search(
                {.type = p->type, .query = p->query, .category = p->category, .limit = p->limit});
            if (!found) return std::unexpected(found.error());
            return to_json(*found);
        });

    registry.register_tool(
        McpToolInfo{
            .name = "asset.fetch_polyhaven",
            .description =
                "Downloads a Poly Haven CC0 asset (1k/2k/4k, size + MD5 checked) into the local cache, imports "
                "it into <dest_dir>/<id>/<resolution> (relative to the scene), runs the Asset Conditioner and "
                "places it: a model as an entity at position / yaw_deg, a texture set as a size_m x size_m "
                "ground patch with a new material, an HDRI as settings.environment_hdri (hdri_format exr is "
                "converted to .hdr). The same entity_id (default ph_<id>) replaces the previous one.",
            .input_schema_json = R"({"type":"object","properties":{"id":{"type":"string"},"resolution":{"type":"string","enum":["1k","2k","4k"],"default":"2k"},"hdri_format":{"type":"string","enum":["hdr","exr"],"default":"hdr"},"dest_dir":{"type":"string","default":"polyhaven"},"place":{"type":"boolean","default":true},"entity_id":{"type":"string"},"position":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"yaw_deg":{"type":"number","default":0},"target_height_m":{"type":"number","default":0},"size_m":{"type":"number","exclusiveMinimum":0,"default":8},"parallax_depth_m":{"type":"number","minimum":0,"maximum":0.5,"default":0.03}},"required":["id"]})",
        },
        [hooks, &world, scene_dir](std::string_view params_json) -> Result<std::string> {
            auto p = parse_params<FetchParams>(params_json, "asset.fetch_polyhaven");
            if (!p) return std::unexpected(p.error());
            auto result = fetch_tool(hooks, world, scene_dir(), *p);
            if (result && hooks.on_live_sync) hooks.on_live_sync("asset.fetch_polyhaven", *result);
            return result;
        });
}

} // namespace yr::ai_bridge
