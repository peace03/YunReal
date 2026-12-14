// glTF loader UV tangents / KHR_texture_transform and the asset importer's processing options:
// leaf-card thinning, solid simplification, excluded materials, foliage wind COLOR_0, leaf alpha.
#include "yunreal/asset/asset_importer.hpp"
#include "yunreal/asset/image_io.hpp"
#include "yunreal/asset/mesh_loader.hpp"
#include "test_gltf_builder.hpp"
#include "test_temp.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <string>

namespace {

namespace fs = std::filesystem;
using Catch::Matchers::WithinAbs;
using yr::test::GltfPrim;

std::string read_all(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// One quad in the XY plane facing +Z with the given UV per corner (0,0) (1,0) (1,1) (0,1).
GltfPrim quad(const std::array<std::array<float, 2>, 4>& uv, int material = -1) {
    GltfPrim g;
    g.material = material;
    g.pos = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}};
    g.nrm.assign(4, {0, 0, 1});
    g.uv.assign(uv.begin(), uv.end());
    g.idx = {0, 1, 2, 0, 2, 3};
    return g;
}

const yr::asset::Vertex& vertex_at(const yr::asset::MeshAsset& m, float x, float y) {
    const auto it = std::ranges::find_if(m.vertices, [&](const yr::asset::Vertex& v) {
        return std::abs(v.position[0] - x) < 1e-4f && std::abs(v.position[1] - y) < 1e-4f;
    });
    REQUIRE(it != m.vertices.end());
    return *it;
}

/// Leaf material 0 (MASK) + bark material 1: `cards` leaf cards and a bark grid.
void write_tree(const fs::path& gltf, int cards, int grid = 4, const std::string& leaf_mode = "\"MASK\"") {
    yr::test::write_gltf(gltf, {yr::test::card_prim(cards, 0.1f, 0), yr::test::grid_prim(grid, 1)},
                         R"([{"name":"leaf","alphaMode":)" + leaf_mode + R"(,"doubleSided":true},{"name":"bark"}])");
}

yr::asset::AssetImportOptions options(const fs::path& dir, const char* name = "tree") {
    yr::asset::AssetImportOptions o;
    o.source_gltf_path = (dir / "tree.gltf").string();
    o.output_dir = (dir / "out").string();
    o.prefab_name = name;
    return o;
}

/// Triangles per material name in the processed .glb.
std::map<std::string, size_t> triangles_by_material(const yr::asset::SceneAsset& s) {
    std::map<std::string, size_t> out;
    for (const auto& m : s.meshes) {
        for (const auto& sub : m.submeshes) {
            out[sub.material_index >= 0 ? s.materials[static_cast<size_t>(sub.material_index)].name : ""] +=
                sub.index_count / 3;
        }
    }
    return out;
}

} // namespace

TEST_CASE("glTF without TANGENT gets UV tangents in the glTF convention", "[asset][loader][tangent]") {
    const fs::path dir = yr::test::unique_temp_dir("yr_uv_tangent");
    // u runs along +Y, v along +X: the old normal-only fallback said T = -X.
    yr::test::write_gltf(dir / "rot.gltf", {quad({{{0, 0}, {0, 1}, {1, 1}, {1, 0}}})});
    // Standard layout (image up = +Y) and its mirror in U.
    yr::test::write_gltf(dir / "std.gltf", {quad({{{0, 1}, {1, 1}, {1, 0}, {0, 0}}})});
    yr::test::write_gltf(dir / "mirror.gltf", {quad({{{1, 1}, {0, 1}, {0, 0}, {1, 0}}})});

    const auto check = [&](const char* file, std::array<float, 3> t, float w) {
        auto s = yr::asset::load_gltf_scene((dir / file).string());
        REQUIRE(s.has_value());
        CHECK(s->uv_tangent_primitives == 1);
        for (const auto& v : s->meshes[0].vertices) {
            CHECK_THAT(v.tangent[0], WithinAbs(t[0], 1e-4));
            CHECK_THAT(v.tangent[1], WithinAbs(t[1], 1e-4));
            CHECK_THAT(v.tangent[2], WithinAbs(t[2], 1e-4));
            CHECK(v.tangent[3] == w);
        }
    };
    INFO("B = cross(N, T) * w must point up the image (normal-map green +Y)");
    check("rot.gltf", {0, 1, 0}, 1.0f);  // B = cross(Z, Y) = -X = up the image (v decreases along -X)
    check("std.gltf", {1, 0, 0}, 1.0f);  // B = +Y
    check("mirror.gltf", {-1, 0, 0}, -1.0f);
}

TEST_CASE("KHR_texture_transform is baked into TEXCOORD_0", "[asset][loader][texture_transform]") {
    const fs::path dir = yr::test::unique_temp_dir("yr_tex_transform");
    const std::string images = R"("images":[{"uri":"a.png"}],"textures":[{"source":0}],"extensionsUsed":["KHR_texture_transform"])";
    yr::test::write_gltf(dir / "scale.gltf", {quad({{{0, 0}, {1, 0}, {1, 1}, {0.5f, 0.5f}}}, 0)},
                         R"([{"name":"m","pbrMetallicRoughness":{"baseColorTexture":{"index":0,"extensions":)"
                         R"({"KHR_texture_transform":{"offset":[0.5,0.25],"scale":[2,3]}}}}}])",
                         images);
    auto s = yr::asset::load_gltf_scene((dir / "scale.gltf").string());
    REQUIRE(s.has_value());
    CHECK(s->texture_transform_primitives == 1);
    const auto& v = vertex_at(s->meshes[0], 0.0f, 1.0f); // authored (0.5, 0.5)
    CHECK_THAT(v.uv0[0], WithinAbs(1.5, 1e-5));
    CHECK_THAT(v.uv0[1], WithinAbs(1.75, 1e-5));

    // Rotation pi/2: u' = v, v' = -u. A normal texture without the transform is reported.
    yr::test::write_gltf(dir / "rot.gltf", {quad({{{0, 0}, {1, 0}, {1, 1}, {0.25f, 0.5f}}}, 0)},
                         R"([{"name":"m","pbrMetallicRoughness":{"baseColorTexture":{"index":0,"extensions":)"
                         R"({"KHR_texture_transform":{"rotation":1.5707963}}}},"normalTexture":{"index":0}}])",
                         images);
    s = yr::asset::load_gltf_scene((dir / "rot.gltf").string());
    REQUIRE(s.has_value());
    const auto& r = vertex_at(s->meshes[0], 0.0f, 1.0f);
    CHECK_THAT(r.uv0[0], WithinAbs(0.5, 1e-5));
    CHECK_THAT(r.uv0[1], WithinAbs(-0.25, 1e-5));
    REQUIRE(s->warnings.size() == 1);
    CHECK(s->warnings[0].find("different KHR_texture_transform") != std::string::npos);
}

TEST_CASE("Leaf-card thinning keeps an exact seeded subset and grows the kept cards",
          "[asset][importer][process][cards]") {
    const fs::path dir = yr::test::unique_temp_dir("yr_card_thin");
    write_tree(dir / "tree.gltf", 200);

    auto o = options(dir);
    o.process.card_keep_ratio = 0.25f;
    auto rep = yr::asset::import_gltf_asset(o);
    REQUIRE(rep.has_value());
    CHECK(rep->cards_before == 200);
    CHECK(rep->cards_after == 50);
    CHECK_THAT(rep->card_grow, WithinAbs(2.0, 1e-5)); // sqrt(200 / 50)
    CHECK(rep->processed_mesh_path == "tree.processed.glb");
    CHECK(read_all(dir / "out" / "tree.yun.prefab.json").find("\"mesh\": \"tree.processed.glb\"") != std::string::npos);

    auto out = yr::asset::load_gltf_scene((dir / "out" / "tree.processed.glb").string());
    REQUIRE(out.has_value());
    auto tris = triangles_by_material(*out);
    CHECK(tris["leaf"] == 100);
    CHECK(tris["bark"] == 32); // solid parts untouched
    CHECK(out->materials[0].alpha_cutoff == 0.5f);
    // Every kept card is twice as wide (0.1 -> 0.2 m) about its own centre.
    float lo = 1e9f, hi = -1e9f;
    const auto& m = out->meshes[0];
    const auto& leaf = m.submeshes[0].material_index == 0 ? m.submeshes[0] : m.submeshes[1];
    for (uint32_t i = 0; i < 3; ++i) {
        const float x = m.vertices[m.indices[leaf.first_index + i]].position[0];
        lo = std::min(lo, x);
        hi = std::max(hi, x);
    }
    CHECK_THAT(hi - lo, WithinAbs(0.2, 1e-4));

    // Deterministic: the same seed writes the same bytes, another seed another subset.
    const std::string first = read_all(dir / "out" / "tree.processed.glb");
    REQUIRE(yr::asset::import_gltf_asset(o).has_value());
    CHECK(read_all(dir / "out" / "tree.processed.glb") == first);
    o.process.card_seed = 2;
    REQUIRE(yr::asset::import_gltf_asset(o).has_value());
    CHECK(read_all(dir / "out" / "tree.processed.glb") != first);

    // A target count is exact.
    o.process.card_keep_ratio = 1.0f;
    o.process.card_target_count = 37;
    rep = yr::asset::import_gltf_asset(o);
    REQUIRE(rep.has_value());
    CHECK(rep->cards_after == 37);
    out = yr::asset::load_gltf_scene((dir / "out" / "tree.processed.glb").string());
    REQUIRE(out.has_value());
    CHECK(triangles_by_material(*out)["leaf"] == 74);

    o.process.card_target_count = 0;
    o.process.card_keep_ratio = 0.0f;
    CHECK_FALSE(yr::asset::import_gltf_asset(o).has_value());
}

TEST_CASE("Importer simplifies solid parts and drops excluded materials", "[asset][importer][process]") {
    const fs::path dir = yr::test::unique_temp_dir("yr_import_simplify");
    write_tree(dir / "tree.gltf", 20, 40); // 3200-triangle flat bark grid
    auto o = options(dir);
    o.process.simplify_ratio = 0.25f;
    auto rep = yr::asset::import_gltf_asset(o);
    REQUIRE(rep.has_value());
    auto out = yr::asset::load_gltf_scene((dir / "out" / "tree.processed.glb").string());
    REQUIRE(out.has_value());
    auto tris = triangles_by_material(*out);
    CHECK(tris["bark"] > 0);
    CHECK(tris["bark"] <= 800);
    CHECK(tris["leaf"] == 40); // cards are never simplified

    o.process.simplify_ratio = 1.0f;
    o.process.exclude_materials = {"bark"};
    REQUIRE(yr::asset::import_gltf_asset(o).has_value());
    out = yr::asset::load_gltf_scene((dir / "out" / "tree.processed.glb").string());
    REQUIRE(out.has_value());
    tris = triangles_by_material(*out);
    CHECK(tris.count("bark") == 0);
    CHECK(tris["leaf"] == 40);
}

TEST_CASE("Scan vertex colors become foliage wind weights or go away", "[asset][importer][process][wind]") {
    const fs::path dir = yr::test::unique_temp_dir("yr_import_wind");
    write_tree(dir / "tree.gltf", 64);
    auto o = options(dir);

    o.process.vertex_colors = yr::asset::VertexColorMode::WindTree;
    REQUIRE(yr::asset::import_gltf_asset(o).has_value());
    auto out = yr::asset::load_gltf_scene((dir / "out" / "tree.processed.glb").string());
    REQUIRE(out.has_value());
    const auto& m = out->meshes[0];
    REQUIRE(m.colors.size() == m.vertices.size());
    const auto ch = [](uint32_t c, int k) { return (c >> (8 * k)) & 0xFFu; };
    std::set<uint32_t> card_phases;
    for (const auto& sub : m.submeshes) {
        const bool leaf = out->materials[static_cast<size_t>(sub.material_index)].name == "leaf";
        for (uint32_t i = 0; i < sub.index_count; i += 3) {
            const uint32_t c0 = m.colors[m.indices[sub.first_index + i]];
            CHECK(ch(c0, 1) == (leaf ? 179u : 0u)); // G: leaf flutter only on cards
            CHECK(ch(c0, 3) == (leaf ? 77u : 255u)); // A: thin cards, thick wood
            if (leaf) {
                for (uint32_t k = 1; k < 3; ++k) { // one phase per card
                    CHECK(ch(m.colors[m.indices[sub.first_index + i + k]], 2) == ch(c0, 2));
                }
                card_phases.insert(ch(c0, 2));
            }
        }
    }
    CHECK(card_phases.size() > 32); // the AO grey (77) is gone, phases vary per card

    o.process.vertex_colors = yr::asset::VertexColorMode::Drop;
    REQUIRE(yr::asset::import_gltf_asset(o).has_value());
    out = yr::asset::load_gltf_scene((dir / "out" / "tree.processed.glb").string());
    REQUIRE(out.has_value());
    CHECK(out->meshes[0].colors.empty());
    CHECK(yr::asset::parse_vertex_color_mode("wind_plant").value() == yr::asset::VertexColorMode::WindPlant);
    CHECK_FALSE(yr::asset::parse_vertex_color_mode("ao").has_value());
}

TEST_CASE("Separate alpha maps become an RGBA MASK texture with the cutoff folded to 0.5",
          "[asset][importer][process][alpha]") {
    const fs::path dir = yr::test::unique_temp_dir("yr_import_alpha");
    // Diffuse without alpha + a separate opacity map: ramp 0, 32, 64, ..., 224 per column.
    yr::asset::ImageRgba8 diff{.width = 8, .height = 2, .pixels = {}};
    yr::asset::ImageRgba8 alpha{.width = 8, .height = 2, .pixels = {}};
    for (int i = 0; i < 16; ++i) {
        diff.pixels.insert(diff.pixels.end(), {40, 120, 30, 255});
        const auto a = static_cast<uint8_t>((i % 8) * 32);
        alpha.pixels.insert(alpha.pixels.end(), {a, a, a, 255});
    }
    fs::create_directories(dir / "textures");
    REQUIRE(yr::asset::write_png_rgba8((dir / "textures" / "leaf_diff_1k.png").string(), diff).has_value());
    REQUIRE(yr::asset::write_png_rgba8((dir / "textures" / "leaf_alpha_1k.png").string(), alpha).has_value());
    yr::test::write_gltf(dir / "tree.gltf", {yr::test::card_prim(4, 0.1f, 0)},
                         R"([{"name":"leaf","alphaMode":"BLEND","pbrMetallicRoughness":{"baseColorTexture":{"index":0}}}])",
                         R"("images":[{"uri":"textures/leaf_diff_1k.png"}],"textures":[{"source":0}])");

    const auto candidates = yr::asset::alpha_map_candidates("textures/fir_tree_01_twig_diff_2k.jpg");
    CHECK(std::ranges::find(candidates, "textures/fir_tree_01_twig_alpha_2k.png") != candidates.end());

    auto o = options(dir);
    o.process.auto_alpha_maps = true;
    o.process.alpha_cutoff = 0.25f;
    auto rep = yr::asset::import_gltf_asset(o);
    REQUIRE(rep.has_value());
    CHECK(rep->alpha_maps_merged == 1);
    CHECK(rep->materials_made_mask == 1);
    auto out = yr::asset::load_gltf_scene((dir / "out" / "tree.processed.glb").string());
    REQUIRE(out.has_value());
    const auto& mat = out->materials[0];
    CHECK_FALSE(mat.transparent);
    CHECK(mat.alpha_cutoff == 0.5f); // what the mip coverage and foliage alpha-to-coverage assume
    CHECK(mat.base_color_texture == "tree_leaf_basecolor.png");
    auto rgba = yr::asset::load_image_rgba8((dir / "out" / "tree_leaf_basecolor.png").string());
    REQUIRE(rgba.has_value());
    for (int x = 0; x < 8; ++x) {
        const uint8_t src = static_cast<uint8_t>(x * 32);
        const uint8_t a = rgba->pixels[static_cast<size_t>(x) * 4 + 3];
        CHECK(rgba->pixels[static_cast<size_t>(x) * 4 + 1] == 120); // colour kept
        CHECK((src >= 64) == (a >= 128)); // passes 0.25 in the source <=> passes 0.5 now
    }

    // Without a map: BLEND -> MASK keeps the texture when the cutoff is 0.5.
    fs::remove(dir / "textures" / "leaf_alpha_1k.png");
    o.process = {};
    o.process.alpha_to_mask = true;
    rep = yr::asset::import_gltf_asset(o);
    REQUIRE(rep.has_value());
    out = yr::asset::load_gltf_scene((dir / "out" / "tree.processed.glb").string());
    REQUIRE(out.has_value());
    CHECK(out->materials[0].alpha_cutoff == 0.5f);
    CHECK(out->materials[0].base_color_texture == "../textures/leaf_diff_1k.png");
}

TEST_CASE("include_nodes keeps one variant of a multi-tree glTF", "[asset][importer][process]") {
    const fs::path dir = yr::test::unique_temp_dir("yr_import_nodes");
    yr::test::write_gltf(dir / "tree.gltf", {yr::test::card_prim(10, 0.1f, 0)}, R"([{"name":"leaf"}])", {},
                         {"tree_a", "tree_b", "tree_c"});
    auto o = options(dir);
    o.process.include_nodes = {"tree_b"};
    auto rep = yr::asset::import_gltf_asset(o);
    REQUIRE(rep.has_value());
    CHECK(rep->processed_triangle_count == 20);
    // Only the node at x = 10 is left, moved so its base (mean XZ of the lowest cards) is the origin.
    CHECK(rep->raw_bounds_max[0] - rep->raw_bounds_min[0] < 5.0f);
    CHECK_THAT(rep->raw_bounds_min[1], WithinAbs(0.0, 1e-5));
    CHECK(rep->pivot_offset == std::array<float, 3>{0.0f, 0.0f, 0.0f});
    auto out = yr::asset::load_gltf_scene((dir / "out" / "tree.processed.glb").string());
    REQUIRE(out.has_value());
    REQUIRE(out->instances.size() == 1);
    CHECK(out->instances[0].node_name == "tree_b");
    o.align_bottom_pivot = false; // original coordinates
    REQUIRE(yr::asset::import_gltf_asset(o).has_value());
    out = yr::asset::load_gltf_scene((dir / "out" / "tree.processed.glb").string());
    REQUIRE(out.has_value());
    CHECK(out->instances[0].world[12] == 10.0f);
    o.process.include_nodes = {"tree_x"};
    CHECK_FALSE(yr::asset::import_gltf_asset(o).has_value());
}

TEST_CASE("Importer without processing options keeps referencing the source", "[asset][importer][process]") {
    const fs::path dir = yr::test::unique_temp_dir("yr_import_noprocess");
    write_tree(dir / "tree.gltf", 8);
    auto rep = yr::asset::import_gltf_asset(options(dir));
    REQUIRE(rep.has_value());
    CHECK(rep->processed_mesh_path.empty());
    CHECK_FALSE(fs::exists(dir / "out" / "tree.processed.glb"));
    CHECK(read_all(dir / "out" / "tree.yun.prefab.json").find("\"mesh\": \"../tree.gltf\"") != std::string::npos);
}

TEST_CASE("Importer sets material alpha modes and bakes a material UV transform", "[asset][importer][process][uv]") {
    const fs::path dir = yr::test::unique_temp_dir("yr_import_alpha_uv");
    // Leaf quad (material 0) and bark quad (material 1) on the same corners: the loader may weld them.
    yr::test::write_gltf(dir / "tree.gltf",
                         {quad({{{0, 1}, {1, 1}, {1, 0}, {0, 0}}}, 0), quad({{{0, 1}, {1, 1}, {1, 0}, {0, 0}}}, 1)},
                         R"([{"name":"leaf"},{"name":"bark","alphaMode":"MASK","alphaCutoff":0.3}])");
    auto o = options(dir);
    o.align_bottom_pivot = false;
    o.process.material_alpha_modes = {{"leaf", "MASK"}, {"bark", "OPAQUE"}, {"petal", "BLEND"}};
    // Leaf: the right half of an atlas, turned by pi/2 (u' = 0.5 v + 0.5, v' = -u).
    o.process.material_uv_transforms = {{"leaf", {.offset = {0.5f, 0.0f}, .scale = {1.0f, 0.5f}, .rotation = 1.5707963f}}};
    auto r = yr::asset::import_gltf_asset(o);
    REQUIRE(r.has_value());
    CHECK(std::ranges::any_of(r->warnings, [](const std::string& w) { return w.find("petal") != std::string::npos; }));
    auto s = yr::asset::load_gltf_scene((dir / "out" / "tree.processed.glb").string());
    REQUIRE(s.has_value());
    REQUIRE(s->materials.size() == 2);
    const auto& leaf = s->materials[0].name == "leaf" ? s->materials[0] : s->materials[1];
    const auto& bark = s->materials[0].name == "leaf" ? s->materials[1] : s->materials[0];
    CHECK(leaf.alpha_cutoff == 0.5f);
    CHECK(bark.alpha_cutoff == 0.0f);
    // Leaf vertex at the quad's (0, 1) corner: authored uv (0, 0) -> (0.5, 0); (1, 0) corner: uv (1, 1)
    // -> (0.5 * 1 + 0.5, -1) = (1.0, -1.0). Bark UVs stay.
    std::vector<const yr::asset::Vertex*> leaf_v, bark_v;
    for (const auto& m : s->meshes) {
        for (const auto& sub : m.submeshes) {
            auto& out = s->materials[static_cast<size_t>(sub.material_index)].name == "leaf" ? leaf_v : bark_v;
            for (yr::u32 i = sub.first_index; i < sub.first_index + sub.index_count; ++i) out.push_back(&m.vertices[m.indices[i]]);
        }
    }
    REQUIRE(!leaf_v.empty());
    REQUIRE(!bark_v.empty());
    const auto find = [](const std::vector<const yr::asset::Vertex*>& vs, float x, float y) {
        const auto it = std::ranges::find_if(vs, [&](const yr::asset::Vertex* v) {
            return std::abs(v->position[0] - x) < 1e-4f && std::abs(v->position[1] - y) < 1e-4f;
        });
        REQUIRE(it != vs.end());
        return *it;
    };
    CHECK_THAT(find(leaf_v, 0, 1)->uv0[0], WithinAbs(0.5, 1e-4));
    CHECK_THAT(find(leaf_v, 0, 1)->uv0[1], WithinAbs(0.0, 1e-4));
    CHECK_THAT(find(leaf_v, 1, 0)->uv0[0], WithinAbs(1.0, 1e-4));
    CHECK_THAT(find(leaf_v, 1, 0)->uv0[1], WithinAbs(-1.0, 1e-4));
    CHECK_THAT(find(bark_v, 1, 0)->uv0[0], WithinAbs(1.0, 1e-4));
    CHECK_THAT(find(bark_v, 1, 0)->uv0[1], WithinAbs(1.0, 1e-4));
    // Tangent follows the new U: u' grows with v, i.e. down the quad (-Y); T was +X before.
    const auto& t = find(leaf_v, 0, 1)->tangent;
    CHECK_THAT(t[0], WithinAbs(0.0, 1e-3));
    CHECK_THAT(t[1], WithinAbs(-1.0, 1e-3));
    // A bad transform is refused.
    o.process.material_uv_transforms = {{"leaf", {.scale = {0.0f, 1.0f}}}};
    CHECK_FALSE(yr::asset::import_gltf_asset(o).has_value());
}
