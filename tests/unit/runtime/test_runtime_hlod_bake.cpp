// ECR-G09 offline HLOD baker (`yunreal_cli hlod bake`): bake -> runtime load, merged geometry and
// atlas content and its own mip chain, determinism, and rejected inputs (empty cell, non-finite data, missing texture,
// procedural mesh, oversized atlas, cells_dir outside the scene) that must leave no output behind;
// mirrored / zero-scale transforms, GLB 32-bit limits, and rollback of a failed write.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "hlod_baker.hpp"
#include "yunreal/asset/image_io.hpp"
#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <chrono>
#include <initializer_list>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

struct TempDir {
    fs::path dir;
    TempDir() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = fs::temp_directory_path() / ("yr_hlod_bake_" + std::to_string(stamp));
        fs::create_directories(dir / "cells");
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

void write(const fs::path& p, const std::string& text) {
    std::ofstream(p, std::ios::binary | std::ios::trunc) << text;
}

std::string slurp(const fs::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>()};
}

/// 8x8-quad 2 m plane (y = 0) with UVs tiling twice, textured with `texture` (a solid 16x16 PNG of
/// `rgb`, written next to it unless empty).
void write_model(const fs::path& dir, const std::string& name, const std::string& texture,
                 std::array<yr::u8, 3> rgb, const std::string& material_extra = "") {
    constexpr int kN = 8;
    std::vector<float> pos, nrm, uv;
    std::vector<yr::u32> idx;
    for (int z = 0; z <= kN; ++z) {
        for (int x = 0; x <= kN; ++x) {
            pos.insert(pos.end(), {-1.0f + 2.0f * x / kN, 0.0f, -1.0f + 2.0f * z / kN});
            nrm.insert(nrm.end(), {0.0f, 1.0f, 0.0f});
            uv.insert(uv.end(), {2.0f * x / kN, 2.0f * z / kN});
        }
    }
    for (yr::u32 z = 0; z < kN; ++z) {
        for (yr::u32 x = 0; x < kN; ++x) {
            const yr::u32 a = z * (kN + 1) + x;
            idx.insert(idx.end(), {a, a + kN + 1, a + 1, a + 1, a + kN + 1, a + kN + 2});
        }
    }
    std::string bin;
    auto put = [&](const auto& v) { bin.append(reinterpret_cast<const char*>(v.data()), v.size() * sizeof(v[0])); };
    put(pos);
    put(nrm);
    put(uv);
    put(idx);
    write(dir / (name + ".bin"), bin);
    const size_t vc = pos.size() / 3;
    write(dir / (name + ".gltf"),
          R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],
          "meshes":[{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3,"material":0}]}],
          "materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0},"metallicFactor":0})" + material_extra + R"(}],
          "textures":[{"source":0}],"images":[{"uri":")" + texture + R"("}],
          "buffers":[{"uri":")" + name + ".bin\",\"byteLength\":" + std::to_string(bin.size()) + R"(}],
          "bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":)" + std::to_string(vc * 12) + R"(},
            {"buffer":0,"byteOffset":)" + std::to_string(vc * 12) + R"(,"byteLength":)" + std::to_string(vc * 12) + R"(},
            {"buffer":0,"byteOffset":)" + std::to_string(vc * 24) + R"(,"byteLength":)" + std::to_string(vc * 8) + R"(},
            {"buffer":0,"byteOffset":)" + std::to_string(vc * 32) + R"(,"byteLength":)" + std::to_string(idx.size() * 4) + R"(}],
          "accessors":[{"bufferView":0,"componentType":5126,"count":)" + std::to_string(vc) +
              R"(,"type":"VEC3","min":[-1,0,-1],"max":[1,0,1]},
            {"bufferView":1,"componentType":5126,"count":)" + std::to_string(vc) + R"(,"type":"VEC3"},
            {"bufferView":2,"componentType":5126,"count":)" + std::to_string(vc) + R"(,"type":"VEC2"},
            {"bufferView":3,"componentType":5125,"count":)" + std::to_string(idx.size()) + R"(,"type":"SCALAR"}]})");
    if (texture.empty() || texture == "missing.png") return;
    yr::asset::ImageRgba8 img{.width = 16, .height = 16};
    for (int i = 0; i < 16 * 16; ++i) img.pixels.insert(img.pixels.end(), {rgb[0], rgb[1], rgb[2], 255});
    REQUIRE(yr::asset::write_png_rgba8((dir / texture).string(), img).has_value());
}

std::string entity(const std::string& id, const std::string& mesh, const std::string& transform) {
    return R"({ "id": ")" + id + R"(", "components": { "Transform": )" + transform +
           R"(, "MeshRenderer": { "mesh": ")" + mesh + R"(" } } })";
}

/// Partition origin (100, 0, 50), 10 m cells. Cell (0, 0): red + green planes (one rotated and
/// scaled under a parent); cell (1, 0): one red plane.
fs::path write_world(const TempDir& tmp) {
    write_model(tmp.dir, "red", "red.png", {255, 0, 0});
    write_model(tmp.dir, "green", "green.png", {0, 255, 0});
    write(tmp.dir / "cells" / "cell_0_0.yun.cell.json",
          R"({ "version": "1.0", "entities": [)" + entity("A", "red.gltf", R"({ "position": [103, 0, 53] })") + "," +
              R"({ "id": "Root", "components": { "Transform": { "position": [106, 1, 56] } } },)" +
              R"({ "id": "B", "parent": "Root", "components": { "Transform": { "rotation_euler_deg": [0, 90, 0],
                   "scale": [2, 1, 2] }, "MeshRenderer": { "mesh": "green.gltf" } } }] })");
    write(tmp.dir / "cells" / "cell_1_0.yun.cell.json",
          R"({ "version": "1.0", "entities": [)" + entity("A", "red.gltf", R"({ "position": [115, 0, 55] })") + "] }");
    const auto scene = tmp.dir / "world.yun.scene.json";
    write(scene, R"({ "version": "1.0", "entities": [
        { "id": "Cam", "components": { "Transform": { "position": [110, 2, 110] }, "Camera": { "primary": true } } },
        { "id": "World", "components": { "Transform": { "position": [100, 0, 50] }, "WorldPartition": {
            "cells_dir": "cells", "cell_size_m": 10, "load_radius_m": 5, "unload_radius_m": 6,
            "hlod_radius_m": 500 } } } ] })");
    return scene;
}

yr::Result<yr::cli::HlodBakeReport> bake(const fs::path& scene, yr::u32 max_atlas = 4096) {
    return yr::cli::bake_hlod({.scene = scene, .tile_size = 256, .max_atlas_size = max_atlas});
}

} // namespace

TEST_CASE("ECR-G09 HLOD bake: merged mesh + atlas, deterministic", "[runtime][hlod]") {
    TempDir tmp;
    const auto scene = write_world(tmp);
    auto r = bake(scene);
    REQUIRE(r.has_value());
    REQUIRE(r->cells.size() == 2u);
    const auto& c0 = r->cells[0];
    CHECK(c0.cell == std::array<yr::i32, 2>{0, 0});
    CHECK(c0.hlod_mesh == "cells/hlod/hlod_0_0.glb");
    CHECK(c0.source_triangles == 256u);
    CHECK(c0.triangles < c0.source_triangles);
    CHECK(c0.textures == 2u);
    constexpr yr::u32 k = yr::cli::hlod_detail::kCellTiles;
    CHECK(c0.atlas == std::array<yr::u32, 2>{2 * k * 256, 256}); // one row of k x tile cells
    CHECK(r->cells[1].atlas == std::array<yr::u32, 2>{k * 256, 256});
    CHECK(c0.primitives == 1u);
    const auto manifest = slurp(tmp.dir / "cells" / "hlod.manifest.json");
    CHECK(manifest.find(R"("hlod_mesh": "cells/hlod/hlod_1_0.glb")") != std::string::npos);

    // Geometry: world space minus the partition origin; B is a 4 x 4 m plane at (6, 1, 6).
    auto glb = yr::asset::load_gltf_scene((tmp.dir / "cells" / "hlod" / "hlod_0_0.glb").string());
    REQUIRE(glb.has_value());
    REQUIRE(glb->meshes.size() == 1u);
    REQUIRE(glb->materials.size() == 1u);
    CHECK(glb->materials[0].base_color_texture == "hlod_0_0.mips9.png");
    CHECK(glb->materials[0].alpha_cutoff == 0.0f);
    // Per-texture roughness / metallic in a 2-texel-per-cell row; the factors stay 1.
    CHECK(glb->materials[0].metallic_roughness_texture == "hlod_0_0_mr.mips1.png");
    CHECK(glb->materials[0].roughness_factor == 1.0f);
    auto mr = yr::asset::load_image_rgba8((tmp.dir / "cells" / "hlod" / "hlod_0_0_mr.mips1.png").string());
    REQUIRE(mr.has_value());
    CHECK(mr->width == 2 * k);
    CHECK(mr->height == 1u);
    CHECK(mr->pixels[1] == 255); // roughness 1 (glTF default)
    CHECK(mr->pixels[2] == 0);   // metallic 0
    std::array<float, 3> lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
    for (const auto& v : glb->meshes[0].vertices) {
        for (int a = 0; a < 3; ++a) {
            lo[a] = std::min(lo[a], v.position[a]);
            hi[a] = std::max(hi[a], v.position[a]);
        }
    }
    CHECK(lo[0] == Catch::Approx(2.0f).margin(1e-4));
    CHECK(lo[2] == Catch::Approx(2.0f).margin(1e-4));
    CHECK(hi[0] == Catch::Approx(8.0f).margin(1e-4));
    CHECK(hi[1] == Catch::Approx(1.0f).margin(1e-4));
    CHECK(hi[2] == Catch::Approx(8.0f).margin(1e-4));

    // Atlas: its own 9-level chain (tile 256 -> 1); at every level, including the last (cell 2x2),
    // the bilinear footprint of every vertex samples only its own texture (red at y = 0, green at y = 1).
    auto packed = yr::asset::load_image_rgba8((tmp.dir / "cells" / "hlod" / "hlod_0_0.mips9.png").string());
    REQUIRE(packed.has_value());
    const auto chain = yr::asset::unpack_mip_strip(*packed, 9);
    REQUIRE(chain.size() == 9u);
    CHECK(chain[8].width == 2 * k);
    CHECK(chain[8].height == 1u);
    for (const auto& atlas : chain) {
        for (const auto& v : glb->meshes[0].vertices) {
            const bool green = v.position[1] > 0.5f;
            for (const float du : {-0.49f, 0.49f}) {
                for (const float dv : {-0.49f, 0.49f}) {
                    // U: inside the cell; V: wrapped by the repeat sampler.
                    const auto px = static_cast<yr::u32>(v.uv0[0] * static_cast<float>(atlas.width) + du);
                    const auto h = static_cast<int>(atlas.height);
                    const int y = static_cast<int>(std::floor(v.uv0[1] * static_cast<float>(h) + dv));
                    const auto py = static_cast<yr::u32>((y % h + h) % h);
                    const yr::u8* p = &atlas.pixels[(static_cast<size_t>(py) * atlas.width + px) * 4];
                    CHECK(p[0] == (green ? 0 : 255));
                    CHECK(p[1] == (green ? 255 : 0));
                }
            }
        }
    }

    // One repeat sampler: the atlas row relies on V wrapping inside the tile.
    const auto glb_text = slurp(tmp.dir / "cells" / "hlod" / "hlod_0_0.glb");
    CHECK(glb_text.find(R"("samplers":[{"wrapS":10497,"wrapT":10497}])") != std::string::npos);
    CHECK(r->warnings.empty());
    CHECK(c0.tile_size == 256u);

    // Same input -> byte-identical output.
    const auto glb_a = slurp(tmp.dir / "cells" / "hlod" / "hlod_0_0.glb");
    const auto png_a = slurp(tmp.dir / "cells" / "hlod" / "hlod_0_0.mips9.png");
    REQUIRE(bake(scene).has_value());
    CHECK(glb_a == slurp(tmp.dir / "cells" / "hlod" / "hlod_0_0.glb"));
    CHECK(png_a == slurp(tmp.dir / "cells" / "hlod" / "hlod_0_0.mips9.png"));
    CHECK(manifest == slurp(tmp.dir / "cells" / "hlod.manifest.json"));
}

TEST_CASE("ECR-G09 HLOD bake: invalid inputs fail and write nothing", "[runtime][hlod]") {
    auto expect_fail = [](const std::string& cell_entity, const std::string& needle, yr::u32 max_atlas = 4096) {
        TempDir tmp;
        const auto scene = write_world(tmp);
        write_model(tmp.dir, "nopng", "missing.png", {});
        write(tmp.dir / "cells" / "cell_2_0.yun.cell.json", R"({ "version": "1.0", "entities": [)" + cell_entity + "] }");
        auto r = bake(scene, max_atlas);
        REQUIRE_FALSE(r.has_value());
        INFO(yr::describe(r.error()));
        CHECK(yr::describe(r.error()).find(needle) != std::string::npos);
        CHECK_FALSE(fs::exists(tmp.dir / "cells" / "hlod.manifest.json"));
        CHECK_FALSE(fs::exists(tmp.dir / "cells" / "hlod"));
    };
    SECTION("empty cell") {
        expect_fail(R"({ "id": "Empty", "components": { "Transform": {} } })", "no visible mesh");
    }
    SECTION("non-finite coordinates") {
        expect_fail(entity("Huge", "red.gltf", R"({ "position": [3e38, 0, 0], "scale": [3e38, 1, 1] })"), "non-finite");
    }
    SECTION("missing texture") {
        expect_fail(entity("T", "nopng.gltf", "{}"), "texture not loadable");
    }
    SECTION("only zero-scale meshes") {
        expect_fail(entity("Z", "red.gltf", R"({ "scale": [0, 0, 0] })"), "no visible mesh");
    }
    SECTION("procedural mesh has no texture") {
        expect_fail(entity("P", "procedural://cube", "{}"), "procedural");
    }
    SECTION("atlas too large even at tile 8") {
        TempDir tmp;
        auto r = yr::cli::bake_hlod({.scene = write_world(tmp), .tile_size = 8, .max_atlas_size = 16});
        REQUIRE_FALSE(r.has_value());
        CHECK(yr::describe(r.error()).find("exceeds --max-atlas") != std::string::npos);
        CHECK_FALSE(fs::exists(tmp.dir / "cells" / "hlod"));
    }
    SECTION("no partition / bad options") {
        TempDir tmp;
        write(tmp.dir / "s.yun.scene.json", R"({ "version": "1.0", "entities": [] })");
        CHECK_FALSE(bake(tmp.dir / "s.yun.scene.json").has_value());
        CHECK_FALSE(yr::cli::bake_hlod({.scene = write_world(tmp), .ratio = 0.0f}).has_value());
        CHECK_FALSE(yr::cli::bake_hlod({.scene = write_world(tmp), .ratio = std::nanf("")}).has_value());
    }
}

TEST_CASE("ECR-G09 HLOD bake: alpha-tested triangles keep their own simplification ratio in the shared atlas", "[runtime][hlod]") {
    TempDir tmp;
    write_model(tmp.dir, "red", "red.png", {255, 0, 0});
    write_model(tmp.dir, "leaf", "leaf.png", {0, 255, 0}, R"(,"alphaMode":"MASK","alphaCutoff":0.5)");
    write(tmp.dir / "cells" / "cell_0_0.yun.cell.json",
          R"({ "version": "1.0", "entities": [)" + entity("A", "red.gltf", R"({ "position": [103, 0, 53] })") + "," +
              entity("L", "leaf.gltf", R"({ "position": [106, 1, 56] })") + "] }");
    const auto scene = tmp.dir / "world.yun.scene.json";
    write(scene, R"({ "version": "1.0", "entities": [
        { "id": "World", "components": { "Transform": { "position": [100, 0, 50] }, "WorldPartition": {
            "cells_dir": "cells", "cell_size_m": 10, "load_radius_m": 5, "unload_radius_m": 6 } } } ] })");
    auto count_leaf = [&] {
        auto glb = yr::asset::load_gltf_scene((tmp.dir / "cells" / "hlod" / "hlod_0_0.glb").string());
        REQUIRE(glb.has_value());
        const auto& m = glb->meshes[0];
        yr::u32 leaf = 0;
        for (size_t i = 0; i < m.indices.size(); i += 3) leaf += m.vertices[m.indices[i]].position[1] > 0.5f ? 1u : 0u;
        return leaf;
    };
    // Default: the masked plane keeps all 128 triangles, the opaque one is still simplified.
    auto r = yr::cli::bake_hlod({.scene = scene});
    REQUIRE(r.has_value());
    CHECK(r->cells[0].source_triangles == 256u);
    CHECK(count_leaf() == 128u);
    CHECK(r->cells[0].triangles - 128u < 128u / 2);
    // Opaque and masked triangles share one primitive and one atlas, alpha-tested at the leaf's cutoff.
    CHECK(r->cells[0].primitives == 1u);
    {
        auto glb = yr::asset::load_gltf_scene((tmp.dir / "cells" / "hlod" / "hlod_0_0.glb").string());
        REQUIRE(glb.has_value());
        REQUIRE(glb->materials.size() == 1u);
        CHECK(glb->materials[0].base_color_texture == "hlod_0_0.mips7.png");  // default tile 64
        CHECK(glb->materials[0].alpha_cutoff == Catch::Approx(0.5f));
    }
    // --masked-ratio simplifies the alpha triangles too.
    r = yr::cli::bake_hlod({.scene = scene, .masked_ratio = 0.25f});
    REQUIRE(r.has_value());
    CHECK(count_leaf() < 128u);
    CHECK_FALSE(yr::cli::bake_hlod({.scene = scene, .masked_ratio = 0.0f}).has_value());
    CHECK_FALSE(yr::cli::bake_hlod({.scene = scene, .masked_ratio = 1.5f}).has_value());
}

TEST_CASE("ECR-G09 HLOD bake: atlas tiles carry the source's own mips, wrapped, with the atlas cutoff",
          "[runtime][hlod]") {
    // 16 x 16 source: left half opaque blue, right half alpha 0.6 red. Cutoff 0.4 -> 0.5 in the tile.
    yr::asset::ImageRgba8 src{.width = 16, .height = 16};
    for (yr::u32 y = 0; y < 16; ++y) {
        for (yr::u32 x = 0; x < 16; ++x) {
            src.pixels.insert(src.pixels.end(), x < 8 ? std::initializer_list<yr::u8>{0, 0, 255, 255}
                                                      : std::initializer_list<yr::u8>{255, 0, 0, 153});
        }
    }
    const auto ref = yr::asset::generate_mip_chain(src, true);
    std::vector<yr::asset::ImageRgba8> levels;
    constexpr yr::u32 k = yr::cli::hlod_detail::kCellTiles;
    for (yr::u32 l = 0; l < 4; ++l) { // tile 8 -> 1, two cells in a row (cell = k x tile wide)
        levels.push_back({.width = (2 * k * 8) >> l, .height = 8u >> l});
        levels.back().pixels.assign(levels.back().width * levels.back().height * 4, 0);
    }
    yr::cli::hlod_detail::write_tile(levels, 1, 8, src, {1, 1, 1, 1}, 0.4f, 0.5f);
    for (yr::u32 l = 0; l < 4; ++l) {
        const yr::u32 s = 8u >> l;
        const auto& r = ref[l + 1]; // 16 -> tile 8: one level coarser than the source
        REQUIRE(r.width == s);
        const auto& lv = levels[l];
        for (yr::u32 y = 0; y < s; ++y) {
            for (yr::u32 x = 0; x < k * s; ++x) {
                // Cell texel (x, y) shows tile texel (x mod s, y): the tile repeated k times.
                const yr::u32 tx = x % s, ty = y;
                const yr::u8* want = &r.pixels[(ty * s + tx) * 4];
                const yr::u8* got = &lv.pixels[(y * lv.width + k * s + x) * 4];
                CHECK(got[0] == want[0]);
                CHECK(got[2] == want[2]);
                const float a = want[3] / 255.0f;
                CHECK((got[3] >= 128) == (a >= 0.4f)); // same alpha test at the remapped cutoff
            }
        }
        // Cell (0, 0) is untouched.
        CHECK(lv.pixels[3] == 0);
    }
    // A tile whose cutoff is the atlas's keeps its alpha bytes (same bilinear alpha test).
    yr::cli::hlod_detail::write_tile(levels, 0, 8, src, {1, 1, 1, 1}, 0.4f, 0.4f);
    CHECK(levels[0].pixels[(4 * levels[0].width + 8) * 4 + 3] == 255);
    CHECK(levels[0].pixels[(4 * levels[0].width + 12) * 4 + 3] == 153);
}

TEST_CASE("ECR-G09 HLOD bake: a row too wide for --max-atlas shrinks that cell's tile with a warning",
          "[runtime][hlod]") {
    TempDir tmp;
    const auto scene = write_world(tmp);
    // Cell (0, 0): 2 textures x 3 x 256 = 1536 > 1024 -> tile 128; cell (1, 0): 768 fits at 256.
    auto r = yr::cli::bake_hlod({.scene = scene, .tile_size = 256, .max_atlas_size = 1024});
    REQUIRE(r.has_value());
    constexpr yr::u32 k = yr::cli::hlod_detail::kCellTiles;
    CHECK(r->cells[0].tile_size == 128u);
    CHECK(r->cells[0].atlas == std::array<yr::u32, 2>{2 * k * 128, 128});
    CHECK(r->cells[1].tile_size == 256u);
    REQUIRE(r->warnings.size() == 1u);
    CHECK(r->warnings[0].find("tile 256 -> 128") != std::string::npos);
    CHECK(fs::exists(tmp.dir / "cells" / "hlod" / "hlod_0_0.mips8.png"));
    // The default options bake it as is.
    auto d = yr::cli::bake_hlod({.scene = scene});
    REQUIRE(d.has_value());
    CHECK(d->cells[0].tile_size == 64u);
    CHECK(d->warnings.empty());
}

TEST_CASE("ECR-G09 HLOD bake: an unloadable metallic-roughness texture is a warning, read once",
          "[runtime][hlod]") {
    TempDir tmp;
    const auto scene = write_world(tmp);
    // red.gltf now also names a metallic-roughness texture that does not exist.
    std::string gltf = slurp(tmp.dir / "red.gltf");
    const auto at = [&](const std::string& a, const std::string& b) {
        const auto pos = gltf.find(a);
        REQUIRE(pos != std::string::npos);
        gltf.replace(pos, a.size(), b);
    };
    at(R"("metallicFactor":0})", R"("metallicFactor":0,"metallicRoughnessTexture":{"index":1}})");
    at(R"("textures":[{"source":0}])", R"("textures":[{"source":0},{"source":1}])");
    at(R"("images":[{"uri":"red.png"}])", R"("images":[{"uri":"red.png"},{"uri":"no_mr.png"}])");
    write(tmp.dir / "red.gltf", gltf);
    auto r = yr::cli::bake_hlod({.scene = scene});
    REQUIRE(r.has_value());
    REQUIRE(r->warnings.size() == 1u); // red.gltf is in both cells: one warning
    CHECK(r->warnings[0].find("metallic-roughness texture ignored") != std::string::npos);
}

TEST_CASE("ECR-G09 HLOD bake: runtime streams the baked proxies", "[runtime][hlod][gpu]") {
    TempDir tmp;
    const auto scene = write_world(tmp);
    auto r = bake(scene);
    REQUIRE(r.has_value());
    yr::runtime::EngineRuntime rt;
    if (!rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true, .enable_physics = false,
                        .enable_audio = false, .enable_animation = false, .enable_scripts = false,
                        .enable_rt_gi = false, .enable_particles = false, .width = 64, .height = 64,
                        .synchronous_streaming = true})) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    REQUIRE(rt.load_scene_file(scene).has_value());
    yr::runtime::RuntimeFrameStats st{};
    for (int i = 0; i < 3; ++i) {
        auto f = rt.render_frame();
        REQUIRE(f.has_value());
        st = *f;
    }
    // Camera 50 m beyond the cells (looking -Z at them): no detail cell loads, both baked proxies show.
    CHECK(rt.streaming_stats().cells_active == 0u);
    CHECK(rt.streaming_stats().hlod_visible == 2u);
    CHECK(st.scene_draws > 0u);
    auto proxy = rt.world().raw().lookup("hlod__c0_0__");
    REQUIRE(proxy.is_valid());
    CHECK(proxy.get<yr::ecs::MeshRenderer>().mesh == "cells/hlod/hlod_0_0.glb");
    // The runtime resolves the manifest key to the baked GLB (not its fallback sphere).
    const auto model = rt.load_scene_model("cells/hlod/hlod_0_0.glb");
    REQUIRE(model.meshes.size() == 1u);
    CHECK(model.meshes[0].indices.size() == r->cells[0].triangles * 3u);
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("ECR-G09 HLOD bake: cells_dir outside the scene directory is rejected", "[runtime][hlod]") {
    TempDir tmp;
    write_world(tmp);
    fs::create_directories(tmp.dir / "sub");
    for (const std::string cells : {std::string("../cells"), (tmp.dir / "cells").generic_string()}) {
        const auto scene = tmp.dir / "sub" / "world.yun.scene.json";
        write(scene, R"({ "version": "1.0", "entities": [ { "id": "World", "components": { "Transform": {},
            "WorldPartition": { "cells_dir": ")" + cells + R"(", "cell_size_m": 10 } } } ] })");
        auto r = bake(scene);
        REQUIRE_FALSE(r.has_value());
        CHECK(yr::describe(r.error()).find("outside the scene directory") != std::string::npos);
        CHECK_FALSE(fs::exists(tmp.dir / "cells" / "hlod"));
        CHECK_FALSE(fs::exists(tmp.dir / "cells" / "hlod.manifest.json"));
    }
}

TEST_CASE("ECR-G09 HLOD bake: mirrored transforms keep front faces, zero scale is skipped", "[runtime][hlod]") {
    TempDir tmp;
    const auto scene = write_world(tmp);
    write(tmp.dir / "cells" / "cell_2_0.yun.cell.json",
          R"({ "version": "1.0", "entities": [)" +
              entity("M", "red.gltf", R"({ "position": [125, 0, 55], "scale": [-1, 1, 1] })") + "," +
              entity("Z", "red.gltf", R"({ "position": [125, 0, 55], "scale": [0, 0, 0] })") + "] }");
    auto r = bake(scene);
    REQUIRE(r.has_value());
    REQUIRE(r->cells.size() == 3u);
    CHECK(r->cells[2].source_triangles == 128u); // the zero-scale copy adds nothing
    for (const char* name : {"hlod_0_0.glb", "hlod_2_0.glb"}) {
        auto glb = yr::asset::load_gltf_scene((tmp.dir / "cells" / "hlod" / name).string());
        REQUIRE(glb.has_value());
        const auto& m = glb->meshes[0];
        for (size_t i = 0; i < m.indices.size(); i += 3) {
            const auto& a = m.vertices[m.indices[i]].position;
            const auto& b = m.vertices[m.indices[i + 1]].position;
            const auto& c = m.vertices[m.indices[i + 2]].position;
            // Geometric normal y of (b - a) x (c - a): every plane faces +Y.
            const float ny = (b[2] - a[2]) * (c[0] - a[0]) - (b[0] - a[0]) * (c[2] - a[2]);
            CHECK(ny > 0.0f);
        }
    }
}

TEST_CASE("ECR-G09 HLOD bake: GLB 32-bit limits", "[runtime][hlod]") {
    using yr::cli::hlod_detail::fits_glb;
    STATIC_REQUIRE(fits_glb(100'000'000, 3, 4096));        // 3.2 GB binary chunk
    STATIC_REQUIRE_FALSE(fits_glb(135'000'000, 3, 4096));  // 4.32 GB > u32 length
    STATIC_REQUIRE_FALSE(fits_glb(0xFFFFFFFFull, 3, 0));   // vertex index not representable
    STATIC_REQUIRE_FALSE(fits_glb(3, 0xFFFFFFFFull, 0));   // index count not representable
    STATIC_REQUIRE_FALSE(fits_glb(3, 3, 0xFFFFFFFFull));   // JSON chunk length
}

TEST_CASE("ECR-G09 HLOD bake: a failed write leaves the previous outputs untouched", "[runtime][hlod]") {
    TempDir tmp;
    const auto scene = write_world(tmp);
    const auto manifest = tmp.dir / "cells" / "hlod.manifest.json";
    auto block_manifest = [&] { // a non-empty directory where the manifest goes: the final rename fails
        std::error_code ec;
        fs::remove(manifest, ec);
        fs::create_directories(manifest / "keep");
    };
    SECTION("first bake") {
        block_manifest();
        REQUIRE_FALSE(bake(scene).has_value());
        CHECK_FALSE(fs::exists(tmp.dir / "cells" / "hlod"));
    }
    SECTION("re-bake") {
        REQUIRE(bake(scene).has_value());
        const auto glb = slurp(tmp.dir / "cells" / "hlod" / "hlod_0_0.glb");
        write(tmp.dir / "cells" / "hlod" / "stale.txt", "previous bake");
        block_manifest();
        REQUIRE_FALSE(bake(scene).has_value());
        CHECK(glb == slurp(tmp.dir / "cells" / "hlod" / "hlod_0_0.glb"));
        CHECK(fs::exists(tmp.dir / "cells" / "hlod" / "stale.txt")); // the old directory came back whole
    }
    CHECK_FALSE(fs::exists(tmp.dir / "cells" / "hlod.tmp"));
    CHECK_FALSE(fs::exists(tmp.dir / "cells" / "hlod.old"));
}
