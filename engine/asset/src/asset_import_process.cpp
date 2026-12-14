// Asset importer processing (AssetProcessOptions): leaf alpha (separate alpha maps, BLEND -> MASK,
// cutoff folded into the texture), card / solid geometry steps, wind weights and the processed .glb.

#include "asset_import_internal.hpp"

#include "scene_glb_internal.hpp"
#include "yunreal/asset/image_io.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <map>
#include <set>

namespace yr::asset {

namespace {

namespace fs = std::filesystem;

[[nodiscard]] fs::path path_from_utf8(std::string_view s) {
    return fs::path(std::u8string_view(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

[[nodiscard]] std::string utf8_of(const fs::path& p) {
    const std::u8string u = p.generic_u8string();
    return std::string(reinterpret_cast<const char*>(u.data()), u.size());
}

[[nodiscard]] std::string lower(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

[[nodiscard]] std::string percent_decode(std::string_view uri) {
    std::string out;
    for (usize i = 0; i < uri.size(); ++i) {
        if (uri[i] == '%' && i + 2 < uri.size() && std::isxdigit(static_cast<unsigned char>(uri[i + 1])) &&
            std::isxdigit(static_cast<unsigned char>(uri[i + 2]))) {
            out.push_back(static_cast<char>(std::stoi(std::string(uri.substr(i + 1, 2)), nullptr, 16)));
            i += 2;
        } else {
            out.push_back(uri[i]);
        }
    }
    return out;
}

/// URI-safe form of a relative path prefix (only the characters glTF URIs must escape here).
[[nodiscard]] std::string percent_encode_path(std::string_view s) {
    std::string out;
    for (const char c : s) {
        const auto u = static_cast<unsigned char>(c);
        if (u <= 0x20u || c == '%' || c == '#' || c == '?' || u >= 0x7Fu) {
            out += std::format("%{:02X}", u);
        } else {
            out.push_back(c);
        }
    }
    return out;
}

/// [A-Za-z0-9_-] form of a material name for output file names.
[[nodiscard]] std::string file_token(std::string_view s) {
    std::string out;
    for (const char c : s) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
        out.push_back(ok ? c : '_');
    }
    return out.empty() ? std::string("material") : out;
}

} // namespace

Result<VertexColorMode> parse_vertex_color_mode(std::string_view text) {
    if (text == "keep") return VertexColorMode::Keep;
    if (text == "drop") return VertexColorMode::Drop;
    if (text == "wind_tree") return VertexColorMode::WindTree;
    if (text == "wind_plant") return VertexColorMode::WindPlant;
    return make_error(ErrorCode::InvalidArgument,
                      "vertex_colors must be keep, drop, wind_tree or wind_plant: " + std::string(text));
}

std::vector<std::string> alpha_map_candidates(std::string_view image_uri) {
    const std::string uri(image_uri);
    const usize slash = uri.find_last_of('/');
    const std::string dir = slash == std::string::npos ? std::string() : uri.substr(0, slash + 1);
    const std::string file = uri.substr(dir.size());
    const usize dot = file.find_last_of('.');
    const std::string stem = dot == std::string::npos ? file : file.substr(0, dot);
    const std::string ext = dot == std::string::npos ? std::string() : file.substr(dot);
    const std::string lstem = lower(stem);
    std::vector<std::string> out;
    const auto add = [&](const std::string& s) {
        for (const std::string e : {std::string(".png"), lower(ext), std::string(".jpg")}) {
            if (e.empty()) {
                continue;
            }
            std::string c = dir + s + e;
            if (c != uri && std::ranges::find(out, c) == out.end()) {
                out.push_back(std::move(c));
            }
        }
    };
    // Color token as a whole `_token_` / `_token` word, replaced by an alpha token.
    for (const std::string_view token : {"diffuse", "diff", "basecolor", "base_color", "albedo", "color", "col"}) {
        for (usize at = lstem.find(token); at != std::string::npos; at = lstem.find(token, at + 1)) {
            const usize end = at + token.size();
            const bool starts = at > 0 && (lstem[at - 1] == '_' || lstem[at - 1] == '-');
            const bool ends = end == lstem.size() || lstem[end] == '_' || lstem[end] == '-' || lstem[end] == '.';
            if (!starts || !ends) {
                continue;
            }
            for (const std::string_view alpha : {"alpha", "opacity"}) {
                add(stem.substr(0, at) + std::string(alpha) + stem.substr(end));
            }
        }
    }
    add(stem + "_alpha");
    add(stem + "_opacity");
    return out;
}

namespace import_detail {

namespace {

/// Base color image of a material texture field (file URI relative to `source_dir`, or an
/// embedded `glb://` key).
[[nodiscard]] Result<ImageRgba8> load_texture(const SceneAsset& scene, const std::string& uri, const fs::path& source_dir) {
    if (uri.starts_with("glb://")) {
        const auto it = std::ranges::find(scene.embedded_images, uri, &EmbeddedImage::name);
        if (it == scene.embedded_images.end()) {
            return make_error(ErrorCode::NotFound, "embedded image missing: " + uri);
        }
        return load_image_rgba8_from_memory(it->bytes);
    }
    return load_image_rgba8(utf8_of(source_dir / path_from_utf8(percent_decode(uri))));
}

/// Alpha of `map` (its alpha channel when it has one, else its red / gray channel) resized to `base`.
void merge_alpha(ImageRgba8& base, const ImageRgba8& map) {
    bool has_alpha = false;
    for (usize i = 3; i < map.pixels.size(); i += 4) {
        has_alpha = has_alpha || map.pixels[i] != 255u;
    }
    const ImageRgba8 sized = map.width == base.width && map.height == base.height
                                 ? map
                                 : resize_rgba8(map, base.width, base.height);
    for (usize i = 0; i + 3 < base.pixels.size(); i += 4) {
        base.pixels[i + 3] = sized.pixels[i + (has_alpha ? 3u : 0u)];
    }
}

/// Folds `cutoff` into the alpha so it lands on 0.5, the cutoff the mip coverage preservation and
/// the foliage alpha-to-coverage test assume; 0 and 1 stay put, the ramp is piecewise linear.
void fold_cutoff(ImageRgba8& image, f32 cutoff) {
    if (cutoff == 0.5f) {
        return;
    }
    for (usize i = 3; i < image.pixels.size(); i += 4) {
        const f32 a = image.pixels[i] / 255.0f;
        const f32 m = a < cutoff ? 0.5f * a / cutoff : 0.5f + 0.5f * (a - cutoff) / (1.0f - cutoff);
        image.pixels[i] = static_cast<u8>(std::lround(std::clamp(m, 0.0f, 1.0f) * 255.0f));
    }
}

[[nodiscard]] Result<void> validate(const AssetProcessOptions& o) {
    const auto unit = [](f32 v) { return std::isfinite(v) && v > 0.0f && v <= 1.0f; };
    if (!unit(o.card_keep_ratio)) {
        return make_error(ErrorCode::InvalidArgument, "card_keep_ratio must be in (0, 1]");
    }
    if (!unit(o.simplify_ratio)) {
        return make_error(ErrorCode::InvalidArgument, "simplify_ratio must be in (0, 1]");
    }
    if (!std::isfinite(o.card_grow) || o.card_grow < 0.0f || o.card_grow > 10.0f) {
        return make_error(ErrorCode::InvalidArgument, "card_grow must be 0 (auto) or in (0, 10]");
    }
    if (!std::isfinite(o.alpha_cutoff) || o.alpha_cutoff <= 0.0f || o.alpha_cutoff >= 1.0f) {
        return make_error(ErrorCode::InvalidArgument, "alpha_cutoff must be in (0, 1)");
    }
    return {};
}

} // namespace

bool process_requested(const AssetProcessOptions& o) noexcept {
    return !o.include_nodes.empty() || o.card_keep_ratio < 1.0f || o.card_target_count > 0 || o.simplify_ratio < 1.0f ||
           !o.exclude_materials.empty() || o.vertex_colors != VertexColorMode::Keep || o.alpha_to_mask ||
           !o.alpha_maps.empty() || o.auto_alpha_maps || !o.material_alpha_modes.empty() ||
           !o.material_uv_transforms.empty();
}

Result<std::vector<OutputFile>> process_scene(SceneAsset& scene, const AssetImportOptions& opts,
                                              const std::string& name, const fs::path& source_dir,
                                              const fs::path& output_dir, AssetImportReport& report) {
    const AssetProcessOptions& po = opts.process;
    if (auto v = validate(po); !v) {
        return std::unexpected(v.error());
    }
    std::vector<OutputFile> files;
    std::set<std::string> output_uris; // texture fields that already name a file in output_dir
    const auto find_material = [&](const std::string& m) {
        return std::ranges::any_of(scene.materials, [&](const MaterialAsset& x) { return x.name == m; });
    };
    // 0. Node selection: other placements go, and meshes no placement uses are emptied.
    if (!po.include_nodes.empty()) {
        for (const std::string& n : po.include_nodes) {
            if (std::ranges::find(scene.instances, n, &MeshInstance::node_name) == scene.instances.end()) {
                report.warnings.push_back("include_nodes: no node named '" + n + "'");
            }
        }
        std::erase_if(scene.instances, [&](const MeshInstance& i) {
            return std::ranges::find(po.include_nodes, i.node_name) == po.include_nodes.end();
        });
        if (scene.instances.empty()) {
            return make_error(ErrorCode::InvalidArgument, "include_nodes matches no node of the glTF");
        }
        for (u32 mi = 0; mi < scene.meshes.size(); ++mi) {
            if (std::ranges::find(scene.instances, mi, &MeshInstance::mesh_index) == scene.instances.end()) {
                scene.meshes[mi].indices.clear();
                scene.meshes[mi].submeshes.clear();
            }
        }
    }
    for (const auto* list : {&po.card_materials, &po.exclude_materials}) {
        for (const std::string& m : *list) {
            if (!find_material(m)) {
                report.warnings.push_back("no material named '" + m + "'");
            }
        }
    }
    for (const auto& [m, path] : po.alpha_maps) {
        if (!find_material(m)) {
            report.warnings.push_back("alpha_maps: no material named '" + m + "'");
        }
    }

    // 1. Leaf alpha: separate alpha maps merged into RGBA, BLEND -> MASK, cutoff folded to 0.5.
    for (MaterialAsset& mat : scene.materials) {
        fs::path alpha_path;
        if (const auto it = po.alpha_maps.find(mat.name); it != po.alpha_maps.end()) {
            alpha_path = source_dir / path_from_utf8(it->second);
        } else if (po.auto_alpha_maps && !mat.base_color_texture.empty() && !mat.base_color_texture.starts_with("glb://")) {
            for (const std::string& c : alpha_map_candidates(percent_decode(mat.base_color_texture))) {
                std::error_code ec;
                if (fs::is_regular_file(source_dir / path_from_utf8(c), ec)) {
                    alpha_path = source_dir / path_from_utf8(c);
                    break;
                }
            }
        }
        const bool to_mask = !alpha_path.empty() || (po.alpha_to_mask && mat.transparent && mat.transmission <= 0.0f);
        if (!to_mask) {
            continue;
        }
        const bool rewrite = !alpha_path.empty() || (po.alpha_cutoff != 0.5f && !mat.base_color_texture.empty());
        if (rewrite) {
            ImageRgba8 image;
            if (!mat.base_color_texture.empty()) {
                auto base = load_texture(scene, mat.base_color_texture, source_dir);
                if (!base) {
                    return std::unexpected(base.error());
                }
                image = std::move(*base);
            }
            if (!alpha_path.empty()) {
                auto map = load_image_rgba8(utf8_of(alpha_path));
                if (!map) {
                    return make_error(ErrorCode::NotFound, "cannot load alpha map for material '" + mat.name + "'",
                                      utf8_of(alpha_path));
                }
                if (image.pixels.empty()) { // no base texture: white, the factor colours it
                    image = {.width = map->width, .height = map->height,
                             .pixels = std::vector<u8>(map->pixels.size(), u8{255})};
                }
                merge_alpha(image, *map);
                ++report.alpha_maps_merged;
            }
            fold_cutoff(image, po.alpha_cutoff);
            auto png = encode_png_rgba8(image);
            if (!png) {
                return std::unexpected(png.error());
            }
            std::string file = name + "_" + file_token(mat.name) + "_basecolor.png";
            while (output_uris.contains(file)) {
                file.insert(file.size() - 4, "_");
            }
            files.push_back({.name = file, .bytes = std::move(*png)});
            output_uris.insert(file);
            mat.base_color_texture = file;
        } else if (mat.base_color_texture.empty() && mat.base_color_factor[3] >= 1.0f) {
            report.warnings.push_back("material '" + mat.name + "' has no alpha source; MASK makes it fully opaque");
        }
        mat.transparent = false;
        mat.alpha_cutoff = rewrite ? 0.5f : po.alpha_cutoff;
        ++report.materials_made_mask;
        if (!rewrite && po.alpha_cutoff != 0.5f) {
            report.warnings.push_back("material '" + mat.name + "': cutoff kept as is (no base texture to fold it into)");
        }
    }

    // 1b. Explicit alpha modes and UV transforms (before geometry: cards are told by their MASK).
    if (auto r = apply_material_overrides(scene, po, report); !r) {
        return std::unexpected(r.error());
    }

    // 2. Geometry: excluded materials, card thinning, solid simplification, wind weights.
    const auto material_name = [&](i32 i) -> const std::string* {
        return i >= 0 && static_cast<usize>(i) < scene.materials.size() ? &scene.materials[static_cast<usize>(i)].name
                                                                         : nullptr;
    };
    const auto flags = [&](auto pred) {
        SubmeshFlags out(scene.meshes.size());
        for (usize mi = 0; mi < scene.meshes.size(); ++mi) {
            for (const SubMesh& s : scene.meshes[mi].submeshes) {
                out[mi].push_back(pred(s));
            }
        }
        return out;
    };
    if (!po.exclude_materials.empty()) {
        drop_submeshes(scene, flags([&](const SubMesh& s) {
                           const std::string* n = material_name(s.material_index);
                           return n != nullptr && std::ranges::find(po.exclude_materials, *n) != po.exclude_materials.end();
                       }));
    }
    const auto card_flags = [&] {
        return flags([&](const SubMesh& s) {
            const std::string* n = material_name(s.material_index);
            if (!po.card_materials.empty()) {
                return n != nullptr && std::ranges::find(po.card_materials, *n) != po.card_materials.end();
            }
            return n != nullptr && scene.materials[static_cast<usize>(s.material_index)].alpha_cutoff > 0.0f;
        });
    };
    if (po.card_keep_ratio < 1.0f || po.card_target_count > 0) {
        thin_cards(scene, card_flags(), po, report);
        if (report.cards_before == 0) {
            report.warnings.push_back("card thinning found no card primitives (set card_materials or alpha maps)");
        }
    }
    if (po.simplify_ratio < 1.0f) {
        simplify_solids(scene, card_flags(), po.simplify_ratio, report);
    }
    write_vertex_colors(scene, card_flags(), po.vertex_colors, po.card_seed);
    if (opts.align_bottom_pivot) {
        // Base to the origin (a translation in front of every placement): trunk at (0, 0, 0).
        const ModelFrame f = model_frame(scene);
        for (MeshInstance& inst : scene.instances) {
            inst.world[12] -= f.base_x;
            inst.world[13] -= f.base_y;
            inst.world[14] -= f.base_z;
        }
    }
    for (MeshAsset& mesh : scene.meshes) {
        if (mesh.indices.empty()) {
            mesh.vertices.clear();
            mesh.colors.clear();
            mesh.meshlets.clear();
            continue;
        }
        if (auto r = optimize_and_build_meshlets(mesh); !r) { // drops vertices no triangle uses
            return std::unexpected(r.error());
        }
        report.processed_triangle_count += mesh.indices.size() / 3u;
    }

    // 3. Texture URIs relative to output_dir; embedded images become files next to the .glb.
    std::error_code ec;
    const fs::path rel_dir = fs::absolute(source_dir, ec).lexically_normal().lexically_relative(
        fs::absolute(output_dir, ec).lexically_normal());
    if (rel_dir.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          "output_dir must be on the same volume as the source glTF to reference its textures");
    }
    const std::string prefix = rel_dir == fs::path(".") ? std::string() : percent_encode_path(utf8_of(rel_dir)) + "/";
    std::map<std::string, std::string> embedded_files;
    for (MaterialAsset& mat : scene.materials) {
        for (std::string* uri : {&mat.base_color_texture, &mat.normal_texture, &mat.metallic_roughness_texture,
                                 &mat.emissive_texture, &mat.occlusion_texture}) {
            if (uri->empty() || output_uris.contains(*uri)) {
                continue;
            }
            if (uri->starts_with("glb://")) {
                auto [it, inserted] = embedded_files.emplace(*uri, std::string());
                if (inserted) {
                    const auto img = std::ranges::find(scene.embedded_images, *uri, &EmbeddedImage::name);
                    if (img == scene.embedded_images.end()) {
                        return make_error(ErrorCode::NotFound, "embedded image missing: " + *uri);
                    }
                    const bool png = img->bytes.size() > 4 && img->bytes[0] == 0x89u && img->bytes[1] == 'P';
                    it->second = std::format("{}_image{}.{}", name, embedded_files.size() - 1, png ? "png" : "jpg");
                    files.push_back({.name = it->second, .bytes = img->bytes});
                }
                *uri = it->second;
                continue;
            }
            *uri = prefix + *uri;
        }
    }

    // 4. The processed mesh (last file: the prefab references it).
    auto glb = write_scene_glb(scene, 1ull << 31u);
    if (!glb) {
        return std::unexpected(glb.error());
    }
    report.processed_mesh_path = name + ".processed.glb";
    files.push_back({.name = report.processed_mesh_path, .bytes = std::move(*glb)});
    return files;
}

} // namespace import_detail

} // namespace yr::asset
