// Mechanical lint: the five injected defects (2 cm penetration, thin wall, 4 cm float, 1 mm float,
// detached part) are each detected with the right part and size, and the fixed recipes pass.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/asset/mesh_recipe.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <vector>

using namespace yr;
using Catch::Approx;

namespace {

/// Box part centered at (x, y, z).
std::string box(const std::string& name, f64 sx, f64 sy, f64 sz, f64 x, f64 y, f64 z) {
    return std::format(R"({{"name":"{}","shape":{{"op":"translate","offset":[{},{},{}],)"
                       R"("children":[{{"op":"box","size":[{},{},{}]}}]}}}})",
                       name, x, y, z, sx, sy, sz);
}

/// 1.0 x 0.6 table, 0.74 m tall: four 5 cm legs carry a 4 cm top (top surface at y = 0.74).
std::vector<std::string> table(f64 lift = 0.0) {
    std::vector<std::string> parts;
    int i = 0;
    for (const f64 x : {-0.45, 0.45}) {
        for (const f64 z : {-0.25, 0.25}) {
            parts.push_back(box(std::format("leg{}", i++), 0.05, 0.7, 0.05, x, 0.35 + lift, z));
        }
    }
    parts.push_back(box("top", 1.0, 0.04, 0.6, 0.0, 0.72 + lift, 0.0));
    return parts;
}

asset::MeshLintReport lint(const std::vector<std::string>& parts, const std::string& options = "") {
    std::string json = "{";
    if (!options.empty()) json += R"("lint":)" + options + ",";
    json += R"("parts":[)";
    for (std::size_t i = 0; i < parts.size(); ++i) json += (i ? "," : "") + parts[i];
    json += "]}";
    auto model = asset::build_mesh_recipe(json);
    REQUIRE(model.has_value());
    auto report = asset::lint_parts(model->parts, model->lint);
    REQUIRE(report.has_value());
    return *report;
}

std::vector<asset::MeshLintDefect> of_type(const asset::MeshLintReport& r, std::string_view type) {
    std::vector<asset::MeshLintDefect> out;
    std::ranges::copy_if(r.defects, std::back_inserter(out), [&](const auto& d) { return d.type == type; });
    return out;
}

} // namespace

TEST_CASE("Lint passes a sound table and reports its ground contacts", "[asset][mesh_lint]") {
    const auto r = lint(table());
    CHECK(r.ok);
    CHECK(r.defects.empty());
    CHECK(r.part_count == 5);
    CHECK(r.contact_count == 4);
    CHECK(r.grounded_parts.size() == 4);
}

TEST_CASE("Lint detects a 2 cm penetration between parts", "[asset][mesh_lint][defect]") {
    auto parts = std::vector{box("crate_a", 0.5, 0.4, 0.5, 0.0, 0.2, 0.0), box("crate_b", 0.5, 0.4, 0.5, 0.48, 0.2, 0.0)};
    const auto bad = lint(parts);
    const auto hits = of_type(bad, "penetration");
    REQUIRE(hits.size() == 1);
    CHECK(hits[0].part == "crate_a");
    CHECK(hits[0].other_part == "crate_b");
    CHECK(hits[0].value == Approx(0.02).margin(1e-6));
    CHECK_FALSE(bad.ok);
    // An intended overlap can be allowed by name.
    CHECK(lint(parts, R"({"allowed_overlaps":[["crate_b","crate_a"]]})").ok);
    // Fixed: the crates touch face to face.
    parts[1] = box("crate_b", 0.5, 0.4, 0.5, 0.5, 0.2, 0.0);
    const auto fixed = lint(parts);
    CHECK(fixed.ok);
    CHECK(fixed.contact_count == 1);
}

TEST_CASE("Lint detects thin walls in shells and plates", "[asset][mesh_lint][defect]") {
    // A lantern glass shell with 2 mm walls (closed hollow box).
    const auto shell = [](f64 wall) {
        const f64 inner = 0.3 - 2.0 * wall;
        return std::format(R"({{"name":"glass","shape":{{"op":"translate","offset":[0,0.15,0],"children":[)"
                           R"({{"op":"difference","children":[{{"op":"box","size":[0.3,0.3,0.3]}},)"
                           R"({{"op":"box","size":[{},{},{}]}}]}}]}}}})",
                           inner, inner, inner);
    };
    auto bad = lint({shell(0.002)});
    auto hits = of_type(bad, "thin_wall");
    REQUIRE(hits.size() == 1);
    CHECK(hits[0].part == "glass");
    CHECK(hits[0].value == Approx(0.002).margin(1e-4));
    // A 2 mm plate is caught by its bounding box.
    bad = lint({box("plate", 0.4, 0.002, 0.4, 0.0, 0.001, 0.0)});
    hits = of_type(bad, "thin_wall");
    REQUIRE(hits.size() == 1);
    CHECK(hits[0].value == Approx(0.002).margin(1e-6));
    // Fixed: 10 mm walls, 10 mm plate. Cones and spheres do not trip the probe at their tips.
    CHECK(lint({shell(0.01)}).ok);
    CHECK(lint({box("plate", 0.4, 0.01, 0.4, 0.0, 0.005, 0.0)}).ok);
    const auto tips = lint({R"({"name":"spire","shape":{"op":"cone","radius":0.3,"height":1.2,"center":false}})",
                            R"({"name":"ball","shape":{"op":"translate","offset":[1,0.2,0],"children":[{"op":"sphere","radius":0.2}]}})"});
    for (const auto& d : tips.defects) {
        INFO(d.type << " " << d.part << " " << d.value << " " << d.hint);
        CHECK(false);
    }
}

TEST_CASE("Lint detects a vase floating 4 cm above the table", "[asset][mesh_lint][defect]") {
    auto parts = table();
    parts.push_back(box("vase", 0.1, 0.1, 0.1, 0.0, 0.74 + 0.04 + 0.05, 0.0));
    const auto bad = lint(parts);
    REQUIRE(bad.defects.size() == 1);
    const auto& d = bad.defects[0];
    CHECK(d.type == "floating");
    CHECK(d.part == "vase");
    CHECK(d.other_part == "top");
    CHECK(d.value == Approx(0.04).margin(1e-5));
    parts.back() = box("vase", 0.1, 0.1, 0.1, 0.0, 0.74 + 0.05, 0.0);
    CHECK(lint(parts).ok);
}

TEST_CASE("Lint detects a 1 mm float above a support and above the ground", "[asset][mesh_lint][defect]") {
    auto parts = table();
    parts.push_back(box("cup", 0.08, 0.1, 0.08, 0.2, 0.74 + 0.001 + 0.05, 0.1));
    auto bad = lint(parts);
    REQUIRE(bad.defects.size() == 1);
    CHECK(bad.defects[0].type == "floating");
    CHECK(bad.defects[0].part == "cup");
    CHECK(bad.defects[0].other_part == "top");
    CHECK(bad.defects[0].value == Approx(0.001).margin(1e-5));

    // The whole table 1 mm above the ground: one island of all five parts, reported once.
    bad = lint(table(0.001));
    REQUIRE(bad.defects.size() == 1);
    CHECK(bad.defects[0].type == "floating");
    CHECK(bad.defects[0].other_part == "ground");
    CHECK(bad.defects[0].value == Approx(0.001).margin(1e-5));
    CHECK(bad.defects[0].parts.size() == 5);
    CHECK(bad.grounded_parts.empty());

    parts.back() = box("cup", 0.08, 0.1, 0.08, 0.2, 0.74 + 0.05, 0.1);
    CHECK(lint(parts).ok);
    CHECK(lint(table(0.0)).ok);
}

TEST_CASE("Lint detects a horizontally detached part", "[asset][mesh_lint][defect]") {
    // A lamp hung 5 cm beside its 2 m post: nothing below it but the ground 1.75 m down.
    std::vector parts{box("post", 0.1, 2.0, 0.1, 0.0, 1.0, 0.0), box("lamp", 0.1, 0.1, 0.1, 0.15, 1.8, 0.0)};
    const auto bad = lint(parts);
    REQUIRE(bad.defects.size() == 1);
    CHECK(bad.defects[0].type == "disconnected");
    CHECK(bad.defects[0].part == "lamp");
    CHECK(bad.defects[0].other_part == "post");
    CHECK(bad.defects[0].value == Approx(0.05).margin(1e-5));
    parts[1] = box("lamp", 0.1, 0.1, 0.1, 0.1, 1.8, 0.0);
    CHECK(lint(parts).ok);

    // single_assembly: a crate standing apart from the table is its own island.
    auto apart = table();
    apart.push_back(box("crate", 0.3, 0.3, 0.3, 2.0, 0.15, 0.0));
    CHECK(lint(apart).ok); // two grounded objects are fine by default
    const auto island = lint(apart, R"({"single_assembly":true})");
    REQUIRE(island.defects.size() == 1);
    CHECK(island.defects[0].type == "disconnected");
    CHECK(island.defects[0].part == "crate");
    CHECK(island.defects[0].value == Approx(std::hypot(1.85 - 0.475, 0.225 - 0.15)).margin(1e-4));
}

TEST_CASE("Lint reports open meshes and anchored parts", "[asset][mesh_lint]") {
    auto model = asset::build_mesh_recipe(R"({"parts":[{"name":"cube","shape":{"op":"box","size":[1,1,1]}}]})");
    REQUIRE(model.has_value());
    auto open = model->parts[0];
    open.name = "open";
    open.indices.resize(open.indices.size() - 3); // drop one triangle
    auto report = asset::lint_parts(std::span(&open, 1));
    REQUIRE(report.has_value());
    REQUIRE(report->defects.size() == 1);
    CHECK(report->defects[0].type == "non_manifold");
    CHECK(report->defects[0].value == 3.0);

    auto bad_index = model->parts[0];
    bad_index.indices[0] = 999;
    CHECK_FALSE(asset::lint_parts(std::span(&bad_index, 1)).has_value());

    // A wall-mounted sign: anchored, so its bracket is supported without touching the ground.
    const auto r = lint({box("wall_plate", 0.2, 0.3, 0.02, 0.0, 1.5, 0.0), box("arm", 0.4, 0.03, 0.03, 0.2, 1.5, 0.025)},
                        R"({"anchored_parts":["wall_plate"]})");
    CHECK(r.ok);

    asset::MeshLintOptions options;
    CHECK_FALSE(asset::parse_mesh_lint_options(R"({"contact_tolerance":-1})", options).has_value());
    CHECK_FALSE(asset::parse_mesh_lint_options(R"({"unknown":1})", options).has_value());
    REQUIRE(asset::parse_mesh_lint_options(R"({"min_thickness":0.01,"single_assembly":true})", options).has_value());
    CHECK(options.min_thickness == 0.01);
    CHECK(options.single_assembly);
}

TEST_CASE("Experiment D prop recipes evaluate, export and lint clean", "[asset][mesh_lint][props]") {
    const std::filesystem::path dir = YR_EXP_D_RECIPES_DIR;
    for (const char* name : {"jeju_jeongnang_wall.json", "table_bench.json", "lighthouse_lantern.json"}) {
        INFO(name);
        std::ifstream in(dir / name, std::ios::binary);
        REQUIRE(in.good());
        const std::string json{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        const auto model = asset::build_mesh_recipe(json);
        REQUIRE(model.has_value());
        const auto report = asset::lint_parts(model->parts, model->lint);
        REQUIRE(report.has_value());
        std::string defects;
        for (const auto& d : report->defects) {
            defects += std::format("{} {} / {} {}: {}; ", d.type, d.part, d.other_part, d.value, d.hint);
        }
        INFO(defects);
        CHECK(report->ok);
        const auto glb = asset::write_recipe_glb(*model);
        REQUIRE(glb.has_value());
        CHECK(glb->triangle_count > 100);
        CHECK(glb->skipped_parts.empty());
    }
}
