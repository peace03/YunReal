#include "yunreal/asset/asset_importer.hpp"

#include "yunreal/asset/mesh_loader.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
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
    std::ofstream out(p, std::ios::binary | std::ios::trunc); // binary: no BOM, no CRLF translation
    out << text;
    out.flush();
    if (!out) {
        return make_error(ErrorCode::IoError, "failed to write file: " + utf8_of(p));
    }
    return {};
}

} // namespace

std::string to_json(const AssetImportReport& r) {
    std::string warnings = "[";
    for (size_t i = 0; i < r.warnings.size(); ++i) {
        warnings += (i ? ", " : "") + q(r.warnings[i]);
    }
    warnings += "]";
    return std::format(
        "{{\n  \"source_path\": {},\n  \"prefab_path\": {},\n  \"mesh_count\": {},\n"
        "  \"vertex_count\": {},\n  \"triangle_count\": {},\n  \"material_count\": {},\n"
        "  \"raw_bounds_min\": {},\n  \"raw_bounds_max\": {},\n  \"computed_scale\": {},\n"
        "  \"pivot_offset\": {},\n  \"collider_half_extents\": {},\n  \"warnings\": {}\n}}\n",
        q(r.source_path), q(r.prefab_path), r.mesh_count, r.vertex_count, r.triangle_count,
        r.material_count, vec3(r.raw_bounds_min), vec3(r.raw_bounds_max), r.computed_scale,
        vec3(r.pivot_offset), vec3(r.collider_half_extents), warnings);
}

Result<AssetImportReport> import_gltf_asset(const AssetImportOptions& opts) {
    if (opts.output_dir.empty()) {
        return make_error(ErrorCode::InvalidArgument, "output_dir is empty");
    }
    if (!(opts.target_height_meters >= 0.0f) || !std::isfinite(opts.target_height_meters)) {
        return make_error(ErrorCode::InvalidArgument, "target_height_meters must be finite and >= 0");
    }
    auto loaded = load_gltf_scene(opts.source_gltf_path);
    if (!loaded) {
        return std::unexpected(loaded.error());
    }
    const SceneAsset& scene = *loaded;

    AssetImportReport rep;
    rep.source_path = opts.source_gltf_path;
    rep.mesh_count = static_cast<u32>(scene.meshes.size());
    rep.material_count = static_cast<u32>(scene.materials.size());

    constexpr f32 kInf = std::numeric_limits<f32>::infinity();
    std::array<f32, 3> lo{kInf, kInf, kInf};
    std::array<f32, 3> hi{-kInf, -kInf, -kInf};
    for (const auto& inst : scene.instances) {
        if (inst.mesh_index >= scene.meshes.size()) {
            continue;
        }
        const MeshAsset& mesh = scene.meshes[inst.mesh_index];
        rep.vertex_count += mesh.vertices.size();
        rep.triangle_count += mesh.indices.size() / 3;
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
    if (rep.vertex_count == 0) {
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
    if (opts.align_bottom_pivot) {
        rep.pivot_offset = {-(lo[0] + hi[0]) * 0.5f * s, -lo[1] * s, -(lo[2] + hi[2]) * 0.5f * s};
    }
    for (size_t a = 0; a < 3; ++a) {
        rep.collider_half_extents[a] = (hi[a] - lo[a]) * 0.5f * s;
    }

    namespace fs = std::filesystem;
    const fs::path src = path_from_utf8(opts.source_gltf_path);
    const std::string name = opts.prefab_name.empty() ? utf8_of(src.stem()) : opts.prefab_name;
    const fs::path out_dir = path_from_utf8(opts.output_dir);
    std::error_code ec;
    fs::create_directories(out_dir, ec);
    if (ec) {
        return make_error(ErrorCode::IoError, "failed to create output_dir: " + ec.message());
    }
    const fs::path prefab_path = out_dir / path_from_utf8(name + ".yun.prefab.json");
    rep.prefab_path = utf8_of(prefab_path);

    // Mesh reference: relative to the prefab when possible, else the source path as given.
    std::string mesh_ref = opts.source_gltf_path;
    const fs::path rel = fs::absolute(src).lexically_relative(fs::absolute(out_dir));
    if (!rel.empty()) {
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
    if (opts.generate_collider) {
        // ponytail: Collider has no center offset, so the box is centered on the entity origin.
        prefab += std::format(
            ",\n      \"Collider\": {{\n        \"shape\": \"box\",\n        \"half_extents\": {},\n"
            "        \"is_trigger\": false\n      }}",
            vec3(rep.collider_half_extents));
    }
    prefab += "\n    }\n  }\n}\n";

    if (auto r = write_text(prefab_path, prefab); !r) {
        return std::unexpected(r.error());
    }
    if (auto r = write_text(out_dir / "import_report.json", to_json(rep)); !r) {
        return std::unexpected(r.error());
    }
    return rep;
}

} // namespace yr::asset
