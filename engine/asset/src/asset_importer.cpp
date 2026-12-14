#include "yunreal/asset/asset_importer.hpp"

#include "asset_import_internal.hpp"
#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/core/vfs.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <ostream>
#include <glaze/glaze.hpp>
#include <limits>
#include <string_view>

namespace yr::asset {
namespace {

std::filesystem::path path_from_utf8(std::string_view s) {
    return std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

std::string utf8_of(const std::filesystem::path& p) {
    const std::u8string u = p.u8string();
    return std::string(reinterpret_cast<const char*>(u.data()), u.size());
}

std::string q(std::string_view s) {
    std::string out;
    (void)glz::write_json(s, out);
    return out;
}

std::string vec3(const std::array<f32, 3>& v) {
    return std::format("[{}, {}, {}]", v[0], v[1], v[2]);
}

Result<void> write_text(const std::filesystem::path& p, const std::string& text) {
    // Binary stream (no BOM, no CRLF translation); a failed write keeps the previous file.
    return write_file_atomic(p, [&](std::ostream& out) { out << text; });
}

Result<void> write_bytes(const std::filesystem::path& p, const std::vector<u8>& bytes) {
    return write_file_atomic(p, [&](std::ostream& out) {
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    });
}

std::string string_list(const std::vector<std::string>& v) {
    std::string out = "[";
    for (size_t i = 0; i < v.size(); ++i) {
        out += (i ? ", " : "") + q(v[i]);
    }
    return out + "]";
}

// Single safe file-name token: [A-Za-z0-9_.-], not starting with '.', so no separators, drive
// letters, "..", NUL or other escapes from output_dir are possible.
bool is_safe_prefab_name(std::string_view n) {
    if (n.empty() || n.front() == '.') {
        return false;
    }
    return std::ranges::all_of(n, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
               c == '-' || c == '.';
    });
}

} // namespace

std::string to_json(const AssetImportReport& r) {
    const std::string processed = std::format(
        "  \"uv_tangent_primitives\": {},\n  \"texture_transform_primitives\": {},\n"
        "  \"processed_mesh_path\": {},\n  \"processed_triangle_count\": {},\n  \"cards_before\": {},\n"
        "  \"cards_after\": {},\n  \"card_grow\": {},\n  \"alpha_maps_merged\": {},\n"
        "  \"materials_made_mask\": {},\n  \"written_files\": {},\n",
        r.uv_tangent_primitives, r.texture_transform_primitives, q(r.processed_mesh_path),
        r.processed_triangle_count, r.cards_before, r.cards_after, r.card_grow, r.alpha_maps_merged,
        r.materials_made_mask, string_list(r.written_files));
    return std::format(
        "{{\n  \"source_path\": {},\n  \"prefab_path\": {},\n  \"mesh_count\": {},\n"
        "  \"vertex_count\": {},\n  \"triangle_count\": {},\n  \"material_count\": {},\n"
        "  \"raw_bounds_min\": {},\n  \"raw_bounds_max\": {},\n  \"computed_scale\": {},\n"
        "  \"pivot_offset\": {},\n  \"collider_half_extents\": {},\n"
        "  \"collider_center_offset\": {},\n{}  \"warnings\": {}\n}}\n",
        q(r.source_path), q(r.prefab_path), r.mesh_count, r.vertex_count, r.triangle_count,
        r.material_count, vec3(r.raw_bounds_min), vec3(r.raw_bounds_max), r.computed_scale,
        vec3(r.pivot_offset), vec3(r.collider_half_extents), vec3(r.collider_center_offset), processed,
        string_list(r.warnings));
}

Result<AssetImportReport> import_gltf_asset(const AssetImportOptions& opts) {
    if (opts.output_dir.empty()) {
        return make_error(ErrorCode::InvalidArgument, "output_dir is empty");
    }
    if (!(opts.target_height_meters >= 0.0f) || !std::isfinite(opts.target_height_meters)) {
        return make_error(ErrorCode::InvalidArgument, "target_height_meters must be finite and >= 0");
    }
    const std::string name = opts.prefab_name.empty()
                                 ? utf8_of(path_from_utf8(opts.source_gltf_path).stem())
                                 : opts.prefab_name;
    if (!is_safe_prefab_name(name)) {
        return make_error(ErrorCode::InvalidArgument,
                          "invalid prefab name (use [A-Za-z0-9_.-], no leading '.'; pass --name): " + name);
    }
    auto loaded = load_gltf_scene(opts.source_gltf_path);
    if (!loaded) {
        return std::unexpected(loaded.error());
    }
    SceneAsset& scene = *loaded;

    AssetImportReport rep;
    rep.source_path = opts.source_gltf_path;
    rep.mesh_count = static_cast<u32>(scene.meshes.size());
    rep.material_count = static_cast<u32>(scene.materials.size());
    rep.uv_tangent_primitives = scene.uv_tangent_primitives;
    rep.texture_transform_primitives = scene.texture_transform_primitives;
    rep.warnings = scene.warnings;
    for (const auto& inst : scene.instances) {
        if (inst.mesh_index < scene.meshes.size()) {
            rep.vertex_count += scene.meshes[inst.mesh_index].vertices.size();
            rep.triangle_count += scene.meshes[inst.mesh_index].indices.size() / 3;
        }
    }

    namespace fs = std::filesystem;
    const fs::path src = path_from_utf8(opts.source_gltf_path);
    const fs::path out_dir = path_from_utf8(opts.output_dir);
    std::vector<import_detail::OutputFile> outputs;
    if (import_detail::process_requested(opts.process)) {
        auto files = import_detail::process_scene(scene, opts, name, src.has_parent_path() ? src.parent_path() : fs::path("."),
                                                  out_dir, rep);
        if (!files) {
            return std::unexpected(files.error());
        }
        outputs = std::move(*files);
    }

    constexpr f32 kInf = std::numeric_limits<f32>::infinity();
    std::array<f32, 3> lo{kInf, kInf, kInf};
    std::array<f32, 3> hi{-kInf, -kInf, -kInf};
    for (const auto& inst : scene.instances) {
        if (inst.mesh_index >= scene.meshes.size()) {
            continue;
        }
        const MeshAsset& mesh = scene.meshes[inst.mesh_index];
        const auto& m = inst.world; // column-major
        for (const Vertex& v : mesh.vertices) {
            const auto& p = v.position;
            for (size_t a = 0; a < 3; ++a) {
                const f32 w = m[a] * p[0] + m[4 + a] * p[1] + m[8 + a] * p[2] + m[12 + a];
                lo[a] = std::min(lo[a], w);
                hi[a] = std::max(hi[a], w);
            }
        }
    }
    if (rep.vertex_count == 0 || !(lo[0] <= hi[0])) {
        return make_error(ErrorCode::InvalidArgument,
                          "glTF contains no mesh vertices: " + opts.source_gltf_path);
    }
    rep.raw_bounds_min = lo;
    rep.raw_bounds_max = hi;

    const f32 height = hi[1] - lo[1];
    if (opts.target_height_meters > 0.0f) {
        if (!(height > 0.0f)) {
            return make_error(ErrorCode::InvalidArgument, "model height is zero; cannot normalize scale");
        }
        rep.computed_scale = opts.target_height_meters / height;
    } else if (height < 0.05f || height > 50.0f) {
        rep.warnings.push_back(std::format(
            "model height {} m is outside [0.05, 50] at scale 1.0; consider --target-height", height));
    }
    const f32 s = rep.computed_scale;
    if (opts.align_bottom_pivot && rep.processed_mesh_path.empty()) {
        rep.pivot_offset = {-(lo[0] + hi[0]) * 0.5f * s, -lo[1] * s, -(lo[2] + hi[2]) * 0.5f * s};
    } else if (opts.align_bottom_pivot) {
        rep.pivot_offset = {0.0f, -lo[1] * s, 0.0f}; // the processed mesh already sits on its base
    }
    for (size_t a = 0; a < 3; ++a) {
        rep.collider_half_extents[a] = (hi[a] - lo[a]) * 0.5f * s;
        rep.collider_center_offset[a] = rep.pivot_offset[a] + (lo[a] + hi[a]) * 0.5f * s;
    }

    std::error_code ec;
    fs::create_directories(out_dir, ec);
    if (ec) {
        return make_error(ErrorCode::IoError, "failed to create output_dir: " + ec.message());
    }
    const fs::path prefab_path = out_dir / path_from_utf8(name + ".yun.prefab.json");
    rep.prefab_path = utf8_of(prefab_path);

    // Mesh reference: the processed .glb next to the prefab, else the source relative to the
    // prefab when possible, else the source path as given.
    std::string mesh_ref = opts.source_gltf_path;
    const fs::path rel = fs::absolute(src).lexically_relative(fs::absolute(out_dir));
    if (!rep.processed_mesh_path.empty()) {
        mesh_ref = rep.processed_mesh_path;
    } else if (!rel.empty()) {
        mesh_ref = rel.generic_string();
    }

    const std::string qname = q(name);
    std::string prefab = std::format(
        "{{\n  \"$schema\": \"../../schemas/yun.prefab.schema.json\",\n  \"version\": \"1.0\",\n"
        "  \"name\": {0},\n  \"root\": {{\n    \"id\": {0},\n    \"name\": {0},\n"
        "    \"components\": {{\n      \"Transform\": {{\n        \"position\": {1},\n"
        "        \"rotation_euler_deg\": [0.0, 0.0, 0.0],\n        \"scale\": [{2}, {2}, {2}]\n      }},\n"
        "      \"MeshRenderer\": {{\n        \"mesh\": {3},\n        \"cast_shadows\": true,\n"
        "        \"visible\": true\n      }}",
        qname, vec3(rep.pivot_offset), s, q(mesh_ref));
    if (!opts.material_path.empty()) {
        // Inside the MeshRenderer object that the format above just closed.
        prefab.insert(prefab.rfind("\n      }"), ",\n        \"material\": " + q(opts.material_path));
    }
    prefab += "\n    }\n  }";
    if (opts.generate_collider) {
        // Collider has no center offset field, so it lives on a child entity at the AABB center.
        prefab += std::format(
            ",\n  \"children\": [\n    {{\n      \"id\": {0},\n      \"name\": {0},\n      \"parent\": {1},\n"
            "      \"components\": {{\n        \"Transform\": {{\n          \"position\": {2}\n        }},\n"
            "        \"Collider\": {{\n          \"shape\": \"box\",\n          \"half_extents\": {3},\n"
            "          \"is_trigger\": false\n        }}\n      }}\n    }}\n  ]",
            q(name + "_collider"), qname, vec3(rep.collider_center_offset),
            vec3(rep.collider_half_extents));
    }
    prefab += "\n}\n";

    // Processed files first, prefab and report last; a failure removes what this call wrote.
    std::vector<fs::path> written;
    const auto fail = [&](const Error& e) -> Result<AssetImportReport> {
        for (const auto& p : written) {
            std::error_code rm;
            fs::remove(p, rm);
        }
        return std::unexpected(e);
    };
    for (const auto& f : outputs) {
        if (auto r = write_bytes(out_dir / path_from_utf8(f.name), f.bytes); !r) {
            return fail(r.error());
        }
        written.push_back(out_dir / path_from_utf8(f.name));
        rep.written_files.push_back(f.name);
    }
    rep.written_files.push_back(name + ".yun.prefab.json");
    rep.written_files.push_back("import_report.json");
    if (auto r = write_text(prefab_path, prefab); !r) {
        return fail(r.error());
    }
    written.push_back(prefab_path);
    if (auto r = write_text(out_dir / "import_report.json", to_json(rep)); !r) {
        return fail(r.error());
    }
    return rep;
}

} // namespace yr::asset
