#include "yunreal/asset/asset_conditioner.hpp"

#include "asset_conditioner_geometry.hpp"

#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/asset/mesh_lod.hpp"
#include "yunreal/asset/mesh_optimize.hpp"
#include "yunreal/asset/mesh_recipe.hpp"
#include "yunreal/asset/trim_sheet.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <numbers>

namespace yr::asset {

namespace fs = std::filesystem;

using conditioner_detail::CapsuleFit;
using conditioner_detail::decompose;
using conditioner_detail::fit_capsule;
using conditioner_detail::Flat;
using conditioner_detail::flatten;
using conditioner_detail::Hull;
using conditioner_detail::V3;

namespace {

[[nodiscard]] fs::path from_utf8(std::string_view s) {
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}
[[nodiscard]] std::string to_utf8(const fs::path& p) {
    const std::u8string u = p.generic_u8string();
    return {reinterpret_cast<const char*>(u.data()), u.size()};
}
[[nodiscard]] Result<void> write_file(const fs::path& p, std::span<const u8> bytes) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f) return make_error(ErrorCode::IoError, "cannot write " + to_utf8(p));
    f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return f ? Result<void>{} : make_error(ErrorCode::IoError, "write failed: " + to_utf8(p));
}
[[nodiscard]] Result<void> write_text(const fs::path& p, std::string_view text) {
    return write_file(p, std::span(reinterpret_cast<const u8*>(text.data()), text.size()));
}

[[nodiscard]] std::string q(std::string_view s) {
    std::string out;
    (void)glz::write_json(std::string(s), out);
    return out;
}
[[nodiscard]] std::string v3(const V3& v) {
    // + 0.0f folds -0 to 0 so the entity snippet reads [0, 0.3, 0].
    return std::format("[{}, {}, {}]", v[0] + 0.0f, v[1] + 0.0f, v[2] + 0.0f);
}

/// Item 211: automatic LODs of every unique mesh, summed per level (errors: worst mesh).
[[nodiscard]] ConditionAutoLodReport condition_auto_lods(const std::vector<MeshAsset>& meshes) {
    const auto t0 = std::chrono::steady_clock::now();
    ConditionAutoLodReport r;
    r.levels.assign(kMeshLodCount, {});
    f64 acmr = 0.0, overdraw = 0.0, weight = 0.0;
    for (const MeshAsset& mesh : meshes) {
        const AutoLodResult a = generate_auto_lods(mesh);
        const MeshOrderStats order = analyze_mesh_order(mesh);
        const f64 tris = static_cast<f64>(mesh.indices.size() / 3);
        acmr += order.acmr * tris;
        overdraw += order.overdraw * tris;
        weight += tris;
        for (u32 l = 0; l < kMeshLodCount; ++l) {
            ConditionAutoLod& lv = r.levels[l];
            lv.triangles += a.levels.empty() ? mesh.indices.size() / 3 : a.levels[l].triangles;
            if (a.levels.empty()) continue;
            lv.error_radius = (std::max)(lv.error_radius, a.levels[l].error_radius);
            lv.measured_max = (std::max)(lv.measured_max, a.levels[l].measured_max);
            lv.measured_mean = (std::max)(lv.measured_mean, a.levels[l].measured_mean);
            lv.permissive_meshes += a.levels[l].permissive ? 1u : 0u;
        }
    }
    for (ConditionAutoLod& lv : r.levels) {
        lv.ratio = r.levels[0].triangles ? static_cast<f32>(static_cast<f64>(lv.triangles) / static_cast<f64>(r.levels[0].triangles)) : 1.0f;
    }
    r.acmr = weight > 0.0 ? static_cast<f32>(acmr / weight) : 0.0f;
    r.overdraw = weight > 0.0 ? static_cast<f32>(overdraw / weight) : 0.0f;
    r.ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return r;
}

} // namespace

bool license_allowed(std::string_view spdx) noexcept {
    for (std::string_view ok : {"CC0-1.0", "CC-BY-4.0", "MIT", "Apache-2.0", "BSD-3-Clause", "BSD-2-Clause",
                                "OFL-1.1", "self-generated"}) {
        if (spdx == ok) return true;
    }
    return false;
}

Result<AssetConditionReport> condition_asset(const AssetConditionOptions& o) {
    if (!license_allowed(o.license.spdx)) {
        return make_error(ErrorCode::InvalidArgument, "license not in the allow list",
                          "'" + o.license.spdx + "' (CC0-1.0, CC-BY-4.0, MIT, Apache-2.0, BSD-2/3-Clause, OFL-1.1, self-generated)");
    }
    if (o.license.spdx == "CC-BY-4.0" && o.license.author.empty()) {
        return make_error(ErrorCode::InvalidArgument, "CC-BY-4.0 assets need license.author for attribution");
    }
    const bool dynamic = o.motion == "dynamic";
    if (o.motion != "static" && o.motion != "kinematic" && !dynamic) {
        return make_error(ErrorCode::InvalidArgument, "motion must be static | kinematic | dynamic", o.motion);
    }
    // Collider gate: Jolt cannot simulate triangle meshes on dynamic bodies.
    if (dynamic && o.collider == "mesh") {
        return make_error(ErrorCode::InvalidArgument,
                          "triangle mesh colliders are static only; use auto / box / sphere / capsule / convex / decompose");
    }
    auto scene = load_gltf_scene(o.source_path);
    if (!scene) return std::unexpected(scene.error());
    const Flat f = flatten(*scene);
    if (f.xyz.empty() || !(f.lo[0] <= f.hi[0])) {
        return make_error(ErrorCode::InvalidArgument, "model has no vertices", o.source_path);
    }

    AssetConditionReport rep;
    rep.source_path = o.source_path;
    rep.triangles = f.tris.size() / 3;
    const V3 ext{f.hi[0] - f.lo[0], f.hi[1] - f.lo[1], f.hi[2] - f.lo[2]};
    const f32 extent = (std::max)({ext[0], ext[1], ext[2]});
    if (o.target_height_m > 0.0f) {
        if (!(ext[1] > 0.0f)) return make_error(ErrorCode::InvalidArgument, "model height is zero");
        rep.scale = o.target_height_m / ext[1];
        rep.unit = "target";
    } else if (extent > 300.0f) {
        rep.scale = 0.001f;
        rep.unit = "millimeters";
    } else if (extent > 30.0f) {
        rep.scale = 0.01f;
        rep.unit = "centimeters";
    } else {
        rep.unit = "meters";
        if (extent < 0.02f) rep.warnings.push_back("model is under 2 cm at 1 unit = 1 m; set target_height_m");
    }
    const f32 s = rep.scale;
    const V3 c{(f.lo[0] + f.hi[0]) * 0.5f, (f.lo[1] + f.hi[1]) * 0.5f, (f.lo[2] + f.hi[2]) * 0.5f};
    if (o.pivot == "bottom") rep.pivot_offset = {-c[0] * s, -f.lo[1] * s, -c[2] * s};
    else if (o.pivot == "center") rep.pivot_offset = {-c[0] * s, -c[1] * s, -c[2] * s};
    else if (o.pivot != "origin") return make_error(ErrorCode::InvalidArgument, "pivot must be bottom | center | origin");
    for (f32& p : rep.pivot_offset) p += 0.0f; // -0 (centred axis) reads as 0 in the report
    rep.size_m = {ext[0] * s, ext[1] * s, ext[2] * s};

    // LOD chain: totals of the unique meshes per level.
    if (o.lods) {
        rep.lods.assign(kMeshLodCount, {});
        const MeshLodDesc lod_desc{.min_triangles = 0};
        for (const MeshAsset& mesh : scene->meshes) {
            const MeshLods lods = generate_mesh_lods(mesh, lod_desc);
            if (lods.parts.empty()) { // nothing simplified by >= 10%: every level draws LOD0
                for (u32 l = 0; l < kMeshLodCount; ++l) rep.lods[l].triangles += mesh.indices.size() / 3;
                continue;
            }
            for (const LodRanges& part : lods.parts) {
                for (u32 l = 0; l < kMeshLodCount; ++l) rep.lods[l].triangles += part[l].index_count / 3;
            }
        }
        rep.lods[1].target_error = lod_desc.target_error[0];
        rep.lods[2].target_error = lod_desc.target_error[1];
    }
    if (o.auto_lod) rep.auto_lod = condition_auto_lods(scene->meshes);

    // Collision proxy. Reference volume = the single convex hull of the whole model.
    const auto t0 = std::chrono::steady_clock::now();
    const std::vector<Hull> single = decompose(f, 1, o.max_hull_vertices, o.vhacd_resolution);
    const f64 s3 = static_cast<f64>(s) * s * s;
    rep.hull_volume_m3 = single.empty() ? ext[0] * ext[1] * ext[2] * static_cast<f32>(s3)
                                        : static_cast<f32>(single.front().volume * s3);
    // Closed meshes: compare proxies with the solid volume (a ring is not its hull); open ones with the hull.
    f64 mesh_v = 0.0;
    for (usize t = 0; t + 2 < f.tris.size(); t += 3) {
        const f32* a = &f.xyz[usize{f.tris[t]} * 3];
        const f32* b = &f.xyz[usize{f.tris[t + 1]} * 3];
        const f32* d = &f.xyz[usize{f.tris[t + 2]} * 3];
        mesh_v += (static_cast<f64>(a[0]) * (b[1] * d[2] - b[2] * d[1]) - static_cast<f64>(a[1]) * (b[0] * d[2] - b[2] * d[0]) +
                   static_cast<f64>(a[2]) * (b[0] * d[1] - b[1] * d[0])) / 6.0;
    }
    rep.mesh_volume_m3 = static_cast<f32>(std::abs(mesh_v) * s3);
    const bool solid = rep.mesh_volume_m3 > 0.05f * rep.hull_volume_m3 && rep.mesh_volume_m3 <= 1.02f * rep.hull_volume_m3;
    const f32 hull_v = (std::max)(solid ? rep.mesh_volume_m3 : rep.hull_volume_m3, 1e-9f);
    const f32 box_v = ext[0] * ext[1] * ext[2] * static_cast<f32>(s3);
    f32 sphere_r = 0.0f;
    for (usize i = 0; i + 2 < f.xyz.size(); i += 3) {
        const f32 dx = f.xyz[i] - c[0], dy = f.xyz[i + 1] - c[1], dz = f.xyz[i + 2] - c[2];
        sphere_r = (std::max)(sphere_r, std::sqrt(dx * dx + dy * dy + dz * dz));
    }
    const f32 pi = std::numbers::pi_v<f32>;
    const f32 sphere_v = 4.0f / 3.0f * pi * sphere_r * sphere_r * sphere_r * static_cast<f32>(s3);
    const CapsuleFit cap = fit_capsule(f, c);
    const f32 cap_v = (pi * cap.radius * cap.radius * 2.0f * cap.half_cyl + 4.0f / 3.0f * pi * cap.radius * cap.radius * cap.radius) *
                      static_cast<f32>(s3);

    std::string shape = o.collider;
    if (shape == "auto") {
        struct Cand { const char* name; f32 volume; };
        const Cand cands[] = {{"box", box_v}, {"capsule", cap_v}, {"sphere", sphere_v}};
        const Cand* best = &cands[0];
        for (const Cand& k : cands) {
            if (k.volume < best->volume) best = &k;
        }
        if (best->volume / hull_v <= o.max_primitive_ratio) shape = best->name;
        else shape = dynamic ? "decompose" : "mesh";
    }
    std::vector<Hull> hulls;
    if (shape == "decompose") {
        hulls = decompose(f, o.max_hulls, o.max_hull_vertices, o.vhacd_resolution);
        if (hulls.empty()) return make_error(ErrorCode::InvalidArgument, "V-HACD produced no hulls", o.source_path);
        shape = "convex";
    } else if (shape == "convex") {
        hulls = single;
    }
    rep.decompose_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    rep.collider_shape = shape;
    rep.collider_center = {c[0] * s, c[1] * s, c[2] * s};
    if (shape == "box") {
        rep.collider_half_extents = {ext[0] * 0.5f * s, ext[1] * 0.5f * s, ext[2] * 0.5f * s};
        rep.proxy_volume_m3 = box_v;
    } else if (shape == "sphere") {
        rep.collider_radius = sphere_r * s;
        rep.proxy_volume_m3 = sphere_v;
    } else if (shape == "capsule") {
        rep.collider_radius = cap.radius * s;
        rep.collider_height = 2.0f * cap.half_cyl * s;
        rep.proxy_volume_m3 = cap_v;
        if (cap.axis != 1) rep.warnings.push_back("capsule axis is not Y: the engine capsule is vertical, using box instead");
        if (cap.axis != 1) {
            rep.collider_shape = shape = "box";
            rep.collider_half_extents = {ext[0] * 0.5f * s, ext[1] * 0.5f * s, ext[2] * 0.5f * s};
            rep.proxy_volume_m3 = box_v;
        }
    } else if (shape == "convex") {
        rep.hull_count = static_cast<u32>(hulls.size());
        f64 vol = 0.0;
        for (const Hull& h : hulls) vol += h.volume * s3;
        rep.proxy_volume_m3 = static_cast<f32>(vol);
        rep.collider_center = {0.0f, 0.0f, 0.0f}; // hull points carry their own placement
    } else if (shape == "mesh") {
        rep.proxy_volume_m3 = hull_v;
        rep.collider_center = {0.0f, 0.0f, 0.0f};
    } else if (shape != "none") {
        return make_error(ErrorCode::InvalidArgument, "unknown collider kind", o.collider);
    }
    rep.fit_ratio = rep.proxy_volume_m3 / hull_v;
    rep.mass_kg = dynamic ? (o.mass_kg > 0.0f ? o.mass_kg : (std::max)(0.1f, o.density_kg_m3 * rep.proxy_volume_m3)) : 0.0f;

    // PBR range checks (reported; single untextured materials get a normalised .yun.mat.json).
    const auto fix = [&rep](const std::string& mat, const char* field, f32 before, f32 after) {
        if (std::abs(before - after) > 1e-6f) rep.material_fixes.push_back({mat, field, before, after});
        return after;
    };
    std::string material_file;
    for (const MaterialAsset& m : scene->materials) {
        V3 bc{};
        for (u32 a = 0; a < 3; ++a) {
            const char* names[3] = {"base_color.r", "base_color.g", "base_color.b"};
            bc[a] = fix(m.name, names[a], m.base_color_factor[a], std::clamp(m.base_color_factor[a], 0.02f, 0.9f));
        }
        const f32 metal = fix(m.name, "metallic", m.metallic_factor,
                              m.metallic_factor < 0.2f ? 0.0f : (m.metallic_factor > 0.8f ? 1.0f : m.metallic_factor));
        if (metal > 0.0f && metal < 1.0f) rep.warnings.push_back("material '" + m.name + "': metallic between 0.2 and 0.8 (mixed texel?)");
        const f32 rough = fix(m.name, "roughness", m.roughness_factor, (std::max)(m.roughness_factor, 0.045f));
        for (u32 a = 0; a < 3; ++a) (void)fix(m.name, "emissive", m.emissive_factor[a], (std::min)(m.emissive_factor[a], 16.0f));
        const bool textured = !m.base_color_texture.empty() || !m.normal_texture.empty() ||
                              !m.metallic_roughness_texture.empty() || !m.emissive_texture.empty();
        if (scene->materials.size() == 1 && !textured) {
            material_file = std::format(
                "{{\n  \"version\": \"1.0\",\n  \"shader\": \"pbr_forward\",\n  \"alpha_mode\": \"opaque\",\n"
                "  \"double_sided\": {},\n  \"scalars\": {{ \"metallic\": {}, \"roughness\": {} }},\n"
                "  \"vectors\": {{ \"base_color\": [{}, {}, {}, 1.0], \"emissive\": [{}, {}, {}, 1.0] }}\n}}\n",
                m.double_sided ? "true" : "false", metal, rough, bc[0], bc[1], bc[2], (std::min)(m.emissive_factor[0], 16.0f),
                (std::min)(m.emissive_factor[1], 16.0f), (std::min)(m.emissive_factor[2], 16.0f));
        }
    }

    // Outputs.
    const fs::path out_dir = from_utf8(o.output_dir);
    std::error_code ec;
    fs::create_directories(out_dir, ec);
    if (ec) return make_error(ErrorCode::IoError, "cannot create output_dir: " + ec.message());
    const std::string name = o.name.empty() ? to_utf8(from_utf8(o.source_path).stem()) : o.name;
    const fs::path ref_dir = o.reference_dir.empty() ? out_dir : from_utf8(o.reference_dir);
    const auto rel = [&ref_dir](const fs::path& p) {
        const fs::path r = fs::absolute(p).lexically_relative(fs::absolute(ref_dir));
        return to_utf8(r.empty() ? p : r);
    };
    std::string collider_mesh;
    if (!hulls.empty()) {
        MeshRecipeModel hull_model;
        hull_model.materials.push_back({.name = "collision"});
        for (usize i = 0; i < hulls.size(); ++i) {
            hull_model.parts.push_back({.name = std::format("UCX_{}_{:02}", name, i), .material = "collision",
                                        .positions = hulls[i].points, .indices = hulls[i].indices});
        }
        auto glb = write_recipe_glb(hull_model);
        if (!glb) return std::unexpected(glb.error());
        const fs::path p = out_dir / from_utf8(name + ".collision.glb");
        if (auto r = write_file(p, glb->bytes); !r) return std::unexpected(r.error());
        rep.collision_path = to_utf8(p);
        collider_mesh = rel(p);
    }
    std::string render_mesh = rel(from_utf8(o.source_path));
    std::string trim_material;
    if (!o.trim_sheet.empty()) {
        const fs::path sheet_path = from_utf8(o.trim_sheet);
        auto sheet = load_trim_sheet(sheet_path);
        if (!sheet) return std::unexpected(sheet.error());
        auto mapped = map_scene_to_trim(*scene, *sheet, {.role = o.trim_role, .part_roles = o.trim_part_roles, .scale = s});
        if (!mapped) return std::unexpected(mapped.error());
        const fs::path p = out_dir / from_utf8(name + ".trim.glb");
        if (auto r = write_trim_glb(*mapped, p); !r) return std::unexpected(r.error());
        const TrimMeshStats stats = measure_trim_mesh(*mapped, *sheet, s);
        render_mesh = rel(p);
        trim_material = rel(sheet_path.parent_path() / from_utf8(sheet->material));
        rep.trim = ConditionTrimReport{.mesh_path = render_mesh, .material = trim_material,
                                       .sheet_license = sheet->license.spdx,
                                       .texels_per_meter = sheet->texels_per_meter,
                                       .density_min = stats.density_min, .density_max = stats.density_max,
                                       .triangles = stats.triangles};
    }
    std::string mesh_renderer = std::format("{{ \"mesh\": {}", q(render_mesh));
    if (!trim_material.empty()) {
        mesh_renderer += std::format(", \"material\": {}", q(trim_material));
    } else if (!material_file.empty()) {
        const fs::path p = out_dir / from_utf8(name + ".yun.mat.json");
        if (auto r = write_text(p, material_file); !r) return std::unexpected(r.error());
        mesh_renderer += std::format(", \"material\": {}", q(rel(p)));
    }
    mesh_renderer += " }";
    std::string collider;
    if (shape != "none") {
        collider = std::format("\"Collider\": {{ \"shape\": {}", q(shape));
        if (shape == "box") collider += ", \"half_extents\": " + v3(rep.collider_half_extents);
        if (shape == "sphere" || shape == "capsule") collider += std::format(", \"radius\": {}", rep.collider_radius);
        if (shape == "capsule") collider += std::format(", \"height\": {}", rep.collider_height);
        if (rep.collider_center != V3{0.0f, 0.0f, 0.0f}) collider += ", \"center\": " + v3(rep.collider_center);
        if (!collider_mesh.empty()) collider += ", \"mesh\": " + q(collider_mesh);
        if (shape == "mesh") collider += ", \"enhanced_edges\": true";
        collider += " }";
    }
    std::string body;
    if (o.motion != "static" || (shape != "none" && shape != "mesh")) {
        body = std::format("\"RigidBody\": {{ \"motion_type\": {}{} }}", q(o.motion),
                           dynamic ? std::format(", \"mass\": {}", rep.mass_kg) : std::string{});
    }
    std::string entity = std::format(
        "{{\n  \"id\": {},\n  \"components\": {{\n    \"Transform\": {{ \"position\": {}, \"scale\": [{}, {}, {}] }},\n"
        "    \"MeshRenderer\": {}",
        q(name), v3(rep.pivot_offset), s, s, s, mesh_renderer);
    if (!body.empty()) entity += ",\n    " + body;
    if (!collider.empty()) entity += ",\n    " + collider;
    entity += "\n  }\n}\n";
    const fs::path entity_path = out_dir / from_utf8(name + ".entity.json");
    if (auto r = write_text(entity_path, entity); !r) return std::unexpected(r.error());
    rep.entity_path = to_utf8(entity_path);

    const std::string provenance = std::format(
        "{{\n  \"format\": \"yun.provenance\",\n  \"version\": \"1.0\",\n  \"asset\": {},\n  \"source\": {},\n"
        "  \"license\": {},\n  \"author\": {},\n  \"source_url\": {},\n  \"title\": {},\n"
        "  \"tool\": \"yr::asset::condition_asset 1.0 (V-HACD 4.1 BSD-3-Clause for hulls)\",\n"
        "  \"unit\": {},\n  \"scale\": {},\n  \"collider\": {},\n  \"hulls\": {}\n}}\n",
        q(name), q(rel(from_utf8(o.source_path))), q(o.license.spdx), q(o.license.author), q(o.license.source_url),
        q(o.license.title), q(rep.unit), s, q(rep.collider_shape), rep.hull_count);
    const fs::path prov_path = out_dir / from_utf8(name + ".provenance.json");
    if (auto r = write_text(prov_path, provenance); !r) return std::unexpected(r.error());
    rep.provenance_path = to_utf8(prov_path);
    // The report on disk is portable: paths relative to reference_dir (the returned one keeps them absolute).
    AssetConditionReport disk = rep;
    for (std::string* path : {&disk.source_path, &disk.entity_path, &disk.collision_path, &disk.provenance_path}) {
        if (!path->empty()) *path = rel(from_utf8(*path));
    }
    if (auto r = write_text(out_dir / from_utf8(name + ".condition_report.json"), to_json(disk)); !r) {
        return std::unexpected(r.error());
    }
    return rep;
}

std::string to_json(const AssetConditionReport& report) {
    std::string out;
    (void)glz::write<glz::opts{.prettify = true}>(report, out);
    return out;
}

} // namespace yr::asset
