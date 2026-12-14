// terrain.generate: an AI agent builds a Terrain heightmap (.r16) with its splatmaps, far-field
// macro albedo / detail normal and a relief preview from a JSON recipe (yr::asset::TerrainGenSpec):
// noise, mountains, erosion, flatten, lake basins, paths and splat rules. Paths use the asset
// tools' policy (confined, links resolved, atomic writes); the response carries the Terrain fields
// (height_offset / height_scale, sizes) the scene needs.

#include "mcp_asset_internal.hpp"

#include "yunreal/asset/terrain_gen.hpp"

#include <chrono>
#include <ostream>

namespace yr::ai_bridge {

// Named (not anonymous) so glaze can reflect the request / response types.
namespace terrain_tools_detail {

using namespace asset_tools_detail;

constexpr std::uintmax_t kMaxRecipeBytes = 4u * 1024u * 1024u;

struct TerrainGenerateParams {
    std::optional<asset::TerrainGenSpec> recipe;
    std::optional<std::string> recipe_path;
    std::string heightmap_path;
    std::vector<std::string> splatmap_paths; ///< layers 0-3, then 4-7
    std::optional<std::string> macro_albedo_path;
    std::optional<std::string> macro_normal_path;
    std::optional<std::string> preview_path;
    u32 preview_size = 512;
    bool overwrite = false;
};

struct TerrainGenerateResponse {
    std::string heightmap;
    u32 heightmap_width = 0;
    u32 heightmap_height = 0;
    f32 sample_spacing_m = 1.0f;
    f32 height_offset = 0.0f;
    f32 height_scale = 1.0f;
    std::array<f32, 3> transform_position{0.0f, 0.0f, 0.0f}; ///< Terrain Transform.position
    std::array<f32, 2> extent_m{0.0f, 0.0f};
    f32 min_height_m = 0.0f;
    f32 max_height_m = 0.0f;
    std::vector<std::string> splatmaps;
    std::string macro_albedo;
    std::string macro_normal;
    std::string preview;
    u32 map_size = 0;
    std::array<f32, 8> layer_coverage{};
    f64 heights_ms = 0.0;
    f64 maps_ms = 0.0;
    f64 total_ms = 0.0;
};

[[nodiscard]] f64 ms_since(std::chrono::steady_clock::time_point t) {
    return std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t).count();
}

[[nodiscard]] Result<void> write_bytes(const fs::path& target, std::span<const u8> bytes) {
    std::error_code ec;
    fs::create_directories(target.parent_path(), ec);
    if (ec) return make_error(ErrorCode::IoError, "Failed to create folder for: " + to_utf8(target), ec.message());
    return write_file_atomic(target, [&](std::ostream& out) {
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    });
}

[[nodiscard]] Result<std::string> generate(const McpEngineHooks& hooks, const fs::path& scene_dir,
                                           const TerrainGenerateParams& p) {
    const auto start = std::chrono::steady_clock::now();
    if (p.recipe.has_value() == p.recipe_path.has_value()) {
        return make_error(ErrorCode::InvalidArgument, "Give exactly one of recipe or recipe_path.");
    }
    if (p.splatmap_paths.size() > 2u || p.preview_size > 2048u) {
        return make_error(ErrorCode::InvalidArgument, "splatmap_paths holds at most 2 paths; preview_size <= 2048.");
    }
    asset::TerrainGenSpec spec;
    if (p.recipe) {
        spec = *p.recipe;
    } else {
        auto path = checked_path(hooks, scene_dir, *p.recipe_path, {".json"}, "recipe_path");
        if (!path) return std::unexpected(path.error());
        std::error_code ec;
        if (fs::file_size(*path, ec) > kMaxRecipeBytes || ec) {
            return make_error(ErrorCode::InvalidArgument, "recipe_path is missing or larger than 4 MiB.");
        }
        auto text = read_file(*path);
        if (!text) return std::unexpected(text.error());
        auto parsed = parse_params<asset::TerrainGenSpec>(*text, "terrain.generate recipe");
        if (!parsed) return std::unexpected(parsed.error());
        spec = std::move(*parsed);
    }

    // Resolve every output first so a bad path fails before any work or write.
    struct Output {
        std::string input;
        fs::path path;
    };
    auto resolve = [&](const std::string& input, std::initializer_list<std::string_view> suffixes,
                       std::string_view what) -> Result<Output> {
        auto path = checked_path(hooks, scene_dir, input, suffixes, what);
        if (!path) return std::unexpected(path.error());
        std::error_code ec;
        if (!p.overwrite && fs::exists(*path, ec)) {
            return make_error(ErrorCode::AlreadyExists, std::string(what) + " exists (set overwrite to replace it): " + input);
        }
        return Output{input, *path};
    };
    auto heightmap = resolve(p.heightmap_path, {".r16"}, "heightmap_path");
    if (!heightmap) return std::unexpected(heightmap.error());
    std::vector<Output> splats;
    for (const auto& s : p.splatmap_paths) {
        auto o = resolve(s, {".png"}, "splatmap_paths");
        if (!o) return std::unexpected(o.error());
        splats.push_back(std::move(*o));
    }
    std::optional<Output> albedo, normal, preview;
    for (auto [input, out, what] : {std::tuple{&p.macro_albedo_path, &albedo, "macro_albedo_path"},
                                    std::tuple{&p.macro_normal_path, &normal, "macro_normal_path"},
                                    std::tuple{&p.preview_path, &preview, "preview_path"}}) {
        if (!input->has_value()) continue;
        auto o = resolve(**input, {".png"}, what);
        if (!o) return std::unexpected(o.error());
        *out = std::move(*o);
    }

    const auto heights_start = std::chrono::steady_clock::now();
    auto field = asset::generate_terrain_heights(spec);
    if (!field) return std::unexpected(field.error());
    TerrainGenerateResponse resp{.heightmap_width = field->width,
                                 .heightmap_height = field->height,
                                 .sample_spacing_m = field->sample_spacing_m,
                                 .transform_position = {spec.origin[0], 0.0f, spec.origin[1]},
                                 .extent_m = {static_cast<f32>(field->width - 1u) * field->sample_spacing_m,
                                              static_cast<f32>(field->height - 1u) * field->sample_spacing_m},
                                 .min_height_m = field->min_height_m,
                                 .max_height_m = field->max_height_m};
    resp.heights_ms = ms_since(heights_start);
    const asset::TerrainR16 r16 = asset::encode_terrain_r16(*field);
    resp.height_offset = r16.height_offset;
    resp.height_scale = r16.height_scale;

    const bool want_maps = !splats.empty() || albedo || normal || preview;
    std::optional<asset::TerrainMaps> maps;
    if (want_maps) {
        const auto maps_start = std::chrono::steady_clock::now();
        auto built = asset::build_terrain_maps(spec, *field, preview ? p.preview_size : 0u);
        if (!built) return std::unexpected(built.error());
        maps = std::move(*built);
        resp.maps_ms = ms_since(maps_start);
        resp.map_size = maps->macro_albedo.width;
        resp.layer_coverage = maps->layer_coverage;
        if (splats.size() < maps->splatmaps.size()) {
            return make_error(ErrorCode::InvalidArgument, "the rules use layers 4-7: give two splatmap_paths.");
        }
    }

    if (auto r = write_bytes(heightmap->path, r16.bytes); !r) return std::unexpected(r.error());
    resp.heightmap = stored_form(heightmap->input, heightmap->path, scene_dir);
    auto write_png = [&](const Output& o, const asset::ImageRgba8& image) -> Result<std::string> {
        auto png = asset::encode_png_rgba8(image);
        if (!png) return std::unexpected(png.error());
        if (auto r = write_bytes(o.path, *png); !r) return std::unexpected(r.error());
        return stored_form(o.input, o.path, scene_dir);
    };
    if (maps) {
        for (usize i = 0; i < splats.size(); ++i) {
            if (i >= maps->splatmaps.size()) break; // a second map is written only when layers 4-7 are used
            auto s = write_png(splats[i], maps->splatmaps[i]);
            if (!s) return std::unexpected(s.error());
            resp.splatmaps.push_back(std::move(*s));
        }
        for (auto [o, image, field_out] : {std::tuple{&albedo, &maps->macro_albedo, &resp.macro_albedo},
                                          std::tuple{&normal, &maps->macro_normal, &resp.macro_normal},
                                          std::tuple{&preview, &maps->preview, &resp.preview}}) {
            if (!o->has_value()) continue;
            auto s = write_png(**o, *image);
            if (!s) return std::unexpected(s.error());
            *field_out = std::move(*s);
        }
    }
    resp.total_ms = ms_since(start);
    return to_json(resp);
}

} // namespace terrain_tools_detail

void register_terrain_tools(IMcpToolRegistry& registry,
                            const McpEngineHooks& hooks,
                            std::function<std::filesystem::path()> scene_dir) {
    using namespace terrain_tools_detail;
    registry.register_tool(
        McpToolInfo{
            .name = "terrain.generate",
            .description =
                "Builds a Terrain heightmap (.r16) from a recipe and optionally its splatmaps, far-field "
                "macro albedo, canopy detail normal and a relief preview (.png). recipe: width, height "
                "(samples, <= 8193), sample_spacing_m, origin [x, z] (= Terrain Transform.position XZ), seed, "
                "base_height_m, ops (in order; world XZ meters): noise {amplitude_m, feature_size_m, octaves, "
                "persistence, lacunarity, ridged 0-1, warp_m, bias (added to the -1..1 noise; 1 keeps it "
                "above the base), center + inner_m / outer_m distance ramp}, "
                "mountain {center or points polyline (a range), radius_m, height_m, ridged, feature_size_m, "
                "warp_m}; noise and mountain take outside (polygons, e.g. the lake) + outside_blend_m to rise "
                "gently from a shore; erode {droplets, erosion, deposition, evaporation, inertia, capacity, max_steps, "
                "radius_m brush}, thermal {iterations, talus_deg}, smooth {iterations, center, radius_m, "
                "falloff_m}, flatten {points polygon or center + radius_m, height_m, falloff_m}, basin (lake) "
                "{points or center + radius_m, height_m = shore level, depth_m, falloff_m}, path {points, "
                "width_m, depth_m, falloff_m}. layers (splat / color rules): layer 0-7, weight, min/max_height_m, "
                "min/max_slope_deg, min/max_distance_m from recipe center, *_blend, flow (-1..1 erosion gullies), "
                "noise, noise_size_m, inside / outside polygons + region_blend_m (paths, clearings), color "
                "(sRGB 0-1, far-field macro), color_noise, bump_m / bump_size_m (canopy relief in the detail "
                "normal, shown at every distance: give metre-scale bumps a min_distance_m); ao_strength / "
                "ao_radius_m / ao_depth_m darken hollows; map_size (0 = min(width, 4096)). Put the returned "
                "heightmap_width / height, sample_spacing_m, height_offset, height_scale and transform_position "
                "into the Terrain entity again after every recipe change; for mountains lower "
                "Terrain.cliff_slope_threshold (e.g. 0.6) to match the rock slope rule. Relative paths are "
                "relative to the loaded scene folder (the working directory when no scene is loaded).",
            .input_schema_json =
                R"({"type":"object","properties":{"recipe":{"type":"object","properties":{"width":{"type":"integer"},"height":{"type":"integer"},"sample_spacing_m":{"type":"number"},"origin":{"type":"array"},"seed":{"type":"integer"},"base_height_m":{"type":"number"},"ops":{"type":"array","items":{"type":"object","properties":{"type":{"type":"string","enum":["noise","mountain","erode","thermal","smooth","flatten","basin","path"]}},"required":["type"]}},"layers":{"type":"array"},"center":{"type":"array"},"map_size":{"type":"integer"},"ao_strength":{"type":"number"},"ao_radius_m":{"type":"number"},"ao_depth_m":{"type":"number"}}},"recipe_path":{"type":"string"},"heightmap_path":{"type":"string"},"splatmap_paths":{"type":"array","items":{"type":"string"},"maxItems":2},"macro_albedo_path":{"type":"string"},"macro_normal_path":{"type":"string"},"preview_path":{"type":"string"},"preview_size":{"type":"integer","default":512},"overwrite":{"type":"boolean","default":false}},"required":["heightmap_path"]})",
        },
        [hooks, scene_dir](std::string_view params_json) -> Result<std::string> {
            if (params_json.size() > kMaxRecipeBytes) {
                return make_error(ErrorCode::InvalidArgument, "terrain.generate request is too large.");
            }
            auto p = parse_params<TerrainGenerateParams>(params_json, "terrain.generate");
            if (!p) return std::unexpected(p.error());
            auto result = generate(hooks, scene_dir(), *p);
            if (result && hooks.on_live_sync) hooks.on_live_sync("terrain.generate", *result);
            return result;
        });
}

} // namespace yr::ai_bridge
