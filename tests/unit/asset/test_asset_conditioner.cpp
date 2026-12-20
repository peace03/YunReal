// Item 195 (Phase C2) Asset Conditioner: license gate, unit heuristic, pivot, LODs, collider gate
// (primitive fit vs V-HACD hull compound) and the written entity / provenance files.
#include "yunreal/asset/asset_conditioner.hpp"
#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/asset/mesh_recipe.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

using namespace yr;
using namespace yr::asset;
using Catch::Approx;

namespace {

namespace fs = std::filesystem;

fs::path write_glb(const fs::path& dir, const char* name, const char* recipe) {
    auto model = build_mesh_recipe(recipe);
    REQUIRE(model.has_value());
    auto glb = write_recipe_glb(*model);
    REQUIRE(glb.has_value());
    fs::create_directories(dir);
    const fs::path p = dir / name;
    std::ofstream f(p, std::ios::binary);
    f.write(reinterpret_cast<const char*>(glb->bytes.data()), static_cast<std::streamsize>(glb->bytes.size()));
    return p;
}

std::string slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

// A valve hand wheel modelled in centimetres: 60 cm ring (hole) - its hull is a solid disc.
constexpr const char* kRingCm = R"({"segments": 32, "materials": {"steel": {"base_color": [0.95, 0.1, 0.1, 1], "metallic": 0.9, "roughness": 0.01}},
  "parts": [{"name": "rim", "material": "steel", "shape": {"op": "difference", "children": [
    {"op": "cylinder", "radius": 30, "height": 6}, {"op": "cylinder", "radius": 24, "height": 8}]}}]})";
constexpr const char* kCrate = R"({"materials": {"wood": {"base_color": [0.4, 0.3, 0.2, 1], "roughness": 0.8}},
  "parts": [{"name": "crate", "material": "wood", "shape": {"op": "box", "size": [0.8, 0.6, 0.6]}}]})";

} // namespace

TEST_CASE("Asset Conditioner gates licenses and triangle meshes on dynamic bodies", "[asset][c2][conditioner]") {
    const fs::path dir = fs::temp_directory_path() / "yr_c2_conditioner_gate";
    const fs::path src = write_glb(dir, "crate.glb", kCrate);
    AssetConditionOptions o{.source_path = src.string(), .output_dir = (dir / "out").string()};
    o.license.spdx = "CC-BY-NC-4.0";
    CHECK_FALSE(condition_asset(o).has_value());
    o.license.spdx = "CC-BY-4.0";
    CHECK_FALSE(condition_asset(o).has_value()); // attribution needs an author
    o.license.author = "Someone";
    o.motion = "dynamic";
    o.collider = "mesh";
    CHECK_FALSE(condition_asset(o).has_value()); // dynamic triangle mesh refused
    o.collider = "auto";
    auto rep = condition_asset(o);
    REQUIRE(rep.has_value());
    CHECK(rep->collider_shape == "box");
    CHECK(rep->unit == "meters");
    CHECK(rep->fit_ratio == Approx(1.0f).margin(0.05f));
    CHECK(rep->mass_kg == Approx(400.0f * 0.8f * 0.6f * 0.6f).epsilon(0.05));
    CHECK(rep->pivot_offset[1] == Approx(0.3f).margin(1e-3f)); // bottom pivot: the centred crate moves up 30 cm
    CHECK(rep->collider_center[1] == Approx(0.0f).margin(1e-3f)); // ...and its box stays on the entity origin
    fs::remove_all(dir);
}

TEST_CASE("Asset Conditioner: centimetre ring becomes a V-HACD hull compound", "[asset][c2][conditioner]") {
    const fs::path dir = fs::temp_directory_path() / "yr_c2_conditioner_ring";
    const fs::path src = write_glb(dir, "wheel.glb", kRingCm);
    AssetConditionOptions o{.source_path = src.string(), .output_dir = (dir / "out").string(), .name = "wheel",
                            .motion = "dynamic", .vhacd_resolution = 20000};
    o.license.spdx = "self-generated";
    auto rep = condition_asset(o);
    REQUIRE(rep.has_value());
    CHECK(rep->unit == "centimeters");
    CHECK(rep->scale == Approx(0.01f));
    CHECK(rep->size_m[0] == Approx(0.6f).margin(0.01f));
    CHECK(rep->collider_shape == "convex");
    CHECK(rep->hull_count >= 4);
    CHECK(rep->fit_ratio < 1.6f);
    REQUIRE(rep->lods.size() == 3);
    CHECK(rep->lods[2].triangles <= rep->lods[0].triangles);
    // PBR ranges: albedo 0.95 -> 0.9, metallic 0.9 -> 1, roughness 0.01 -> 0.045.
    CHECK(rep->material_fixes.size() >= 3);
    std::printf("C2METRIC conditioner ring hulls=%u fit=%.3f mesh_v=%.5f hull_v=%.5f decompose_ms=%.1f lods=%llu/%llu/%llu\n",
                rep->hull_count, rep->fit_ratio, rep->mesh_volume_m3, rep->hull_volume_m3, rep->decompose_ms,
                static_cast<unsigned long long>(rep->lods[0].triangles), static_cast<unsigned long long>(rep->lods[1].triangles),
                static_cast<unsigned long long>(rep->lods[2].triangles));
    const std::string entity = slurp(rep->entity_path);
    CHECK(entity.find("\"convex\"") != std::string::npos);
    CHECK(entity.find("wheel.collision.glb") != std::string::npos);
    CHECK(slurp(rep->provenance_path).find("self-generated") != std::string::npos);
    auto hulls = load_gltf_scene(rep->collision_path);
    REQUIRE(hulls.has_value());
    CHECK(hulls->meshes.size() == rep->hull_count);
    // Static: the same ring keeps its triangles (mesh collider with enhanced internal edges).
    o.motion = "static";
    o.output_dir = (dir / "static").string();
    auto st = condition_asset(o);
    REQUIRE(st.has_value());
    CHECK(st->collider_shape == "mesh");
    CHECK(slurp(st->entity_path).find("enhanced_edges") != std::string::npos);
    fs::remove_all(dir);
}
