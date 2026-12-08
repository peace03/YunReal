// Live runtime: mesh.generate builds a prop over MCP, asset.apply puts it on an entity, and the
// G-buffer shows its normals and its tangent frame (tilted normal maps lean the right way) with
// no Vulkan validation errors.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/asset/image_io.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <glaze/glaze.hpp>

#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

namespace fs = std::filesystem;

constexpr yr::u32 kSize = 128;

struct Project {
    fs::path root, scene_dir, scene;
    Project() {
        root = fs::temp_directory_path() /
               ("yr_meshrecipe_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        scene_dir = root / "scenes";
        scene = scene_dir / "main.yun.scene.json";
        fs::create_directories(scene_dir);
    }
    ~Project() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};

std::string rpc(yr::runtime::EngineRuntime& rt, std::string_view tool, std::string_view args) {
    return yr::ai_bridge::handle_json_rpc_message(
        rt.mcp_registry(), R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":")" +
                               std::string(tool) + R"(","arguments":)" + std::string(args) + "}}");
}

bool ok(const std::string& response) { return response.find(R"("isError":false)") != std::string::npos; }

std::string quoted(const std::string& value) {
    std::string out;
    REQUIRE_FALSE(glz::write_json(value, out));
    return out;
}

/// A solid 4x4 PNG written into the project (the normal map an agent would author).
void solid_png(const fs::path& file, std::array<yr::u8, 4> rgba) {
    yr::asset::ImageRgba8 img{.width = 4, .height = 4, .pixels = {}};
    for (int i = 0; i < 16; ++i) img.pixels.insert(img.pixels.end(), rgba.begin(), rgba.end());
    fs::create_directories(file.parent_path());
    REQUIRE(yr::asset::write_png_rgba8(file.string(), img).has_value());
}

/// World normal at the image center, decoded from the normal AOV (n * 0.5 + 0.5).
std::array<double, 3> center_normal(yr::runtime::EngineRuntime& rt, const fs::path& out) {
    REQUIRE(ok(rpc(rt, "render.capture_aov",
                   R"({"width":128,"height":128,"aovs":["normal"],"output_dir":)" + quoted(out.generic_string()) + "}")));
    auto img = yr::asset::load_image_rgba8((out / "normal.png").string());
    REQUIRE(img.has_value());
    const std::size_t i = (kSize / 2 * kSize + kSize / 2) * 4;
    return {img->pixels[i] / 127.5 - 1.0, img->pixels[i + 1] / 127.5 - 1.0, img->pixels[i + 2] / 127.5 - 1.0};
}

} // namespace

TEST_CASE("mesh.generate prop renders with outward normals and a glTF tangent frame",
          "[runtime][mcp][mesh_recipe][gpu][e2e]") {
    Project p;
    std::ofstream(p.scene) << R"({ "version": "1.0", "entities": [
  { "id": "Cam", "components": { "Transform": { "position": [0, 0.5, 3] },
      "Camera": { "fov_deg": 35.0, "primary": true },
      "PostProcessVolume": { "taa_enabled": false, "auto_exposure_enabled": false } } },
  { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-30, 20, 0] },
      "DirectionalLight": { "intensity_lux": 3000.0 } } },
  { "id": "Prop", "components": { "Transform": { "position": [-0.6, 0, 0] },
      "MeshRenderer": { "mesh": "procedural://cube" } } } ] })";

    yr::runtime::EngineRuntime rt;
    if (!rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true, .enable_physics = false,
                        .enable_audio = false, .enable_animation = false, .enable_scripts = false,
                        .enable_particles = false, .width = kSize, .height = kSize,
                        .writable_roots = {p.root}})) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    REQUIRE(ok(rpc(rt, "scene.load", R"({"scene_path":)" + quoted(p.scene.generic_string()) + "}")));

    // A 1.2 x 1.0 panel facing the camera with a knob on its top: two parts, one contact.
    const auto generated = rpc(rt, "mesh.generate", R"({"output_path":"../props/panel.glb","strict":true,"recipe":{
        "materials":{"paint":{"base_color":[0.7,0.7,0.7],"roughness":0.6}},
        "parts":[{"name":"panel","material":"paint","shape":{"op":"box","size":[1.2,1.0,0.2],"center":false}},
                 {"name":"knob","material":"paint","shape":{"op":"translate","offset":[0.6,1.0,0.1],
                   "children":[{"op":"cylinder","radius":0.05,"height":0.1,"center":false}]}}]}})");
    INFO(generated);
    REQUIRE(ok(generated));
    CHECK(generated.find(R"(\"exported\":true)") != std::string::npos);
    REQUIRE(fs::exists(p.root / "props" / "panel.glb"));
    // The panel spans x 0..1.2 and y 0..1; Prop sits at x = -0.6 so the front face is centered.
    REQUIRE(ok(rpc(rt, "asset.apply", R"({"entity_id":"Prop","mesh":"../props/panel.glb"})")));
    const auto flat = center_normal(rt, p.root / "out" / "flat");
    WARN("flat normal " << flat[0] << ", " << flat[1] << ", " << flat[2]);
    CHECK(flat[2] > 0.95);

    // Tangent-space normal maps tilted toward +X (red) and up the image (+Y, green): on a face
    // whose U runs along +X the rendered normal must lean +X, then +Y.
    const std::pair<const char*, std::array<yr::u8, 4>> maps[] = {{"tilt_x.png", {191, 128, 238, 255}},
                                                                  {"tilt_y.png", {128, 191, 238, 255}}};
    std::array<std::array<double, 3>, 2> tilted{};
    for (int i = 0; i < 2; ++i) {
        solid_png(p.root / "textures" / maps[i].first, maps[i].second);
        const std::string mat = "../materials/tilt" + std::to_string(i) + ".yun.mat.json";
        REQUIRE(ok(rpc(rt, "material.write", R"({"material_path":")" + mat +
                                                  R"(","textures":{"normal":"../textures/)" + maps[i].first +
                                                  R"("},"base_color_factor":[0.7,0.7,0.7,1]})")));
        REQUIRE(ok(rpc(rt, "asset.apply", R"({"entity_id":"Prop","material":")" + mat + R"("})")));
        tilted[i] = center_normal(rt, p.root / "out" / ("tilt" + std::to_string(i)));
    }
    WARN("tilt x " << tilted[0][0] << ", " << tilted[0][1] << ", " << tilted[0][2] << "; tilt y " << tilted[1][0]
                   << ", " << tilted[1][1] << ", " << tilted[1][2]);
    CHECK(tilted[0][0] > 0.3);
    CHECK(std::abs(tilted[0][1]) < 0.15);
    CHECK(tilted[1][1] > 0.3);
    CHECK(std::abs(tilted[1][0]) < 0.15);
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
    rt.shutdown();
}
