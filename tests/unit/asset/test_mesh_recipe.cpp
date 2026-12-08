// Clean-room JSON operation tree: primitives, transforms, booleans, DoS limits, render attributes
// (normals / UV / tangents) and the binary glTF round trip through the engine's loader.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/asset/mesh_recipe.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>

using namespace yr;
using Catch::Approx;

namespace {

std::array<f32, 3> extent(const asset::PartMesh& part, std::array<f32, 3>* lo_out = nullptr) {
    std::array<f32, 3> lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
    for (const auto& p : part.positions) {
        for (int a = 0; a < 3; ++a) {
            lo[a] = std::min(lo[a], p[a]);
            hi[a] = std::max(hi[a], p[a]);
        }
    }
    if (lo_out) *lo_out = lo;
    return {hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]};
}

bool fails_with(std::string_view json, std::string_view needle, const asset::MeshRecipeLimits& limits = {}) {
    const auto r = asset::build_mesh_recipe(json, limits);
    return !r && (r.error().message + r.error().detail).find(needle) != std::string::npos;
}

} // namespace

TEST_CASE("Mesh recipe primitives, transforms and booleans evaluate to closed parts", "[asset][mesh_recipe]") {
    const auto model = asset::build_mesh_recipe(R"({
        "segments": 24,
        "materials": {"wood": {"base_color": [0.5, 0.3, 0.1], "roughness": 0.8}},
        "parts": [
          {"name": "slab", "material": "wood", "shape": {"op": "box", "size": [2, 0.5, 1], "center": false}},
          {"name": "post", "shape": {"op": "translate", "offset": [0, 0.5, 0],
             "children": [{"op": "cylinder", "radius": 0.1, "height": 1.5, "center": false}]}},
          {"name": "ring", "shape": {"op": "difference", "children": [
             {"op": "cylinder", "radius": 0.5, "height": 0.2},
             {"op": "cylinder", "radius": 0.4, "height": 0.4}]}},
          {"name": "cap", "shape": {"op": "intersection", "children": [
             {"op": "sphere", "radius": 0.5}, {"op": "box", "size": [1, 1, 1], "center": false}]}},
          {"name": "rotated", "shape": {"op": "rotate", "degrees": [0, 0, 90],
             "children": [{"op": "scale", "factor": [1, 2, 1], "child": {"op": "cone", "radius": 0.2, "height": 0.5}}]}}
        ]})");
    REQUIRE(model.has_value());
    REQUIRE(model->parts.size() == 5);
    CHECK(model->materials.size() == 2); // wood + implicit default
    CHECK(model->parts[0].material == "wood");
    CHECK(model->parts[1].material == "default");

    std::array<f32, 3> lo{};
    auto e = extent(model->parts[0], &lo);
    CHECK(e[0] == Approx(2.0f));
    CHECK(e[1] == Approx(0.5f));
    CHECK(lo[1] == Approx(0.0f).margin(1e-6));
    // Cylinders stand along +Y; center false starts them at the offset.
    e = extent(model->parts[1], &lo);
    CHECK(e[1] == Approx(1.5f));
    CHECK(lo[1] == Approx(0.5f));
    CHECK(e[0] == Approx(0.2f).margin(0.01));
    // Difference leaves a hole: the ring keeps the outer extent but loses the center volume.
    e = extent(model->parts[2], &lo);
    CHECK(e[0] == Approx(1.0f).margin(0.01));
    CHECK(e[1] == Approx(0.2f));
    // Intersection keeps the +X+Y+Z octant of the sphere.
    e = extent(model->parts[3], &lo);
    CHECK(lo[0] == Approx(0.0f).margin(1e-5));
    CHECK(e[0] == Approx(0.5f).margin(0.01));
    // Rotated 90 deg about Z: the doubled-height cone now lies along X.
    e = extent(model->parts[4]);
    CHECK(e[0] == Approx(1.0f));
    CHECK(e[1] == Approx(0.4f).margin(0.01));

    for (const auto& part : model->parts) {
        const auto report = asset::lint_parts(std::span(&part, 1), {.require_ground = false});
        REQUIRE(report.has_value());
        CHECK(std::ranges::none_of(report->defects, [](const auto& d) {
            return d.type == "non_manifold" || d.type == "empty_volume";
        }));
    }
}

TEST_CASE("Mesh recipe rejects malformed input and enforces DoS limits", "[asset][mesh_recipe][security]") {
    const std::string box = R"({"op":"box","size":[1,1,1]})";
    CHECK(fails_with("[1,2", "parse"));
    CHECK(fails_with(R"({"parts":[]})", "non-empty"));
    CHECK(fails_with(R"({"parts":[{"name":"a","shape":{"op":"torus"}}]})", "unknown op"));
    CHECK(fails_with(R"({"parts":[{"name":"a","shape":{"op":"box","size":[1,1,1],"sise":2}}]})", "unknown key"));
    CHECK(fails_with(R"({"parts":[{"name":"a","shape":{"op":"box","size":[1,-1,1]}}]})", "size"));
    CHECK(fails_with(R"({"parts":[{"name":"a","shape":{"op":"box","size":[1,1e30,1]}}]})", "size"));
    CHECK(fails_with(R"({"parts":[{"name":"../x","shape":)" + box + "}]}", "name"));
    CHECK(fails_with(R"({"parts":[{"name":"a","shape":)" + box + R"(},{"name":"a","shape":)" + box + "}]}", "unique"));
    CHECK(fails_with(R"({"parts":[{"name":"a","material":"steel","shape":)" + box + "}]}", "materials"));
    CHECK(fails_with(R"({"units":"cm","parts":[{"name":"a","shape":)" + box + "}]}", "meters"));
    CHECK(fails_with(R"({"lint":{"min_thicknes":1},"parts":[{"name":"a","shape":)" + box + "}]}", "lint"));
    CHECK(fails_with(R"({"parts":[{"name":"a","shape":{"op":"sphere","radius":1,"segments":100000}}]})", "segments"));

    // Deep nesting is refused before the recursive JSON parser runs.
    std::string deep = box;
    for (int i = 0; i < 5000; ++i) {
        deep = R"({"op":"union","children":[)" + deep + "]}";
    }
    CHECK(fails_with(R"({"parts":[{"name":"a","shape":)" + deep + "}]}", "nested too deeply"));
    std::string medium = box;
    for (int i = 0; i < 11; ++i) {
        medium = R"({"op":"union","children":[)" + medium + "]}";
    }
    CHECK(fails_with(R"({"parts":[{"name":"a","shape":)" + medium + "}]}", "nesting deeper",
                     {.max_depth = 10}));

    // Node count, triangle budget, part count and byte size.
    std::string many = R"({"op":"union","children":[)" + box;
    for (int i = 0; i < 40; ++i) many += "," + box;
    many += "]}";
    const std::string many_recipe = R"({"parts":[{"name":"a","shape":)" + many + "}]}";
    CHECK(fails_with(many_recipe, "nodes", {.max_nodes = 16}));
    CHECK(fails_with(R"({"parts":[{"name":"a","shape":{"op":"sphere","radius":1,"segments":128}}]})",
                     "triangles", {.max_triangles = 1000}));
    std::string parts = R"({"parts":[)";
    for (int i = 0; i < 5; ++i) parts += std::format(R"({}{{"name":"p{}","shape":{}}})", i ? "," : "", i, box);
    parts += "]}";
    CHECK(fails_with(parts, "parts", {.max_parts = 4}));
    CHECK(fails_with(parts, "larger than", {.max_json_bytes = 64}));
    CHECK(asset::build_mesh_recipe(parts).has_value());
}

TEST_CASE("Surface mesh splits hard edges and writes unit tangents with handedness", "[asset][mesh_recipe]") {
    const auto model = asset::build_mesh_recipe(R"({"segments": 32, "parts": [
        {"name": "box", "shape": {"op": "box", "size": [1, 2, 3]}},
        {"name": "can", "shape": {"op": "cylinder", "radius": 0.5, "height": 1}}]})");
    REQUIRE(model.has_value());
    const auto box = asset::build_surface_mesh(model->parts[0], 35.0f, 1.0f);
    CHECK(box.vertices.size() == 24); // 8 corners x 3 hard faces
    CHECK(box.indices.size() == 36);
    const auto can = asset::build_surface_mesh(model->parts[1], 35.0f, 1.0f);
    // Side normals are smooth (horizontal), cap normals are flat (vertical): no 45-degree blends.
    for (const auto* mesh : {&box, &can}) {
        for (const auto& v : mesh->vertices) {
            const f32 nl = std::hypot(v.normal[0], v.normal[1], v.normal[2]);
            const f32 tl = std::hypot(v.tangent[0], v.tangent[1], v.tangent[2]);
            const f32 nt = v.normal[0] * v.tangent[0] + v.normal[1] * v.tangent[1] + v.normal[2] * v.tangent[2];
            REQUIRE(nl == Approx(1.0f).margin(1e-4));
            REQUIRE(tl == Approx(1.0f).margin(1e-4));
            REQUIRE(std::abs(nt) < 1e-4f);
            REQUIRE(std::abs(v.tangent[3]) == 1.0f);
            REQUIRE(std::isfinite(v.uv0[0]));
            REQUIRE(std::isfinite(v.uv0[1]));
        }
    }
    for (const auto& v : can.vertices) {
        const bool vertical = std::abs(v.normal[1]) > 0.999f;
        const bool horizontal = std::abs(v.normal[1]) < 1e-3f;
        REQUIRE((vertical || horizontal));
    }
    // UVs follow the box projection in meters (uv_scale 1): the 2 m tall face spans 2 V units.
    f32 vmin = 1e9f, vmax = -1e9f;
    for (const auto& v : box.vertices) {
        if (std::abs(v.normal[2]) > 0.99f) {
            vmin = std::min(vmin, v.uv0[1]);
            vmax = std::max(vmax, v.uv0[1]);
        }
    }
    CHECK(vmax - vmin == Approx(2.0f));
}

TEST_CASE("Recipe GLB loads back watertight with normals, tangents, UVs and meter scale", "[asset][mesh_recipe][glb]") {
    const auto model = asset::build_mesh_recipe(R"({
        "materials": {"stone": {"base_color": [0.4, 0.4, 0.38, 1], "roughness": 0.9},
                      "iron": {"base_color": [0.2, 0.2, 0.2], "metallic": 1, "roughness": 0.4}},
        "parts": [
          {"name": "base", "material": "stone", "shape": {"op": "box", "size": [1, 0.2, 1], "center": false}},
          {"name": "rod", "material": "iron", "shape": {"op": "translate", "offset": [0.5, 0.2, 0.5],
             "children": [{"op": "cylinder", "radius": 0.05, "height": 1.2, "center": false}]}}]})");
    REQUIRE(model.has_value());
    const auto glb = asset::write_recipe_glb(*model);
    REQUIRE(glb.has_value());
    CHECK(glb->mesh_count == 2);
    CHECK(glb->bytes.size() % 4 == 0);

    const auto path = std::filesystem::temp_directory_path() /
                      std::format("yr_recipe_{}.glb", std::chrono::steady_clock::now().time_since_epoch().count());
    {
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(glb->bytes.data()), static_cast<std::streamsize>(glb->bytes.size()));
    }
    const auto scene = asset::load_gltf_scene(path.string());
    std::filesystem::remove(path);
    REQUIRE(scene.has_value());
    REQUIRE(scene->meshes.size() == 2);
    REQUIRE(scene->materials.size() == 2);
    const auto iron = std::ranges::find(scene->materials, std::string("iron"), &asset::MaterialAsset::name);
    REQUIRE(iron != scene->materials.end());
    CHECK(iron->metallic_factor == Approx(1.0f));
    CHECK(iron->roughness_factor == Approx(0.4f));
    u64 triangles = 0;
    std::vector<asset::PartMesh> parts;
    for (const auto& mesh : scene->meshes) {
        triangles += mesh.indices.size() / 3;
        std::vector<std::array<f32, 3>> positions;
        for (const auto& v : mesh.vertices) {
            positions.push_back(v.position);
            REQUIRE(std::abs(v.tangent[3]) == 1.0f);
            REQUIRE(std::hypot(v.normal[0], v.normal[1], v.normal[2]) == Approx(1.0f).margin(1e-3));
        }
        parts.push_back(asset::weld_part(mesh.name, positions, mesh.indices));
    }
    CHECK(triangles == glb->triangle_count);
    // Welded by position the exported meshes are closed, touch and rest on the ground.
    const auto report = asset::lint_parts(parts);
    REQUIRE(report.has_value());
    CHECK(report->ok);
    CHECK(report->contact_count == 1);
    std::array<f32, 3> lo{};
    const auto e = extent(parts[1], &lo);
    CHECK(e[1] == Approx(1.2f));
    CHECK(lo[1] == Approx(0.2f));
}
