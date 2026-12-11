#include "yunreal/asset/asset_importer.hpp"
#include "test_temp.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <glaze/glaze.hpp>

#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace {

namespace fs = std::filesystem;

// Triangle spanning x[-10,10], y[-20,80] (height 100), z[-5,5], plus a degenerate third vertex inside.
void write_test_model(const fs::path& dir, const fs::path& gltf) {
    const std::array<float, 9> pos{-10.0f, -20.0f, -5.0f, 10.0f, 80.0f, 5.0f, 0.0f, 0.0f, 0.0f};
    const std::array<unsigned short, 4> idx{0, 1, 2, 0};
    {
        std::ofstream bin(dir / "tri.bin", std::ios::binary);
        bin.write(reinterpret_cast<const char*>(pos.data()), sizeof(pos));
        bin.write(reinterpret_cast<const char*>(idx.data()), sizeof(idx));
    }
    std::ofstream out(gltf);
    out << R"({
  "asset": { "version": "2.0" },
  "buffers": [ { "byteLength": 44, "uri": "tri.bin" } ],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0, "byteLength": 36 },
    { "buffer": 0, "byteOffset": 36, "byteLength": 6 }
  ],
  "accessors": [
    { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
      "min": [-10.0, -20.0, -5.0], "max": [10.0, 80.0, 5.0] },
    { "bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR" }
  ],
  "meshes": [ { "primitives": [ { "attributes": { "POSITION": 0 }, "indices": 1 } ] } ]
})";
}

} // namespace

TEST_CASE("import_gltf_asset normalizes scale, pivot and collider", "[asset][importer]") {
    const fs::path dir = yr::test::unique_temp_path("yr_importer_test");
    fs::remove_all(dir);
    fs::create_directories(dir);
    write_test_model(dir, dir / "tower.gltf");

    yr::asset::AssetImportOptions opts;
    opts.source_gltf_path = (dir / "tower.gltf").string();
    opts.output_dir = (dir / "out").string();
    opts.target_height_meters = 2.0f;
    opts.align_bottom_pivot = true;

    auto res = yr::asset::import_gltf_asset(opts);
    REQUIRE(res.has_value());
    CHECK(res->computed_scale == 0.02f);
    CHECK(res->raw_bounds_min[1] == -20.0f);
    CHECK(res->raw_bounds_max[1] == 80.0f);
    CHECK_THAT(res->collider_half_extents[0], Catch::Matchers::WithinRel(0.2f, 1e-5f));
    CHECK(res->collider_half_extents[1] == 1.0f);
    CHECK_THAT(res->collider_half_extents[2], Catch::Matchers::WithinRel(0.1f, 1e-5f));
    CHECK(res->pivot_offset[0] == 0.0f);
    CHECK(res->pivot_offset[1] == 20.0f * 0.02f);
    CHECK(res->pivot_offset[2] == 0.0f);

    const fs::path prefab = dir / "out" / "tower.yun.prefab.json";
    REQUIRE(fs::exists(prefab));
    REQUIRE(fs::exists(dir / "out" / "import_report.json"));
    std::string text;
    {
        std::ifstream in(prefab, std::ios::binary);
        text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    REQUIRE(text.size() > 3);
    CHECK(text.substr(0, 3) != "\xEF\xBB\xBF");
    CHECK(text.front() == '{');
    CHECK(text.find("\"version\": \"1.0\"") != std::string::npos);
    CHECK(text.find("\"Collider\"") != std::string::npos);
    CHECK(text.find("\"children\"") != std::string::npos);
    // Collider box bottom (center_y - half_y) sits on the floor (mesh min_y = 0).
    CHECK_THAT(res->collider_center_offset[1] - res->collider_half_extents[1],
               Catch::Matchers::WithinAbs(0.0f, 1e-5f));
    CHECK_THAT(res->collider_center_offset[1], Catch::Matchers::WithinRel(1.0f, 1e-5f));
    CHECK(text.find("\"MeshRenderer\"") != std::string::npos);

    fs::remove_all(dir);
}

TEST_CASE("import_gltf_asset returns NotFound for missing file", "[asset][importer]") {
    yr::asset::AssetImportOptions opts;
    opts.source_gltf_path = "non_existent_importer_input.gltf";
    opts.output_dir = (yr::test::unique_temp_path("yr_importer_missing")).string();
    auto res = yr::asset::import_gltf_asset(opts);
    REQUIRE_FALSE(res.has_value());
    CHECK(res.error().code == yr::ErrorCode::NotFound);
}

TEST_CASE("import_gltf_asset rejects unsafe prefab names", "[asset][importer]") {
    const fs::path dir = yr::test::unique_temp_path("yr_importer_name_test");
    fs::remove_all(dir);
    fs::create_directories(dir);
    write_test_model(dir, dir / "tower.gltf");

    for (const char* bad : {"../escape", "a/b", "a\b", "C:evil", ".hidden", ".."}) {
        yr::asset::AssetImportOptions opts;
        opts.source_gltf_path = (dir / "tower.gltf").string();
        opts.output_dir = (dir / "out").string();
        opts.prefab_name = bad;
        auto res = yr::asset::import_gltf_asset(opts);
        INFO(bad);
        REQUIRE_FALSE(res.has_value());
        CHECK(res.error().code == yr::ErrorCode::InvalidArgument);
    }
    CHECK_FALSE(fs::exists(dir / "escape.yun.prefab.json"));
    fs::remove_all(dir);
}

TEST_CASE("import report JSON carries the warning strings", "[asset][importer]") {
    const fs::path dir = yr::test::unique_temp_path("yr_importer_warning_test");
    fs::remove_all(dir);
    fs::create_directories(dir);
    write_test_model(dir, dir / "tower.gltf"); // 100 m tall: warns when no target height is given

    yr::asset::AssetImportOptions opts;
    opts.source_gltf_path = (dir / "tower.gltf").generic_string();
    opts.output_dir = (dir / "out").generic_string();
    auto res = yr::asset::import_gltf_asset(opts);
    REQUIRE(res.has_value());
    REQUIRE(res->warnings.size() == 1);

    std::string text;
    {
        std::ifstream in(dir / "out" / "import_report.json", std::ios::binary);
        text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    yr::asset::AssetImportReport parsed;
    const auto err = glz::read_json(parsed, text);
    INFO(text);
    REQUIRE_FALSE(err);
    CHECK(parsed.warnings == res->warnings);
    CHECK(parsed.collider_center_offset == res->collider_center_offset);

    fs::remove_all(dir);
}
