// Generated-asset (TRELLIS.2) bridge: decimation, tangent frames, BC DDS outputs, material file and
// the refusal of untrusted input.
#include <catch2/catch_test_macros.hpp>

#include "synthetic_pbr_glb.hpp"
#include "yunreal/asset/dds.hpp"
#include "yunreal/asset/generated_asset.hpp"
#include "yunreal/asset/mesh_loader.hpp"

#include <glaze/glaze.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace {

namespace fs = std::filesystem;
using yr::asset::GeneratedAssetOptions;
using yr::test::SyntheticGlb;
using yr::test::synthetic_pbr_glb;

struct Dir {
    fs::path root;
    Dir() {
        root = fs::temp_directory_path() /
               ("yr_gen_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(root);
    }
    ~Dir() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    GeneratedAssetOptions options(const std::string& glb, const std::string& out = "out") const {
        return {.source_glb = (root / glb).string(), .output_dir = (root / out).string()};
    }
};

std::string slurp(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

std::string replaced(std::string text, const std::string& what, const std::string& with) {
    const auto at = text.find(what);
    REQUIRE(at != std::string::npos);
    return text.replace(at, what.size(), with);
}

float dot3(const std::array<float, 3>& a, const std::array<float, 4>& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

} // namespace

TEST_CASE("A high-poly PBR .glb becomes a budgeted mesh, BC DDS textures and a material",
          "[asset][generated]") {
    Dir tmp;
    synthetic_pbr_glb(tmp.root, 160, 200, 256).write(tmp.root / "ball.glb");
    auto options = tmp.options("ball.glb");
    options.max_triangles = 8000;
    const auto report = yr::asset::convert_generated_asset(options);
    REQUIRE(report.has_value());

    CHECK(report->source.triangles == 2u * 200u * 159u);
    CHECK(report->output.triangles <= 8000u);
    CHECK(report->output.triangles > 4000u);
    CHECK(report->budget_met);
    CHECK_FALSE(report->generated_normals);
    CHECK(report->generated_tangents);
    CHECK(report->source.watertight);
    CHECK(report->output.watertight);

    REQUIRE(report->textures.size() == 3u);
    const std::array<std::pair<const char*, yr::asset::BcFormat>, 3> expected{
        {{"albedo", yr::asset::BcFormat::BC7Srgb},
         {"normal", yr::asset::BcFormat::BC5Unorm},
         {"metallic_roughness", yr::asset::BcFormat::BC7Unorm}}};
    for (std::size_t i = 0; i < expected.size(); ++i) {
        const auto& texture = report->textures[i];
        CHECK(texture.slot == expected[i].first);
        const auto info = yr::asset::probe_dds(tmp.root / "out" / texture.path);
        REQUIRE(info.has_value());
        CHECK(info->format == expected[i].second);
        CHECK(info->mip_levels == 9u);
        CHECK(texture.rgba8_bytes > 3u * texture.dds_payload_bytes);
    }

    const std::string material = slurp(tmp.root / "out" / "ball.yun.mat.json");
    glz::generic doc{};
    REQUIRE_FALSE(glz::read_json(doc, material));
    CHECK(doc["textures"]["albedo"]["path"].get_string() == "ball_albedo.dds");
    CHECK(doc["textures"]["albedo"]["color_space"].get_string() == "srgb");
    CHECK(doc["textures"]["normal"]["color_space"].get_string() == "linear");
    CHECK(doc["scalars"]["metallic"].get_number() == 0.25);
    CHECK(material.find(tmp.root.filename().string()) == std::string::npos); // relative paths only

    const auto loaded = yr::asset::load_gltf_scene((tmp.root / "out" / "ball.glb").string());
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->meshes.size() == 1u);
    CHECK(loaded->meshes[0].indices.size() / 3 == report->output.triangles);
    CHECK(loaded->embedded_images.empty()); // no RGBA8 copy travels with the mesh
    for (const auto& v : loaded->meshes[0].vertices) {
        REQUIRE(std::abs(dot3(v.normal, v.tangent)) < 0.1f);
    }

    const std::string prefab = slurp(tmp.root / "out" / "ball.yun.prefab.json");
    CHECK(prefab.find("\"mesh\": \"ball.glb\"") != std::string::npos);
    CHECK(prefab.find("\"material\": \"ball.yun.mat.json\"") != std::string::npos);
    glz::generic prefab_doc{};
    CHECK_FALSE(glz::read_json(prefab_doc, prefab));
    CHECK(fs::exists(tmp.root / "out" / "ball.bridge_report.json"));
}

TEST_CASE("Missing normals and tangents are generated with the glTF handedness", "[asset][generated]") {
    Dir tmp;
    auto glb = synthetic_pbr_glb(tmp.root, 32, 48, 16, false);
    glb.write(tmp.root / "bare.glb");
    auto options = tmp.options("bare.glb");
    options.generate_prefab = false;
    const auto report = yr::asset::convert_generated_asset(options);
    REQUIRE(report.has_value());
    CHECK(report->generated_normals);
    CHECK(report->output.triangles == report->source.triangles); // under budget: untouched
    CHECK(report->prefab_path.empty());

    const auto loaded = yr::asset::load_gltf_scene((tmp.root / "out" / "bare.glb").string());
    REQUIRE(loaded.has_value());
    std::size_t checked = 0;
    for (const auto& v : loaded->meshes[0].vertices) {
        const auto& p = v.position;
        REQUIRE(p[0] * v.normal[0] + p[1] * v.normal[1] + p[2] * v.normal[2] > 0.4f); // outward
        if (std::abs(p[1]) > 0.3f) continue;
        // Equator band: U runs with theta and V down the image, so B = cross(N, T) * w points up.
        const auto& n = v.normal;
        const auto& t = v.tangent;
        const float bitangent_y = (n[2] * t[0] - n[0] * t[2]) * t[3];
        REQUIRE(bitangent_y > 0.5f);
        ++checked;
    }
    CHECK(checked > 100u);
}

TEST_CASE("Companion textures replace slots", "[asset][generated]") {
    Dir tmp;
    synthetic_pbr_glb(tmp.root, 8, 12, 16).write(tmp.root / "ball.glb");
    const auto png = yr::test::checker_png(tmp.root, 32, {10, 10, 10, 255}, {250, 250, 250, 255});
    std::ofstream(tmp.root / "ao.png", std::ios::binary)
        .write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    auto options = tmp.options("ball.glb");
    options.occlusion = (tmp.root / "ao.png").string();
    options.emissive = (tmp.root / "ao.png").string();
    const auto report = yr::asset::convert_generated_asset(options);
    REQUIRE(report.has_value());
    REQUIRE(report->textures.size() == 5u);
    CHECK(report->textures[3].format == "BC7_SRGB");  // emissive
    CHECK(report->textures[4].format == "BC7_UNORM"); // occlusion
    CHECK(report->textures[4].width == 32u);
    const std::string material = slurp(tmp.root / "out" / "ball.yun.mat.json");
    glz::generic doc{};
    REQUIRE_FALSE(glz::read_json(doc, material));
    CHECK(doc["vectors"]["emissive"][0].get_number() == 1.0);
}

TEST_CASE("Untrusted generator output is refused and leaves nothing behind", "[asset][generated][security]") {
    Dir tmp;
    const SyntheticGlb good = synthetic_pbr_glb(tmp.root, 8, 12, 16);
    good.write(tmp.root / "good.glb");
    const auto refused = [&](const GeneratedAssetOptions& options, yr::ErrorCode code) {
        const auto report = yr::asset::convert_generated_asset(options);
        REQUIRE_FALSE(report.has_value());
        INFO(report.error().message);
        CHECK(report.error().code == code);
        CHECK((!fs::exists(tmp.root / "out") || fs::is_empty(tmp.root / "out")));
    };
    const auto variant = [&](const std::string& what, const std::string& with) {
        SyntheticGlb glb = good;
        glb.json = replaced(glb.json, what, with);
        glb.write(tmp.root / "bad.glb");
        return tmp.options("bad.glb");
    };
    using enum yr::ErrorCode;
    refused(variant(R"("scene":0,)", R"("scene":0,"extensionsUsed":["EXT_texture_webp"],)"), UnsupportedFeature);
    refused(variant(R"({"bufferView":4,"mimeType":"image/png"})", R"({"bufferView":4,"mimeType":"image/webp"})"),
            UnsupportedFeature);
    refused(variant(R"({"bufferView":4,"mimeType":"image/png"})", R"({"uri":"../secret.png"})"), InvalidArgument);
    refused(variant(R"({"bufferView":4,"mimeType":"image/png"})", R"({"uri":"C:/secret.png"})"), InvalidArgument);
    refused(variant(R"("buffers":[{)", R"("buffers":[{"uri":"../secret.bin",)"), InvalidArgument);
    {
        SyntheticGlb two = good;
        two.json = replaced(two.json, R"("indices":3,"material":0}]}])",
                            R"("indices":3,"material":0},{"attributes":{"POSITION":0},"indices":3,"material":1}]}])");
        two.json = replaced(two.json, R"("normalTexture":{"index":1}}])", R"("normalTexture":{"index":1}},{}])");
        two.write(tmp.root / "two.glb");
        refused(tmp.options("two.glb"), UnsupportedFeature);
    }
    // The declared index count is refused before the loader allocates for it.
    refused(variant(R"("componentType":5125,"count":)", R"("componentType":5125,"count":99999999,"x":)"),
            InvalidArgument);

    auto options = tmp.options("good.glb");
    options.max_triangles = 1;
    refused(options, InvalidArgument);
    options = tmp.options("good.glb");
    options.name = "../escape";
    refused(options, InvalidArgument);
    std::ofstream(tmp.root / "model.gltf") << "{}";
    refused(tmp.options("model.gltf"), InvalidArgument);
    std::ofstream(tmp.root / "junk.glb") << "not a glb at all, just text";
    refused(tmp.options("junk.glb"), ParseError);

    // A bad later texture removes the DDS files already written.
    std::ofstream(tmp.root / "junk.png") << "junk";
    options = tmp.options("good.glb");
    options.metallic_roughness = (tmp.root / "junk.png").string();
    refused(options, UnsupportedFeature);
}

TEST_CASE("Outputs are not replaced or redirected", "[asset][generated][security]") {
    Dir tmp;
    synthetic_pbr_glb(tmp.root, 8, 12, 16).write(tmp.root / "good.glb");
    auto options = tmp.options("good.glb");
    REQUIRE(yr::asset::convert_generated_asset(options).has_value());
    const auto again = yr::asset::convert_generated_asset(options);
    REQUIRE_FALSE(again.has_value());
    CHECK(again.error().code == yr::ErrorCode::AlreadyExists);
    options.overwrite = true;
    CHECK(yr::asset::convert_generated_asset(options).has_value());

    auto onto_source = tmp.options("good.glb", ".");
    onto_source.overwrite = true;
    const auto clobber = yr::asset::convert_generated_asset(onto_source);
    REQUIRE_FALSE(clobber.has_value());
    CHECK(clobber.error().code == yr::ErrorCode::InvalidArgument);

#ifdef _WIN32
    fs::create_directories(tmp.root / "outside");
    fs::create_directories(tmp.root / "linked");
    const std::string cmd = "cmd /c mklink /J \"" + (tmp.root / "linked" / "good.glb").string() + "\" \"" +
                            (tmp.root / "outside").string() + "\" >nul";
    REQUIRE(std::system(cmd.c_str()) == 0);
    auto linked = tmp.options("good.glb", "linked");
    linked.overwrite = true;
    CHECK_FALSE(yr::asset::convert_generated_asset(linked).has_value());
    CHECK(fs::is_empty(tmp.root / "outside"));
#endif
}
