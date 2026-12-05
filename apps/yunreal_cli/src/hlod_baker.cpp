// ECR-G09 offline HLOD baker (see hlod_baker.hpp). Per cell: every visible MeshRenderer's glTF
// instances are flattened into world space (minus the partition origin, where the runtime places
// the proxy), each distinct (base color texture, factor, cutoff) becomes one atlas tile, the triangle
// soup is welded and simplified with meshoptimizer, and the result is written as a GLB with one
// primitive sampling one atlas whose mip chain the baker writes itself (`.mips<N>.png`).
#include "hlod_baker.hpp"

#include "yunreal/asset/image_io.hpp"
#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/ecs/transform_math.hpp"
#include "yunreal/ecs/world.hpp"

#include <glaze/glaze.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <meshoptimizer.h>

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <fstream>
#include <iterator>
#include <map>
#include <utility>

namespace yr::cli {

namespace hlod_json { // named: Glaze cannot reflect internal-linkage types
struct ManifestEntry {
    std::array<i32, 2> cell{0, 0};
    std::string hlod_mesh;
};
struct Manifest {
    std::vector<ManifestEntry> cells;
};
} // namespace hlod_json

namespace {

namespace fs = std::filesystem;

using hlod_detail::BakeVertex;

struct TileKey {
    std::string texture; ///< resolved file path or `glb://` embedded key
    std::array<f32, 4> factor{};
    f32 cutoff = 0.0f; ///< alpha test threshold baked into the tile; 0 = opaque
    bool operator==(const TileKey&) const = default;
};

struct Bake {
    fs::path scene_dir;
    const HlodBakeOptions* opt = nullptr;
    std::array<f32, 3> origin{};
    std::map<std::string, asset::SceneAsset> models;   // resolved path -> parsed glTF
    std::map<std::string, asset::ImageRgba8> images;   // texture key -> decoded image
    std::map<std::string, std::array<f64, 2>> mr_means; // metallic-roughness texture key -> mr_mean
    std::vector<std::string> warnings;
};

/// Per-tile material totals, weighted by triangle count.
struct TileMat {
    f64 tris = 0.0, metallic = 0.0, roughness = 0.0;
    bool double_sided = false;
};

struct CellOut {
    HlodCellReport report;
    std::vector<u8> glb;
    std::vector<std::pair<std::string, asset::ImageRgba8>> images; ///< file name -> page image
};

[[nodiscard]] std::string to_utf8(const fs::path& p) {
    const auto s = p.generic_u8string();
    return {reinterpret_cast<const char*>(s.data()), s.size()};
}

[[nodiscard]] fs::path from_utf8(std::string_view s) {
    return fs::path(std::u8string_view(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

[[nodiscard]] std::string read_text(const fs::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>()};
}

/// Same lookup order as the runtime: absolute, scene dir, scene dir's parent.
[[nodiscard]] fs::path resolve_asset(const fs::path& scene_dir, const std::string& key) {
    const fs::path rel = from_utf8(key);
    std::error_code ec;
    for (const fs::path& c : {rel.is_absolute() ? rel : scene_dir / rel, scene_dir.parent_path() / rel}) {
        if (fs::is_regular_file(c, ec)) return c.lexically_normal();
    }
    return {};
}

[[nodiscard]] std::string texture_key(const asset::SceneAsset& model, const std::string& uri) {
    if (uri.starts_with("glb://")) return uri;
    return to_utf8((from_utf8(model.source_path).parent_path() / from_utf8(uri)).lexically_normal());
}

[[nodiscard]] Result<const asset::ImageRgba8*> load_texture(Bake& b, const asset::SceneAsset& model,
                                                           const std::string& uri, std::string& key) {
    key = texture_key(model, uri);
    if (const auto it = b.images.find(key); it != b.images.end()) return &it->second;
    Result<asset::ImageRgba8> img = make_error(ErrorCode::NotFound, "missing texture " + key);
    if (uri.starts_with("glb://")) {
        const auto it = std::ranges::find(model.embedded_images, uri, &asset::EmbeddedImage::name);
        if (it != model.embedded_images.end()) img = asset::load_image_rgba8_from_memory(it->bytes);
    } else {
        img = asset::load_image_rgba8(key);
    }
    if (!img || img->width == 0 || img->height == 0) {
        return make_error(ErrorCode::NotFound, "texture not loadable: " + key, img ? "" : describe(img.error()));
    }
    return &b.images.emplace(key, std::move(*img)).first->second;
}

[[nodiscard]] bool finite(const BakeVertex& v) {
    return std::ranges::all_of(v.p, [](f32 f) { return std::isfinite(f); }) &&
           std::ranges::all_of(v.n, [](f32 f) { return std::isfinite(f); }) &&
           std::ranges::all_of(v.uv, [](f32 f) { return std::isfinite(f); });
}

/// Mean (metallic, roughness) of a glTF metallic-roughness texture (B, G), computed once per
/// texture. 1 (the factors alone) when there is none, or with a warning when it cannot be loaded:
/// the proxy only needs an average, so a missing MR map never fails the bake.
[[nodiscard]] std::array<f64, 2> mr_mean(Bake& b, const asset::SceneAsset& model, const asset::MaterialAsset& mat) {
    if (mat.metallic_roughness_texture.empty()) return {1.0, 1.0};
    const std::string key = texture_key(model, mat.metallic_roughness_texture);
    if (const auto it = b.mr_means.find(key); it != b.mr_means.end()) return it->second;
    std::array<f64, 2> mean{1.0, 1.0};
    std::string loaded_key;
    if (auto img = load_texture(b, model, mat.metallic_roughness_texture, loaded_key)) {
        std::array<f64, 2> sum{};
        for (usize i = 0; i < (*img)->pixels.size(); i += 4) {
            sum[0] += (*img)->pixels[i + 2];
            sum[1] += (*img)->pixels[i + 1];
        }
        const f64 n = 255.0 * static_cast<f64>((*img)->pixels.size() / 4);
        mean = {sum[0] / n, sum[1] / n};
    } else {
        b.warnings.push_back("metallic-roughness texture ignored (factors only): " + describe(img.error()));
    }
    return b.mr_means.emplace(key, mean).first->second;
}

[[nodiscard]] Result<CellOut> bake_cell(Bake& b, std::array<i32, 2> coord, const fs::path& file) {
    const std::string where = "cell (" + std::to_string(coord[0]) + ", " + std::to_string(coord[1]) + ")";
    auto doc = ecs::parse_scene_document(read_text(file));
    if (!doc) return make_error(ErrorCode::ParseError, where + ": " + describe(doc.error()));
    ecs::World world;
    auto entities = ecs::instantiate_scene_document(world, *doc);
    if (!entities) return make_error(ErrorCode::ParseError, where + ": " + describe(entities.error()));

    std::vector<BakeVertex> soup;
    std::vector<u32> tri_tile;
    std::vector<TileKey> tiles;
    std::vector<TileMat> tile_mats;
    for (const flecs::entity e : *entities) {
        if (!e.has<ecs::MeshRenderer>() || e.has(flecs::Prefab)) continue;
        const auto& mr = e.get<ecs::MeshRenderer>();
        if (!mr.visible) continue;
        const std::string what = where + " entity '" + std::string(e.name().c_str()) + "'";
        if (mr.mesh.empty() || mr.mesh.starts_with("procedural://")) {
            return make_error(ErrorCode::InvalidArgument, what + ": procedural mesh has no base color texture");
        }
        const fs::path mp = resolve_asset(b.scene_dir, mr.mesh);
        if (mp.empty()) return make_error(ErrorCode::NotFound, what + ": mesh not found: " + mr.mesh);
        auto mit = b.models.find(to_utf8(mp));
        if (mit == b.models.end()) {
            auto loaded = asset::load_gltf_scene(to_utf8(mp));
            if (!loaded) return make_error(ErrorCode::ParseError, what + ": " + describe(loaded.error()));
            mit = b.models.emplace(to_utf8(mp), std::move(*loaded)).first;
        }
        const asset::SceneAsset& model = mit->second;
        const Mat4 entity_world = ecs::world_matrix(e);
        for (const asset::MeshInstance& inst : model.instances) {
            const asset::MeshAsset& mesh = model.meshes[inst.mesh_index];
            Mat4 m = entity_world * glm::make_mat4(inst.world.data());
            m = glm::translate(Mat4(1.0f), -Vec3(b.origin[0], b.origin[1], b.origin[2])) * m;
            const f32 det = glm::determinant(glm::mat3(m));
            if (!std::isfinite(det)) {
                return make_error(ErrorCode::InvalidArgument, what + ": non-finite transform");
            }
            if (det == 0.0f) continue; // zero scale: draws nothing at runtime, and has no normal matrix
            const glm::mat3 nm = glm::transpose(glm::inverse(glm::mat3(m)));
            // A mirroring transform reverses the winding: swap two corners to keep front faces.
            const std::array<u32, 3> corner = det < 0.0f ? std::array<u32, 3>{0, 2, 1} : std::array<u32, 3>{0, 1, 2};
            for (const asset::SubMesh& sub : mesh.submeshes) {
                const auto mi = static_cast<usize>(sub.material_index);
                if (sub.material_index < 0 || mi >= model.materials.size() ||
                    model.materials[mi].base_color_texture.empty()) {
                    return make_error(ErrorCode::InvalidArgument,
                                      what + ": material without base color texture in " + mr.mesh);
                }
                const asset::MaterialAsset& mat = model.materials[mi];
                std::string tex_key;
                auto img = load_texture(b, model, mat.base_color_texture, tex_key);
                if (!img) return make_error(img.error().code, what + ": " + describe(img.error()));
                const std::array<f64, 2> mr_tex = mr_mean(b, model, mat);
                // BLEND has no cutoff: the proxy is alpha-tested at the glTF default 0.5.
                const f32 cutoff = mat.alpha_cutoff > 0.0f ? mat.alpha_cutoff : mat.transparent ? 0.5f : 0.0f;
                const TileKey key{.texture = tex_key, .factor = mat.base_color_factor, .cutoff = cutoff};
                auto tit = std::ranges::find(tiles, key);
                if (tit == tiles.end()) {
                    tit = tiles.insert(tiles.end(), key);
                    tile_mats.emplace_back();
                }
                const auto tile = static_cast<u32>(tit - tiles.begin());
                const u32 tris = sub.index_count / 3;
                if (soup.size() + static_cast<u64>(tris) * 3 >= 0xFFFFFFFFull) { // welded with u32 indices
                    return make_error(ErrorCode::InvalidArgument, where + ": too many triangles for one HLOD mesh");
                }
                TileMat& tm = tile_mats[tile];
                tm.tris += tris;
                tm.metallic += static_cast<f64>(mat.metallic_factor) * mr_tex[0] * tris;
                tm.roughness += static_cast<f64>(mat.roughness_factor) * mr_tex[1] * tris;
                tm.double_sided |= mat.double_sided;
                for (u32 t = 0; t < tris; ++t) {
                    std::array<BakeVertex, 3> tri{};
                    for (u32 k = 0; k < 3; ++k) {
                        const asset::Vertex& src = mesh.vertices[mesh.indices[sub.first_index + t * 3 + corner[k]]];
                        const Vec3 p = Vec3(m * glm::vec4(src.position[0], src.position[1], src.position[2], 1.0f));
                        const Vec3 n = glm::normalize(nm * Vec3(src.normal[0], src.normal[1], src.normal[2]));
                        tri[k] = {.p = {p.x, p.y, p.z}, .n = {n.x, n.y, n.z}, .uv = src.uv0};
                        if (!finite(tri[k])) {
                            return make_error(ErrorCode::InvalidArgument, what + ": non-finite vertex data");
                        }
                    }
                    // Shift each triangle to its own UV repetition (no-op for a repeating texture); atlas
                    // tiles, which do not repeat, also clamp it below.
                    for (u32 axis = 0; axis < 2; ++axis) {
                        const f32 lo = std::floor(std::min({tri[0].uv[axis], tri[1].uv[axis], tri[2].uv[axis]}));
                        for (auto& v : tri) v.uv[axis] -= lo;
                    }
                    soup.insert(soup.end(), tri.begin(), tri.end());
                    tri_tile.push_back(tile);
                }
            }
        }
    }
    if (soup.empty()) return make_error(ErrorCode::InvalidArgument, where + ": no visible mesh to bake");

    // One atlas, one primitive. Each texture owns a kCellTiles*tile x tile cell in a single row;
    // write_tile fills every mip level itself with the source's own runtime mips (Castano alpha
    // included), and the chain stops where a tile is one texel. So coarse mips never mix textures,
    // V wraps inside the tile (row height = tile) and U has wrapped tiles either side for the 8x
    // anisotropic taps: sub-pixel foliage cards at HLOD distance keep the colour and alpha coverage
    // of the original prop while the cell stays one draw.
    // A row too wide for --max-atlas halves this cell's tile (down to 8) with a warning.
    constexpr u32 k = hlod_detail::kCellTiles;
    const auto n = static_cast<u32>(tiles.size());
    u32 ts = b.opt->tile_size;
    while (ts > 8 && static_cast<u64>(n) * k * ts > b.opt->max_atlas_size) ts /= 2;
    const u32 cs = k * ts;
    if (static_cast<u64>(n) * cs > b.opt->max_atlas_size) {
        return make_error(ErrorCode::InvalidArgument,
                          where + ": atlas " + std::to_string(n * cs) + "x" + std::to_string(ts) +
                              " exceeds --max-atlas " + std::to_string(b.opt->max_atlas_size) + " (" +
                              std::to_string(n) + " textures)");
    }
    if (ts < b.opt->tile_size) {
        b.warnings.push_back(where + ": " + std::to_string(n) + " textures, tile " + std::to_string(b.opt->tile_size) +
                             " -> " + std::to_string(ts) + " to fit --max-atlas " +
                             std::to_string(b.opt->max_atlas_size));
    }
    const auto levels = static_cast<u32>(std::bit_width(ts)); // the last: tile 1x1, row 1 texel high
    std::vector<asset::ImageRgba8> chain(levels);
    for (u32 l = 0; l < levels; ++l) {
        chain[l] = {.width = (n * cs) >> l, .height = ts >> l};
        chain[l].pixels.assign(static_cast<usize>(chain[l].width) * chain[l].height * 4, 0);
    }
    // The atlas material takes the cutoff of the alpha texture with the most triangles; the others
    // are remapped onto it.
    f32 cutoff = 0.0f;
    f64 most = 0.0;
    for (u32 i = 0; i < n; ++i) {
        if (tiles[i].cutoff > 0.0f && (cutoff == 0.0f || tile_mats[i].tris > most)) {
            cutoff = tiles[i].cutoff;
            most = tile_mats[i].tris;
        }
    }
    for (u32 i = 0; i < n; ++i) {
        hlod_detail::write_tile(chain, i, ts, b.images.at(tiles[i].texture), tiles[i].factor,
                                tiles[i].cutoff, cutoff);
    }
    // Per-texture roughness / metallic: a kCellTiles-texel-per-cell row (one mip) in the same layout,
    // so one material keeps every texture's own values (factors stay 1).
    asset::ImageRgba8 mr{.width = k * n, .height = 1};
    for (u32 i = 0; i < n; ++i) {
        const TileMat& tm = tile_mats[i];
        const auto g = static_cast<u8>(std::clamp(tm.roughness / std::max(tm.tris, 1.0), 0.0, 1.0) * 255.0 + 0.5);
        const auto bl = static_cast<u8>(std::clamp(tm.metallic / std::max(tm.tris, 1.0), 0.0, 1.0) * 255.0 + 0.5);
        for (u32 x = 0; x < k; ++x) mr.pixels.insert(mr.pixels.end(), {u8{0}, g, bl, u8{255}});
    }
    CellOut out;
    const std::string stem = "hlod_" + std::to_string(coord[0]) + "_" + std::to_string(coord[1]);
    out.images.emplace_back(stem + ".mips" + std::to_string(levels) + ".png", asset::pack_mip_strip(chain));
    out.images.emplace_back(stem + "_mr.mips1.png", std::move(mr));
    for (usize v = 0; v < soup.size(); ++v) {
        const u32 t = tri_tile[v / 3];
        // V is the row: the sampler repeats it. ponytail: triangles spanning more than one U
        // repetition get clamped (stretched).
        const f32 u = std::clamp(soup[v].uv[0], 0.0f, 1.0f);
        soup[v].uv[0] = (static_cast<f32>(t * cs + k / 2 * ts) + u * static_cast<f32>(ts)) / static_cast<f32>(chain[0].width);
    }

    // Weld, then simplify opaque and alpha-tested triangles on their own: leaf cards and grass blades
    // are small disjoint quads that a collapse budget shared with opaque geometry erases first (thin
    // forests, faded grass).
    std::vector<u32> remap(soup.size());
    const usize unique = meshopt_generateVertexRemap(remap.data(), nullptr, soup.size(), soup.data(), soup.size(),
                                                     sizeof(BakeVertex));
    std::vector<BakeVertex> verts(unique);
    meshopt_remapVertexBuffer(verts.data(), soup.data(), soup.size(), sizeof(BakeVertex), remap.data());
    std::array<std::vector<u32>, 2> groups; // opaque, alpha-tested
    for (usize i = 0; i < remap.size(); ++i) groups[tiles[tri_tile[i / 3]].cutoff > 0.0f ? 1 : 0].push_back(remap[i]);
    std::vector<u32> indices;
    for (u32 g = 0; g < 2; ++g) {
        std::vector<u32>& idx = groups[g];
        const f32 ratio = g == 1 ? b.opt->masked_ratio : b.opt->ratio;
        if (ratio < 1.0f && !idx.empty()) {
            const usize target = std::max<usize>(3, static_cast<usize>(static_cast<f64>(idx.size() / 3) * ratio) * 3);
            std::vector<u32> simplified(idx.size());
            simplified.resize(meshopt_simplify(simplified.data(), idx.data(), idx.size(), &verts[0].p[0], verts.size(),
                                               sizeof(BakeVertex), target, 0.02f, 0, nullptr));
            idx = std::move(simplified);
        }
        indices.insert(indices.end(), idx.begin(), idx.end());
    }
    const bool double_sided = std::ranges::any_of(tile_mats, &TileMat::double_sided);
    if (indices.empty()) return make_error(ErrorCode::InvalidArgument, where + ": simplified to nothing");
    std::vector<u32> compact(verts.size());
    const usize used = meshopt_generateVertexRemap(compact.data(), indices.data(), indices.size(), verts.data(),
                                                   verts.size(), sizeof(BakeVertex));
    std::vector<BakeVertex> final_verts(used);
    meshopt_remapVertexBuffer(final_verts.data(), verts.data(), verts.size(), sizeof(BakeVertex), compact.data());
    meshopt_remapIndexBuffer(indices.data(), indices.data(), indices.size(), compact.data());

    const hlod_detail::GlbPrimitive prim{.count = static_cast<u32>(indices.size()),
                                         .image_uri = out.images[0].first,
                                         .mr_uri = out.images[1].first,
                                         .metallic = 1.0f,
                                         .roughness = 1.0f,
                                         .alpha_cutoff = cutoff,
                                         .double_sided = double_sided};
    auto glb = hlod_detail::encode_glb(final_verts, indices, std::span(&prim, 1));
    if (!glb) return make_error(glb.error().code, where + ": " + glb.error().message);
    out.glb = std::move(*glb);
    out.report = {.cell = coord,
                  .source_triangles = static_cast<u32>(soup.size() / 3),
                  .triangles = static_cast<u32>(indices.size() / 3),
                  .textures = n,
                  .atlas = {chain[0].width, chain[0].height},
                  .primitives = 1,
                  .tile_size = ts};
    return out;
}

/// `cell_<x>_<z>.yun.cell.json` -> (x, z).
[[nodiscard]] bool parse_cell_name(std::string_view name, std::array<i32, 2>& c) {
    constexpr std::string_view prefix = "cell_", suffix = ".yun.cell.json";
    if (!name.starts_with(prefix) || !name.ends_with(suffix)) return false;
    name = name.substr(prefix.size(), name.size() - prefix.size() - suffix.size());
    const auto sep = name.find('_', 1);
    if (sep == std::string_view::npos) return false;
    for (u32 i = 0; i < 2; ++i) {
        const std::string_view part = i == 0 ? name.substr(0, sep) : name.substr(sep + 1);
        const auto r = std::from_chars(part.data(), part.data() + part.size(), c[i]);
        if (r.ec != std::errc{} || r.ptr != part.data() + part.size()) return false;
    }
    return true;
}

} // namespace

Result<HlodBakeReport> bake_hlod(const HlodBakeOptions& options) {
    if (options.tile_size < 8 || !std::has_single_bit(options.tile_size) || options.tile_size > options.max_atlas_size ||
        options.max_atlas_size > 16384) {
        return make_error(ErrorCode::InvalidArgument, "need 8 <= --tile-size (a power of two) <= --max-atlas <= 16384");
    }
    if (!(options.ratio > 0.0f && options.ratio <= 1.0f)) {
        return make_error(ErrorCode::InvalidArgument, "--ratio must be in (0, 1]");
    }
    if (!(options.masked_ratio > 0.0f && options.masked_ratio <= 1.0f)) {
        return make_error(ErrorCode::InvalidArgument, "--masked-ratio must be in (0, 1]");
    }
    std::error_code ec;
    if (!fs::is_regular_file(options.scene, ec)) {
        return make_error(ErrorCode::NotFound, "scene not found: " + to_utf8(options.scene));
    }
    auto doc = ecs::parse_scene_document(read_text(options.scene));
    if (!doc) return make_error(ErrorCode::ParseError, "scene: " + describe(doc.error()));
    Bake b{.scene_dir = options.scene.parent_path(), .opt = &options};
    std::string cells_dir_key;
    for (const auto& e : doc->entities) {
        const auto& c = e.components;
        if (c && c->world_partition) {
            cells_dir_key = c->world_partition->cells_dir;
            if (c->transform) b.origin = c->transform->position;
            break;
        }
    }
    if (cells_dir_key.empty()) {
        return make_error(ErrorCode::InvalidArgument, "scene has no WorldPartition entity with a cells_dir");
    }
    if (!std::ranges::all_of(b.origin, [](f32 f) { return std::isfinite(f); })) {
        return make_error(ErrorCode::InvalidArgument, "WorldPartition origin is not finite");
    }
    const fs::path rel = from_utf8(cells_dir_key);
    // Same resolution as the runtime streamer (absolute, else scene-relative), but the baker writes
    // there: it must stay inside the scene's directory.
    std::error_code ec_cells, ec_root;
    const fs::path cells_dir = fs::weakly_canonical(rel.is_absolute() ? rel : b.scene_dir / rel, ec_cells);
    const fs::path scene_root = fs::weakly_canonical(fs::absolute(b.scene_dir), ec_root);
    const fs::path inside = cells_dir.lexically_relative(scene_root);
    if (ec_cells || ec_root || inside.empty() || *inside.begin() == ".." || inside.is_absolute()) {
        return make_error(ErrorCode::InvalidArgument,
                          "cells_dir '" + cells_dir_key + "' is outside the scene directory " + to_utf8(scene_root));
    }
    std::map<std::array<i32, 2>, fs::path> files;
    for (const auto& entry : fs::directory_iterator(cells_dir, ec)) {
        std::array<i32, 2> c{};
        if (entry.is_regular_file() && parse_cell_name(to_utf8(entry.path().filename()), c)) files[c] = entry.path();
    }
    if (files.empty()) return make_error(ErrorCode::NotFound, "no cell_<x>_<z>.yun.cell.json in " + to_utf8(cells_dir));

    std::vector<CellOut> outs;
    hlod_json::Manifest manifest;
    std::string key_base = cells_dir_key;
    while (key_base.ends_with('/') || key_base.ends_with('\\')) key_base.pop_back();
    for (const auto& [coord, file] : files) {
        auto out = bake_cell(b, coord, file);
        if (!out) return std::unexpected(out.error());
        out->report.hlod_mesh = key_base + "/hlod/hlod_" + std::to_string(coord[0]) + "_" + std::to_string(coord[1]) + ".glb";
        manifest.cells.push_back({.cell = coord, .hlod_mesh = out->report.hlod_mesh});
        outs.push_back(std::move(*out));
    }

    // Everything baked: write into `hlod.tmp`, then swap it in (old outputs restored on failure).
    const fs::path tmp = cells_dir / "hlod.tmp", dst = cells_dir / "hlod", old = cells_dir / "hlod.old";
    const fs::path manifest_path = cells_dir / "hlod.manifest.json";
    HlodBakeReport report{.manifest = to_utf8(manifest_path), .warnings = b.warnings};
    bool swapped = false; // dst holds this bake's files
    auto fail = [&](std::string msg, std::string detail = {}) -> Result<HlodBakeReport> {
        std::error_code ignore;
        fs::remove_all(tmp, ignore);
        if (swapped) fs::remove_all(dst, ignore);
        if (fs::exists(old, ignore)) fs::rename(old, dst, ignore);
        return make_error(ErrorCode::IoError, std::move(msg), std::move(detail));
    };
    fs::remove_all(tmp, ec);
    fs::remove_all(old, ec);
    if (!fs::create_directories(tmp, ec) || ec) return fail("cannot create " + to_utf8(tmp), ec.message());
    for (CellOut& o : outs) {
        const std::string stem = "hlod_" + std::to_string(o.report.cell[0]) + "_" + std::to_string(o.report.cell[1]);
        std::ofstream glb(tmp / (stem + ".glb"), std::ios::binary | std::ios::trunc);
        glb.write(reinterpret_cast<const char*>(o.glb.data()), static_cast<std::streamsize>(o.glb.size()));
        glb.close();
        if (!glb) return fail("cannot write " + stem + ".glb");
        for (const auto& [name, image] : o.images) {
            if (auto w = asset::write_png_rgba8(to_utf8(tmp / name), image); !w) {
                return fail(w.error().message, w.error().detail);
            }
        }
        report.cells.push_back(std::move(o.report));
    }
    std::string text;
    if (glz::write<glz::opts{.prettify = true}>(manifest, text)) return fail("manifest serialization failed");
    {
        std::ofstream mf(tmp / "hlod.manifest.json", std::ios::binary | std::ios::trunc);
        mf << text << '\n';
        mf.close();
        if (!mf) return fail("cannot write " + report.manifest);
    }
    if (fs::exists(dst, ec)) {
        fs::rename(dst, old, ec);
        if (ec) return fail("cannot move aside " + to_utf8(dst), ec.message());
    }
    fs::rename(tmp, dst, ec);
    if (ec) return fail("cannot move " + to_utf8(tmp) + " into place", ec.message());
    swapped = true;
    fs::rename(dst / "hlod.manifest.json", manifest_path, ec);
    if (ec) return fail("cannot write " + report.manifest, ec.message());
    fs::remove_all(old, ec); // best effort: a leftover hlod.old is removed by the next bake
    return report;
}

} // namespace yr::cli
