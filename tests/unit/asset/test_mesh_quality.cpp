// Render-quality metrics: injected razor edges, pinches, slivers, UV overlap and uneven texel
// density are found; clean meshes (an atlas-mapped cube, recipe primitives) pass.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/asset/mesh_quality.hpp"
#include "yunreal/asset/mesh_recipe.hpp"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <sstream>

namespace {

using yr::f32;
using yr::f64;
using yr::u32;
using yr::asset::QualityMesh;

/// Unit cube, one quad per face (split vertices). Face f maps to UV cell (f % 3, f / 3) of a
/// 3 x 2 atlas with `size[f]` wide islands; `stacked` maps every face onto the same square.
QualityMesh cube(const std::array<f32, 6>& size, bool stacked = false) {
    QualityMesh m{.name = "cube"};
    // Corners of each face, counter-clockwise seen from outside.
    const std::array<std::array<std::array<f32, 3>, 4>, 6> faces{{
        {{{1, 0, 0}, {1, 1, 0}, {1, 1, 1}, {1, 0, 1}}},
        {{{0, 0, 0}, {0, 0, 1}, {0, 1, 1}, {0, 1, 0}}},
        {{{0, 1, 0}, {0, 1, 1}, {1, 1, 1}, {1, 1, 0}}},
        {{{0, 0, 0}, {1, 0, 0}, {1, 0, 1}, {0, 0, 1}}},
        {{{0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}}},
        {{{0, 0, 0}, {0, 1, 0}, {1, 1, 0}, {1, 0, 0}}},
    }};
    const std::array<std::array<f32, 2>, 4> corner{{{0, 0}, {1, 0}, {1, 1}, {0, 1}}};
    for (u32 f = 0; f < 6; ++f) {
        const u32 base = static_cast<u32>(m.positions.size());
        const f32 u0 = stacked ? 0.0f : static_cast<f32>(f % 3) / 3.0f + 0.01f;
        const f32 v0 = stacked ? 0.0f : static_cast<f32>(f / 3) / 3.0f + 0.01f;
        for (u32 k = 0; k < 4; ++k) {
            m.positions.push_back(faces[f][k]);
            m.uvs.push_back({u0 + corner[k][0] * size[f], v0 + corner[k][1] * size[f]});
        }
        for (const u32 i : {0u, 1u, 2u, 0u, 2u, 3u}) {
            m.indices.push_back(base + i);
        }
    }
    return m;
}

constexpr std::array<f32, 6> kEven{0.3f, 0.3f, 0.3f, 0.3f, 0.3f, 0.3f};

/// Closed triangular prism (knife): apex angle `apex_deg`, height 1, depth 1.
QualityMesh knife(double apex_deg) {
    const f32 half = static_cast<f32>(std::tan(apex_deg * std::numbers::pi / 360.0));
    QualityMesh m{.name = "knife"};
    m.positions = {{-half, 0, 0}, {half, 0, 0}, {0, 1, 0}, {-half, 0, 1}, {half, 0, 1}, {0, 1, 1}};
    m.indices = {0, 2, 1, 3, 4, 5,          // caps
                 0, 1, 4, 0, 4, 3,          // bottom
                 1, 2, 5, 1, 5, 4,          // right
                 2, 0, 3, 2, 3, 5};         // left
    return m;
}

/// Closed cone: apex on top, planar base fanned from its center.
QualityMesh cone(u32 segments, f32 radius, f32 height) {
    QualityMesh m{.name = "cone"};
    m.positions.push_back({0, height, 0});
    m.positions.push_back({0, 0, 0});
    for (u32 i = 0; i < segments; ++i) {
        const f64 a = 2.0 * std::numbers::pi * i / segments;
        m.positions.push_back({radius * static_cast<f32>(std::cos(a)), 0, radius * static_cast<f32>(std::sin(a))});
    }
    for (u32 i = 0; i < segments; ++i) {
        const u32 a = 2 + i;
        const u32 b = 2 + (i + 1) % segments;
        m.indices.insert(m.indices.end(), {0, b, a, 1, a, b});
    }
    return m;
}

yr::asset::MeshQualityReport analyze(const std::vector<QualityMesh>& meshes, yr::asset::MeshQualityOptions o = {}) {
    auto r = yr::asset::analyze_mesh_quality(meshes, o);
    REQUIRE(r.has_value());
    return *r;
}

bool has(const yr::asset::MeshQualityReport& r, const char* type) {
    return std::ranges::any_of(r.defects, [&](const auto& d) { return d.type == type; });
}

} // namespace

TEST_CASE("Clean atlas-mapped cube passes every quality metric", "[asset][mesh_quality]") {
    const auto r = analyze({cube(kEven)});
    CHECK(r.ok);
    CHECK(r.defects.empty());
    CHECK(r.total.razor_edge_ratio == 0.0);
    CHECK(r.total.shading_pinch_count == 0);
    CHECK(r.total.sliver_ratio == 0.0);
    REQUIRE(r.total.uv_overlap_ratio.has_value());
    CHECK(*r.total.uv_overlap_ratio == 0.0);
    REQUIRE(r.total.texel_density_cv.has_value());
    CHECK(*r.total.texel_density_cv < 1e-3);
    CHECK(r.total.edge_count == 18); // 12 cube edges + 6 face diagonals after welding
}

TEST_CASE("Razor edges of a knife prism are found by length", "[asset][mesh_quality]") {
    const auto r = analyze({knife(10.0)});
    CHECK(has(r, "razor_edge"));
    CHECK(r.total.razor_edge_count == 1);
    CHECK(r.total.razor_edge_ratio > 0.05);
    CHECK(r.total.razor_edge_ratio < 0.15);
    // The 85 degree base edges turn by 95 degrees: below the default 100, razor only when lowered.
    yr::asset::MeshQualityOptions o;
    o.razor_angle_deg = 90.0;
    CHECK(analyze({knife(10.0)}, o).total.razor_edge_count == 3);
    o.razor_angle_deg = 175.0;
    CHECK_FALSE(has(analyze({knife(10.0)}, o), "razor_edge"));
}

TEST_CASE("A cone apex is one shading pinch; its flat base fan is not", "[asset][mesh_quality]") {
    const auto r = analyze({cone(48, 0.5f, 1.0f)});
    CHECK(r.total.shading_pinch_count == 1);
    CHECK(has(r, "shading_pinch"));
    // Few segments: wide apex corners, no pinch.
    CHECK(analyze({cone(8, 0.5f, 1.0f)}).total.shading_pinch_count == 0);
}

TEST_CASE("Sliver triangles are counted against the sliver ratio", "[asset][mesh_quality]") {
    QualityMesh m = cube(kEven);
    for (u32 i = 0; i < 4; ++i) { // needles 1 m long, 1 mm wide, outside the cube
        const auto base = static_cast<u32>(m.positions.size());
        const f32 z = 2.0f + static_cast<f32>(i);
        m.positions.insert(m.positions.end(), {{0, 0, z}, {1, 0, z}, {0.5f, 0.001f, z}});
        m.uvs.insert(m.uvs.end(), {{0.9f, 0.9f}, {0.95f, 0.9f}, {0.92f, 0.95f}});
        m.indices.insert(m.indices.end(), {base, base + 1, base + 2});
    }
    yr::asset::MeshQualityOptions o;
    o.max_texel_density_cv = 100.0; // the needles' UVs are not the point here
    const auto r = analyze({m}, o);
    CHECK(r.total.sliver_count == 4);
    CHECK(r.total.sliver_ratio == Catch::Approx(4.0 / 16.0));
    CHECK(has(r, "sliver"));
    CHECK(r.defects.size() == 1);
}

TEST_CASE("UV overlap and uneven texel density are found", "[asset][mesh_quality]") {
    const auto stacked = analyze({cube(kEven, true)});
    REQUIRE(stacked.total.uv_overlap_ratio.has_value());
    CHECK(*stacked.total.uv_overlap_ratio > 0.95);
    CHECK(has(stacked, "uv_overlap"));
    CHECK_FALSE(has(stacked, "texel_density"));
    yr::asset::MeshQualityOptions tiling;
    tiling.check_uv_overlap = false;
    CHECK(analyze({cube(kEven, true)}, tiling).ok);

    const auto uneven = analyze({cube({0.3f, 0.075f, 0.075f, 0.075f, 0.075f, 0.075f})});
    REQUIRE(uneven.total.texel_density_cv.has_value());
    CHECK(*uneven.total.texel_density_cv == Catch::Approx(0.745).margin(0.01));
    CHECK(has(uneven, "texel_density"));
    CHECK_FALSE(has(uneven, "uv_overlap"));

    // No UVs: the UV metrics are absent, not zero.
    QualityMesh bare = knife(60.0);
    const auto r = analyze({bare});
    CHECK_FALSE(r.total.has_uv);
    CHECK_FALSE(r.total.uv_overlap_ratio.has_value());
}

TEST_CASE("Recipe primitives pass the default quality limits", "[asset][mesh_quality]") {
    const auto model = yr::asset::build_mesh_recipe(R"({"parts":[
      {"name":"post","shape":{"op":"translate","offset":[0,0.5,0],"children":[{"op":"cylinder","radius":0.1,"height":1}]}},
      {"name":"ball","shape":{"op":"translate","offset":[0,1.2,0],"children":[{"op":"sphere","radius":0.2}]}},
      {"name":"slab","shape":{"op":"translate","offset":[0,0.05,0],"children":[{"op":"box","size":[1,0.1,0.6]}]}}]})");
    REQUIRE(model.has_value());
    const auto meshes = yr::asset::quality_meshes_from_recipe(*model);
    REQUIRE(meshes.size() == 3);
    yr::asset::MeshQualityOptions o;
    o.check_uv_overlap = false; // box-projected UVs tile on purpose
    const auto r = analyze(meshes, o);
    for (const auto& d : r.defects) {
        WARN(d.type << " " << d.part << " " << d.value << " " << d.hint);
    }
    CHECK(r.ok);
    CHECK(r.total.has_uv);
}

TEST_CASE("Experiment D recipes: quality metrics are reported", "[asset][mesh_quality]") {
    for (const char* name : {"jeju_jeongnang_wall", "table_bench", "lighthouse_lantern"}) {
        std::ifstream in(std::filesystem::path(YR_EXP_D_RECIPES_DIR) / (std::string(name) + ".json"));
        REQUIRE(in.good());
        std::stringstream text;
        text << in.rdbuf();
        const auto model = yr::asset::build_mesh_recipe(text.str());
        REQUIRE(model.has_value());
        yr::asset::MeshQualityOptions o;
        o.check_uv_overlap = false;
        const auto r = analyze(yr::asset::quality_meshes_from_recipe(*model), o);
        WARN(name << ": razor " << r.total.razor_edge_ratio << " pinch " << r.total.shading_pinch_count
                  << " sliver " << r.total.sliver_ratio << " texel_cv " << r.total.texel_density_cv.value_or(-1)
                  << " tris " << r.total.triangle_count << " ms " << r.quality_ms);
        CHECK(r.total.triangle_count > 0);
    }
}

TEST_CASE("Quality input and options are validated", "[asset][mesh_quality]") {
    QualityMesh bad = knife(30.0);
    bad.indices.push_back(99);
    bad.indices.push_back(0);
    bad.indices.push_back(1);
    CHECK_FALSE(yr::asset::analyze_mesh_quality(std::vector{bad}).has_value());
    QualityMesh uv = knife(30.0);
    uv.uvs.resize(2);
    CHECK_FALSE(yr::asset::analyze_mesh_quality(std::vector{uv}).has_value());
    CHECK_FALSE(yr::asset::analyze_mesh_quality(std::vector{knife(30.0)}, {}, 3).has_value());

    yr::asset::MeshQualityOptions o;
    CHECK(yr::asset::parse_mesh_quality_options(R"({"max_sliver_ratio":0.2,"uv_grid":64})", o).has_value());
    CHECK(o.max_sliver_ratio == 0.2);
    CHECK(o.uv_grid == 64);
    CHECK_FALSE(yr::asset::parse_mesh_quality_options(R"({"max_slivers":1})", o).has_value());
    CHECK_FALSE(yr::asset::parse_mesh_quality_options(R"({"max_sliver_ratio":2})", o).has_value());
    CHECK_FALSE(yr::asset::parse_mesh_quality_options(R"({"uv_grid":4})", o).has_value());
}
