// asset.import: copies textures, environment maps and glTF models into the project.

#include "mcp_asset_internal.hpp"

#include "yunreal/asset/asset_importer.hpp"
#include "yunreal/asset/mesh_loader.hpp"

#include <array>
#include <ostream>
#include <set>

namespace yr::ai_bridge::asset_tools_detail {

namespace {

struct PlannedFile {
    fs::path target;
    std::string bytes;
};

/// Removes the files created by a failed import.
struct CreatedFiles {
    std::vector<fs::path> paths;
    bool keep = false;
    ~CreatedFiles() {
        if (!keep) {
            for (const auto& p : paths) {
                std::error_code ec;
                fs::remove(p, ec);
            }
        }
    }
};

} // namespace

[[nodiscard]] Result<std::string> import_asset(const McpEngineHooks& hooks,
                                               const fs::path& scene_dir,
                                               const ImportParams& p) {
    const bool inline_data = !p.data_base64.empty();
    if (inline_data == !p.source_path.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          "asset.import needs exactly one of source_path or data_base64.");
    }
    if (p.dest_dir.empty()) {
        return make_error(ErrorCode::InvalidArgument, "dest_dir is required.");
    }
    const std::string name = !p.file_name.empty() ? p.file_name
                                                  : to_utf8(from_utf8(p.source_path).filename());
    if (!is_safe_file_name(name)) {
        return make_error(ErrorCode::InvalidArgument,
                          "file_name must use [A-Za-z0-9_.-] without a leading '.': " + name);
    }
    const bool texture = has_suffix(from_utf8(name), kTextureSuffixes);
    const bool environment = has_suffix(from_utf8(name), {".hdr"});
    const bool model = has_suffix(from_utf8(name), {".gltf", ".glb"});
    if (!texture && !environment && !model) {
        return make_error(ErrorCode::InvalidArgument,
                          "Only .png/.jpg/.jpeg/.tga/.bmp/.dds/.hdr/.gltf/.glb can be imported: " + name);
    }
    if (inline_data && !texture) {
        return make_error(ErrorCode::InvalidArgument, "data_base64 imports textures only.");
    }
    asset::AssetProcessOptions process;
    if (p.process) {
        if (!model || !p.generate_prefab) {
            return make_error(ErrorCode::InvalidArgument,
                              "process applies to .gltf/.glb imports with generate_prefab.");
        }
        auto mode = asset::parse_vertex_color_mode(p.process->vertex_colors);
        if (!mode) {
            return std::unexpected(mode.error());
        }
        const ImportProcessParams& q = *p.process;
        process = {.include_nodes = q.include_nodes, .card_keep_ratio = q.card_keep_ratio, .card_target_count = q.card_target_count,
                   .card_grow = q.card_grow, .card_seed = q.card_seed, .card_materials = q.card_materials,
                   .simplify_ratio = q.simplify_ratio, .exclude_materials = q.exclude_materials,
                   .vertex_colors = *mode, .alpha_to_mask = q.alpha_to_mask, .alpha_cutoff = q.alpha_cutoff,
                   .alpha_maps = q.alpha_maps, .auto_alpha_maps = q.auto_alpha_maps,
                   .material_alpha_modes = q.material_alpha_modes, .material_uv_transforms = {}};
        for (const auto& [material, t] : q.material_uv_transforms) {
            process.material_uv_transforms[material] = {
                .offset = {static_cast<f32>(t.offset[0]), static_cast<f32>(t.offset[1])},
                .scale = {static_cast<f32>(t.scale[0]), static_cast<f32>(t.scale[1])},
                .rotation = static_cast<f32>(t.rotation)};
        }
    }

    auto dest = tool_paths::confine(hooks, from_utf8(p.dest_dir), scene_dir, base_dir(scene_dir));
    if (!dest) {
        return std::unexpected(dest.error());
    }
    // Every target is re-checked inside dest, so a link inside it cannot redirect a write.
    const std::array<fs::path, 1> dest_root{*dest};

    std::vector<PlannedFile> plan;
    std::uintmax_t planned_bytes = 0;
    const auto add = [&](const fs::path& relative, std::string bytes) -> Result<void> {
        auto target = validate_path_within_roots(relative, dest_root);
        if (!target) {
            return std::unexpected(target.error());
        }
        if (*target != (*dest / relative).lexically_normal()) {
            return make_error(ErrorCode::InvalidArgument,
                              "Import target is a link: " + to_utf8(relative));
        }
        planned_bytes += bytes.size();
        if (planned_bytes > kMaxImportBytes) {
            return make_error(ErrorCode::InvalidArgument, "The import is too large in total.");
        }
        plan.push_back({.target = std::move(*target), .bytes = std::move(bytes)});
        return {};
    };

    if (inline_data) {
        auto bytes = decode_base64(p.data_base64, kMaxAssetBytes);
        if (!bytes) {
            return std::unexpected(bytes.error());
        }
        if (auto r = add(from_utf8(name), std::move(*bytes)); !r) {
            return std::unexpected(r.error());
        }
    } else {
        auto source = checked_path(
            hooks, scene_dir, p.source_path,
            {".png", ".jpg", ".jpeg", ".tga", ".bmp", ".dds", ".hdr", ".gltf", ".glb"}, "source_path");
        if (!source) {
            return std::unexpected(source.error());
        }
        if (to_utf8(source->extension()) != to_utf8(from_utf8(name).extension())) {
            return make_error(ErrorCode::InvalidArgument,
                              "file_name must keep the source extension.");
        }
        auto bytes = read_file(*source);
        if (!bytes) {
            return std::unexpected(bytes.error());
        }
        if (model) {
            auto uris = gltf_uris(*bytes, has_suffix(*source, {".glb"}));
            if (!uris) {
                return std::unexpected(uris.error());
            }
            const std::array<fs::path, 1> source_root{source->parent_path()};
            std::set<fs::path> seen; // a URI listed many times is read once
            const auto copy_dependency = [&](const std::string& decoded, std::string_view what,
                                             std::initializer_list<std::string_view> suffixes) -> Result<void> {
                const fs::path rel = from_utf8(decoded).lexically_normal();
                if (decoded.find(':') != std::string::npos || rel.has_root_directory() ||
                    rel.empty() || *rel.begin() == ".." || !has_suffix(rel, suffixes)) {
                    return make_error(ErrorCode::InvalidArgument,
                                      std::string(what) + " is outside the glTF folder or of an unsupported type: " +
                                          decoded);
                }
                if (!seen.insert(rel).second) {
                    return {};
                }
                auto dep = validate_path_within_roots(rel, source_root);
                if (!dep) {
                    return std::unexpected(dep.error());
                }
                auto dep_bytes = read_file(*dep);
                if (!dep_bytes) {
                    return std::unexpected(dep_bytes.error());
                }
                return add(rel, std::move(*dep_bytes));
            };
            for (const std::string& uri : *uris) {
                if (auto r = copy_dependency(percent_decode(uri), "glTF reference",
                                             {".bin", ".png", ".jpg", ".jpeg"});
                    !r) {
                    return std::unexpected(r.error());
                }
            }
            // Separate alpha maps travel with the model: named ones, then siblings of its images.
            for (const auto& [material, path] : process.alpha_maps) {
                if (auto r = copy_dependency(path, "alpha map of '" + material + "'", {".png", ".jpg", ".jpeg"}); !r) {
                    return std::unexpected(r.error());
                }
            }
            if (process.auto_alpha_maps) {
                for (const std::string& uri : *uris) {
                    if (!has_suffix(from_utf8(percent_decode(uri)), {".png", ".jpg", ".jpeg"})) {
                        continue;
                    }
                    for (const std::string& c : asset::alpha_map_candidates(percent_decode(uri))) {
                        std::error_code ec;
                        const fs::path rel = from_utf8(c).lexically_normal();
                        if (rel.empty() || *rel.begin() == ".." ||
                            !fs::is_regular_file(source->parent_path() / rel, ec)) {
                            continue;
                        }
                        if (auto r = copy_dependency(c, "alpha map", {".png", ".jpg", ".jpeg"}); !r) {
                            return std::unexpected(r.error());
                        }
                        break;
                    }
                }
            }
        }
        if (auto r = add(from_utf8(name), std::move(*bytes)); !r) {
            return std::unexpected(r.error());
        }
    }

    const PlannedFile& main_file = plan.back();
    if (texture) {
        if (auto r = check_texture(main_file.bytes, name); !r) {
            return std::unexpected(r.error());
        }
    } else if (environment && !main_file.bytes.starts_with("#?")) {
        return make_error(ErrorCode::InvalidArgument, "Not a Radiance .hdr file: " + name);
    }

    // Never replaces a different file: cached GPU assets and hand-edited files stay valid.
    std::vector<const PlannedFile*> to_write;
    for (const auto& file : plan) {
        std::error_code ec;
        if (!fs::exists(file.target, ec)) {
            to_write.push_back(&file);
            continue;
        }
        const auto existing = read_file(file.target);
        if (!existing || *existing != file.bytes) {
            return make_error(ErrorCode::AlreadyExists,
                              "A different file already exists (choose another file_name or "
                              "dest_dir): " + to_utf8(file.target));
        }
    }

    CreatedFiles created;
    ImportResponse resp{.kind = texture ? "texture" : (model ? "model" : "environment")};
    for (const PlannedFile* file : to_write) {
        std::error_code ec;
        fs::create_directories(file->target.parent_path(), ec);
        if (ec) {
            return make_error(ErrorCode::IoError,
                              "Failed to create folder for: " + to_utf8(file->target), ec.message());
        }
        if (auto r = write_file_atomic(file->target,
                                       [&](std::ostream& out) {
                                           out.write(file->bytes.data(),
                                                     static_cast<std::streamsize>(file->bytes.size()));
                                       });
            !r) {
            return std::unexpected(r.error());
        }
        created.paths.push_back(file->target);
        resp.written.push_back(scene_relative(file->target, scene_dir));
    }
    resp.path = scene_relative(main_file.target, scene_dir);

    if (model) {
        const std::string target_utf8 = to_utf8(main_file.target);
        auto loaded = asset::load_gltf_scene(target_utf8);
        if (!loaded) {
            return std::unexpected(loaded.error());
        }
        resp.mesh_count = static_cast<u32>(loaded->meshes.size());
        for (const auto& mesh : loaded->meshes) {
            resp.triangle_count += mesh.indices.size() / 3;
        }
        resp.uv_tangent_primitives = loaded->uv_tangent_primitives;
        resp.texture_transform_primitives = loaded->texture_transform_primitives;
        resp.warnings = loaded->warnings;
        if (p.generate_prefab) {
            const std::string stem = to_utf8(main_file.target.stem());
            const fs::path prefab = *dest / from_utf8(stem + ".yun.prefab.json");
            std::error_code ec;
            if (!fs::exists(prefab, ec)) { // an existing (possibly edited) prefab is kept
                auto report = asset::import_gltf_asset(
                    {.source_gltf_path = target_utf8,
                     .output_dir = to_utf8(*dest),
                     .prefab_name = stem,
                     .target_height_meters = p.target_height_meters,
                     .process = process});
                if (!report) {
                    return std::unexpected(report.error());
                }
                if (!report->processed_mesh_path.empty()) {
                    resp.processed_mesh_path = scene_relative(*dest / from_utf8(report->processed_mesh_path), scene_dir);
                    for (const std::string& f : report->written_files) {
                        if (!f.ends_with(".yun.prefab.json") && f != "import_report.json") {
                            resp.written.push_back(scene_relative(*dest / from_utf8(f), scene_dir));
                        }
                    }
                }
                resp.processed_triangle_count = report->processed_triangle_count;
                resp.cards_before = report->cards_before;
                resp.cards_after = report->cards_after;
                resp.alpha_maps_merged = report->alpha_maps_merged;
                resp.materials_made_mask = report->materials_made_mask;
                resp.warnings = report->warnings;
            } else if (p.process) {
                resp.warnings.push_back("the prefab already exists: kept as is and nothing was processed "
                                        "(choose another file_name or dest_dir to process again)");
            }
            resp.prefab_path = scene_relative(prefab, scene_dir);
        }
    }
    created.keep = true;
    return to_json(resp);
}

} // namespace yr::ai_bridge::asset_tools_detail
