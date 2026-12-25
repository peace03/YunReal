// Phase H-d trim sheets: schema gate, the shipped sample, constant texel density of quads and of
// re-mapped models, and the Asset Conditioner step.
#include "yunreal/asset/asset_conditioner.hpp"
#include "yunreal/asset/image_io.hpp"
#include "yunreal/asset/mesh_recipe.hpp"
#include "yunreal/asset/trim_sheet.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>

using namespace yr;
using namespace yr::asset;
using Catch::Approx;
namespace fs = std::filesystem;

namespace {

const fs::path kSheet = fs::path(YR_TRIM_SHEETS_DIR) / "industrial" / "trim_sheet.json";

std::string slurp(const fs::path& p) {
    std::ifstream f(p); // text mode: a Windows checkout may have CRLF
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

std::string replaced(std::string text, const std::string& from, const std::string& to) {
    const auto at = text.find(from);
    REQUIRE(at != std::string::npos);
    return text.replace(at, from.size(), to);
}

} // namespace

TEST_CASE("Trim sheet: the shipped CC0 sample loads and its files match the spec", "[asset][trim][phase-hd]") {
    const auto sheet = load_trim_sheet(kSheet);
    if (!sheet) FAIL(sheet.error().message << " " << sheet.error().detail);
    CHECK(sheet->license.spdx == "CC0-1.0");
    for (const char* role : {"wall_panel", "bevel_edge", "baseboard", "door_frame", "pipe", "vent", "bolt_strip"}) {
        CHECK(find_trim_strip(*sheet, role) != nullptr);
    }
    const std::string material = slurp(kSheet.parent_path() / sheet->material);
    for (const TrimMap* m : {&sheet->maps.albedo, &sheet->maps.normal, &sheet->maps.roughness}) {
        const auto image = load_image_rgba8((kSheet.parent_path() / m->path).string());
        REQUIRE(image.has_value());
        CHECK(image->width == sheet->texture_size[0]);
        CHECK(image->height == sheet->texture_size[1]);
        CHECK(material.find(m->path) != std::string::npos);
    }
}

TEST_CASE("Trim sheet: invalid specs are refused", "[asset][trim][phase-hd]") {
    const std::string good = slurp(kSheet);
    REQUIRE(parse_trim_sheet(good).has_value());
    CHECK_FALSE(parse_trim_sheet("{").has_value());
    CHECK_FALSE(parse_trim_sheet(replaced(good, "\"wall_panel\",\n      \"v_min\"", "\"wall\",\n      \"v_min\"")).has_value());
    CHECK_FALSE(parse_trim_sheet(replaced(good, "\"texels_per_meter\": 512.0", "\"texels_per_meter\": 0")).has_value());
    CHECK_FALSE(parse_trim_sheet(replaced(good, "\"texels_per_meter\"", "\"texel_per_meter\"")).has_value());
    CHECK_FALSE(parse_trim_sheet(replaced(good, "CC0-1.0", "CC-BY-NC-4.0")).has_value());
    CHECK_FALSE(parse_trim_sheet(replaced(good, "industrial_albedo.jpg", "../secret.jpg")).has_value());
    CHECK_FALSE(parse_trim_sheet(replaced(good, "\"gutter_px\": 8", "\"gutter_px\": 9")).has_value()); // strips too close
    CHECK_FALSE(load_trim_sheet(kSheet.parent_path() / "missing.json").has_value());
}

TEST_CASE("Trim sheet: quads keep the texel density and stay inside their strip", "[asset][trim][phase-hd]") {
    const auto sheet = load_trim_sheet(kSheet);
    REQUIRE(sheet.has_value());
    for (const TrimStrip& strip : sheet->strips) {
        for (const f32 height : {0.05f, 0.25f, 1.5f, 3.5f}) {
            MeshAsset mesh;
            append_trim_quad(mesh, *sheet, strip,
                             {.corner = {-37.3f, 0.0f, 12.1f}, .length_m = 7.3f, .height_m = height, .u0_m = -37.3f,
                              .v0_m = -0.4f, .shift_seed = 7});
            const TrimMeshStats s = measure_trim_mesh(mesh, *sheet);
            INFO(strip.id << " height " << height);
            CHECK(s.outside_strip == 0);
            CHECK(s.density_min == Approx(512.0f).epsilon(2e-3));
            CHECK(s.density_max == Approx(512.0f).epsilon(2e-3));
            f32 area = 0.0f;
            for (const auto& [id, a] : s.area_m2) area += a;
            CHECK(area == Approx(7.3f * height).epsilon(0.01)); // rows cover the whole face, once
        }
    }
    // Two coplanar faces with world-anchored U meet without a jump (whole sheet widths apart).
    MeshAsset a, b;
    const TrimStrip& wall = *find_trim_strip(*sheet, "wall_panel");
    append_trim_quad(a, *sheet, wall, {.length_m = 3.0f, .height_m = 1.0f, .u0_m = 2.5f, .shift_seed = 3});
    append_trim_quad(b, *sheet, wall, {.corner = {3.0f, 0, 0}, .length_m = 3.0f, .height_m = 1.0f, .u0_m = 5.5f, .shift_seed = 3});
    const f32 jump = a.vertices[1].uv0[0] - b.vertices[0].uv0[0];
    CHECK(std::abs(jump - std::round(jump)) < 1e-4f);
    CHECK(pick_trim_strip(*sheet, 0.2f)->id == "baseboard");
    CHECK(pick_trim_strip(*sheet, 9.0f)->id == "wall_panel");
}

TEST_CASE("Asset Conditioner: trim_sheet re-maps a model and points the entity at the sheet", "[asset][trim][conditioner][phase-hd]") {
    const fs::path dir = fs::temp_directory_path() / "yr_hd_conditioner";
    fs::create_directories(dir);
    // A 2.5 m x 2 m wall block with a rotated beam, authored in centimetres.
    auto model = build_mesh_recipe(R"({"materials": {"paint": {"base_color": [0.5, 0.5, 0.5, 1]}}, "parts": [
      {"name": "wall", "material": "paint", "shape": {"op": "box", "size": [250, 200, 20]}},
      {"name": "beam", "material": "paint", "shape": {"op": "rotate", "degrees": [0, 0, 30], "child": {"op": "box", "size": [150, 15, 40]}}}]})");
    if (!model) FAIL(model.error().message << " " << model.error().detail);
    auto glb = write_recipe_glb(*model);
    REQUIRE(glb.has_value());
    const fs::path src = dir / "block.glb";
    std::ofstream(src, std::ios::binary).write(reinterpret_cast<const char*>(glb->bytes.data()), static_cast<std::streamsize>(glb->bytes.size()));

    AssetConditionOptions o{.source_path = src.string(), .output_dir = (dir / "out").string(), .license = {.spdx = "self-generated"}};
    auto plain = condition_asset(o);
    REQUIRE(plain.has_value());
    CHECK_FALSE(plain->trim.has_value());
    CHECK(slurp(plain->entity_path).find("block.glb") != std::string::npos);

    o.trim_sheet = kSheet.string();
    o.trim_role = "wall_panel";
    o.trim_part_roles = {{"beam", "auto"}};
    auto rep = condition_asset(o);
    if (!rep) FAIL(rep.error().message << " " << rep.error().detail);
    CHECK(rep->unit == "centimeters");
    REQUIRE(rep->trim.has_value());
    CHECK(rep->trim->density_min == Approx(512.0f).epsilon(5e-3));
    CHECK(rep->trim->density_max == Approx(512.0f).epsilon(5e-3));
    const std::string entity = slurp(rep->entity_path);
    CHECK(entity.find("block.trim.glb") != std::string::npos);
    CHECK(entity.find("industrial.yun.mat.json") != std::string::npos);
    const auto sheet = load_trim_sheet(kSheet);
    auto loaded = load_gltf_scene((dir / "out" / "block.trim.glb").string());
    REQUIRE(loaded.has_value());
    CHECK(measure_trim_mesh(loaded->meshes.front(), *sheet, rep->scale).outside_strip == 0);
    f64 area = 0.0;
    for (const auto& [id, a] : measure_trim_mesh(loaded->meshes.front(), *sheet, rep->scale).area_m2) area += a;
    CHECK(area == Approx(2 * (2.5 * 2 + 2.5 * .2 + 2 * .2) + 2 * (1.5 * .15 + 1.5 * .4 + .15 * .4)).epsilon(0.01));

    o.trim_part_roles = {{"beam", "roof_tile"}};
    CHECK_FALSE(condition_asset(o).has_value());
    fs::remove_all(dir);
}
