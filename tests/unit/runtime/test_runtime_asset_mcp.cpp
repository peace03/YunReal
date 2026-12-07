// Live runtime: scene.save keeps authored relative paths, render.profile_frame samples several
// frames from a chosen camera, background file checks do not block, and an unattended MCP-only
// asset -> material -> capture loop changes the rendered pixels.
#include <catch2/catch_test_macros.hpp>

#include "runtime_internal.hpp"
#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/asset/image_io.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <glaze/glaze.hpp>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;

struct Project {
    fs::path root, scene_dir, scene;
    Project() {
        root = fs::temp_directory_path() /
               ("yr_assetmcp_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        scene_dir = root / "scenes";
        scene = scene_dir / "main.yun.scene.json";
        fs::create_directories(scene_dir);
    }
    ~Project() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};

/// One JSON-RPC tools/call, exactly as an MCP client sends it.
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

std::string base64(const std::string& bytes) {
    constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        yr::u32 n = static_cast<yr::u8>(bytes[i]) << 16;
        if (i + 1 < bytes.size()) n |= static_cast<yr::u8>(bytes[i + 1]) << 8;
        if (i + 2 < bytes.size()) n |= static_cast<yr::u8>(bytes[i + 2]);
        out += kAlphabet[(n >> 18) & 63];
        out += kAlphabet[(n >> 12) & 63];
        out += i + 1 < bytes.size() ? kAlphabet[(n >> 6) & 63] : '=';
        out += i + 2 < bytes.size() ? kAlphabet[n & 63] : '=';
    }
    return out;
}

/// A solid 4x4 PNG as base64: the texture an agent would send inline.
std::string solid_png_base64(const fs::path& scratch, std::array<yr::u8, 4> rgba) {
    yr::asset::ImageRgba8 img{.width = 4, .height = 4, .pixels = {}};
    for (int i = 0; i < 16; ++i) img.pixels.insert(img.pixels.end(), rgba.begin(), rgba.end());
    const fs::path file = scratch / "inline.png";
    REQUIRE(yr::asset::write_png_rgba8(file.string(), img).has_value());
    std::ifstream in(file, std::ios::binary);
    const std::string bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    in.close();
    fs::remove(file);
    return base64(bytes);
}

/// A 2 m quad facing +Z as .gltf + .bin.
void write_quad_gltf(const fs::path& dir) {
    fs::create_directories(dir);
    const float positions[] = {-1, -1, 0, 1, -1, 0, 1, 1, 0, -1, 1, 0};
    const float normals[] = {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1};
    const float uvs[] = {0, 1, 1, 1, 1, 0, 0, 0};
    const yr::u16 indices[] = {0, 1, 2, 0, 2, 3};
    std::ofstream bin(dir / "quad.bin", std::ios::binary);
    bin.write(reinterpret_cast<const char*>(positions), sizeof(positions));
    bin.write(reinterpret_cast<const char*>(normals), sizeof(normals));
    bin.write(reinterpret_cast<const char*>(uvs), sizeof(uvs));
    bin.write(reinterpret_cast<const char*>(indices), sizeof(indices));
    std::ofstream(dir / "quad.gltf") << R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],
"nodes":[{"mesh":0}],"meshes":[{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3}]}],
"buffers":[{"uri":"quad.bin","byteLength":140}],
"bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":48},
{"buffer":0,"byteOffset":96,"byteLength":32},{"buffer":0,"byteOffset":128,"byteLength":12}],
"accessors":[{"bufferView":0,"componentType":5126,"count":4,"type":"VEC3","min":[-1,-1,0],"max":[1,1,0]},
{"bufferView":1,"componentType":5126,"count":4,"type":"VEC3"},
{"bufferView":2,"componentType":5126,"count":4,"type":"VEC2"},
{"bufferView":3,"componentType":5123,"count":6,"type":"SCALAR"}]})";
}

constexpr yr::u32 kSize = 128;

struct Capture {
    yr::asset::ImageRgba8 albedo, lit;
};

Capture capture(yr::runtime::EngineRuntime& rt, const fs::path& out) {
    REQUIRE(ok(rpc(rt, "render.capture_aov",
                   R"({"width":128,"height":128,"aovs":["albedo","lit"],"output_dir":)" +
                       quoted(out.generic_string()) + "}")));
    auto albedo = yr::asset::load_image_rgba8((out / "albedo.png").string());
    auto lit = yr::asset::load_image_rgba8((out / "lit.png").string());
    REQUIRE(albedo.has_value());
    REQUIRE(lit.has_value());
    return {std::move(*albedo), std::move(*lit)};
}

/// Percentage of pixels whose RGB differs by more than 24 levels in total.
double changed_percent(const yr::asset::ImageRgba8& a, const yr::asset::ImageRgba8& b) {
    REQUIRE(a.pixels.size() == b.pixels.size());
    std::size_t changed = 0;
    for (std::size_t i = 0; i < a.pixels.size(); i += 4) {
        int delta = 0;
        for (std::size_t c = 0; c < 3; ++c) delta += std::abs(int(a.pixels[i + c]) - int(b.pixels[i + c]));
        changed += delta > 24 ? 1u : 0u;
    }
    return 100.0 * double(changed) / double(a.pixels.size() / 4);
}

std::array<int, 3> center(const yr::asset::ImageRgba8& img) {
    const std::size_t i = (kSize / 2 * kSize + kSize / 2) * 4;
    return {img.pixels[i], img.pixels[i + 1], img.pixels[i + 2]};
}

} // namespace

TEST_CASE("scene.save keeps authored relative script and asset paths", "[runtime][scene_save][paths]") {
    Project p;
    fs::create_directories(p.root / "scripts");
    std::ofstream(p.root / "scripts" / "spin.ts") << "export function onUpdate(ctx: any, dt: number): void {}\n";
    std::ofstream(p.scene_dir / "local.ts") << "export function onUpdate(ctx: any, dt: number): void {}\n";
    std::ofstream(p.scene) << R"({ "version": "1.0", "entities": [
  { "id": "A", "components": { "Transform": {},
      "ScriptComponent": { "module_path": "scripts/spin.ts", "props_json": "{\"rpm\":3}", "enabled": true },
      "MeshRenderer": { "mesh": "../assets/missing.gltf", "material": "../materials/m.yun.mat.json" } } },
  { "id": "B", "components": { "Transform": {},
      "ScriptComponent": { "module_path": "local.ts", "enabled": true } } },
  { "id": "C", "components": { "Transform": {},
      "ScriptComponent": { "module_path": "local.ts", "enabled": false } } } ] })";

    yr::runtime::EngineRuntime rt;
    REQUIRE(rt.initialize({.headless = true, .enable_rhi = false, .enable_audio = false,
                           .enable_hot_reload = false, .writable_roots = {p.root}})
                .has_value());
    REQUIRE(rt.load_scene_file(p.scene).has_value());

    const auto saved_text = [&](const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        return std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    };
    const auto check_relative = [&](const std::string& text) {
        CHECK(text.find(R"("scripts/spin.ts")") != std::string::npos);
        CHECK(text.find(R"("local.ts")") != std::string::npos);
        CHECK(text.find(R"("../assets/missing.gltf")") != std::string::npos);
        CHECK(text.find(R"("../materials/m.yun.mat.json")") != std::string::npos);
        CHECK(text.find(p.root.filename().string()) == std::string::npos); // no absolute path
    };

    // Patch, save under the project's out/ folder, then reload and save again.
    REQUIRE(ok(rpc(rt, "scene.patch", R"({"patch":[{"op":"add","path":"/entities/0/components/Transform/position","value":[1,2,3]}]})")));
    REQUIRE(ok(rpc(rt, "scene.save", R"({"scene_path":"out/copy.yun.scene.json"})")));
    check_relative(saved_text(p.root / "out" / "copy.yun.scene.json"));
    REQUIRE(ok(rpc(rt, "scene.save",
                   R"({"scene_path":)" + quoted((p.scene_dir / "next.yun.scene.json").generic_string()) + "}")));
    check_relative(saved_text(p.scene_dir / "next.yun.scene.json"));
    REQUIRE(rt.load_scene_file(p.scene_dir / "next.yun.scene.json").has_value());
    REQUIRE(ok(rpc(rt, "scene.save", R"({"scene_path":"out/again.yun.scene.json"})")));
    check_relative(saved_text(p.root / "out" / "again.yun.scene.json"));
    CHECK(rt.step_simulation(2).has_value()); // the scripts are still attached and run
}

TEST_CASE("render.profile_frame samples frames from a chosen camera without side effects",
          "[runtime][profile][gpu]") {
    Project p;
    std::ofstream(p.scene) << R"({ "version": "1.0", "entities": [
  { "id": "CamA", "components": { "Transform": { "position": [0, 0, 4] }, "Camera": { "primary": true } } },
  { "id": "CamB", "components": { "Transform": { "position": [3, 1, 6] }, "Camera": { "primary": false } } },
  { "id": "Box", "components": { "Transform": {}, "MeshRenderer": { "mesh": "procedural://cube" } } } ] })";
    yr::runtime::EngineRuntime rt;
    if (!rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true, .enable_physics = false,
                        .enable_audio = false, .enable_animation = false, .enable_scripts = false,
                        .enable_particles = false, .width = 64, .height = 64})) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    REQUIRE(rt.load_scene_file(p.scene).has_value());
    REQUIRE(rt.render_frame().has_value());
    const auto live = rt.camera_view();

    const auto multi = rt.profile_frame(20, "CamB");
    REQUIRE(multi.has_value());
    CHECK(multi->frames_sampled == 20u);
    CHECK(multi->p50_ms > 0.0);
    CHECK(multi->p50_ms <= multi->p95_ms);
    CHECK(multi->p95_ms <= multi->max_ms);
    CHECK(multi->hitch_count <= 20u);
    CHECK(multi->validation_errors == 0u);
    CHECK(rt.camera_view().position == live.position);
    REQUIRE(rt.render_frame().has_value());
    CHECK(rt.camera_view().position == live.position);

    const auto single = rt.profile_frame(1);
    REQUIRE(single.has_value());
    CHECK(single->frames_sampled == 1u);
    CHECK(single->max_ms == single->p50_ms);

    const auto missing = rt.profile_frame(5, "NoSuchCamera");
    REQUIRE_FALSE(missing.has_value());
    CHECK(missing.error().code == yr::ErrorCode::NotFound);
    const auto not_camera = rt.profile_frame(1, "Box");
    REQUIRE_FALSE(not_camera.has_value());
    CHECK(not_camera.error().code == yr::ErrorCode::NotFound);

    const auto response = rpc(rt, "render.profile_frame", R"({"frames":8,"camera_entity":"CamB"})");
    REQUIRE(ok(response));
    CHECK(response.find("p95_ms") != std::string::npos);
}

TEST_CASE("Background file checks return at once and apply the new stamp later", "[runtime][file_watch]") {
    using namespace yr::runtime;
    Project p;
    std::ofstream(p.scene_dir / "a.bin") << "1";
    FileStampCache cache;
    const std::string first = detail::file_stamp(cache, p.scene_dir, {"a.bin"}, true);
    std::ofstream(p.scene_dir / "a.bin") << "123456";
    CHECK(detail::file_stamp(cache, p.scene_dir, {"a.bin"}, true) == first); // inside the interval
    std::this_thread::sleep_for(FileStampCache::kFileStampInterval + std::chrono::milliseconds(50));
    CHECK(detail::file_stamp(cache, p.scene_dir, {"a.bin"}, true) == first); // only starts the check
    std::string now = first;
    for (int i = 0; i < 400 && now == first; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        now = detail::file_stamp(cache, p.scene_dir, {"a.bin"}, true);
    }
    CHECK(now != first);
}

TEST_CASE("MCP only: import assets, author a material, apply it and see the pixels change",
          "[runtime][mcp][material][asset_import][gpu][e2e]") {
    Project p;
    std::ofstream(p.scene) << R"({ "version": "1.0", "entities": [
  { "id": "Cam", "components": { "Transform": { "position": [0, 0, 2.4] },
      "Camera": { "fov_deg": 50.0, "primary": true },
      "PostProcessVolume": { "taa_enabled": false, "auto_exposure_enabled": false } } },
  { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-20, 20, 0] },
      "DirectionalLight": { "intensity_lux": 2000.0 } } },
  { "id": "Hero", "components": { "Transform": {}, "MeshRenderer": { "mesh": "procedural://cube" } } } ] })";
    write_quad_gltf(p.root / "incoming"); // the downloaded model an agent was given

    yr::runtime::EngineRuntime rt;
    if (!rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true, .enable_physics = false,
                        .enable_audio = false, .enable_animation = false, .enable_scripts = false,
                        .enable_particles = false, .width = kSize, .height = kSize,
                        .writable_roots = {p.root}})) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    REQUIRE(ok(rpc(rt, "scene.load", R"({"scene_path":)" + quoted(p.scene.generic_string()) + "}")));
    const fs::path out = p.root / "out";
    const Capture before = capture(rt, out / "before");

    // 1. Textures (inline) and the model (from disk).
    const std::pair<const char*, std::array<yr::u8, 4>> textures[] = {
        {"red.png", {220, 30, 30, 255}},  {"green.png", {30, 220, 30, 255}}, {"normal.png", {150, 128, 250, 255}},
        {"mr.png", {0, 90, 40, 255}},     {"glow.png", {0, 0, 90, 255}},     {"ao.png", {255, 255, 255, 255}}};
    for (const auto& [name, rgba] : textures) {
        REQUIRE(ok(rpc(rt, "asset.import",
                       R"({"dest_dir":"../assets/textures","file_name":")" + std::string(name) +
                           R"(","data_base64":")" + solid_png_base64(p.root, rgba) + R"("})")));
    }
    const auto model = rpc(rt, "asset.import", R"({"source_path":"../incoming/quad.gltf","dest_dir":"../assets/models"})");
    INFO(model);
    REQUIRE(ok(model));
    CHECK(fs::exists(p.root / "assets" / "models" / "quad.bin"));
    CHECK(fs::exists(p.root / "assets" / "models" / "quad.yun.prefab.json"));

    // 2. All five main PBR slots, then bind to the live entity.
    const auto written = rpc(rt, "material.write", R"({"material_path":"../materials/hero.yun.mat.json",
        "textures":{"albedo":"../assets/textures/red.png","normal":"../assets/textures/normal.png",
          "metallic_roughness":"../assets/textures/mr.png","emissive":"../assets/textures/glow.png",
          "occlusion":"../assets/textures/ao.png"},
        "base_color_factor":[1,1,1,1],"metallic_factor":1,"roughness_factor":1})");
    INFO(written);
    REQUIRE(ok(written));
    REQUIRE(ok(rpc(rt, "asset.apply", R"({"entity_id":"Hero","material":"../materials/hero.yun.mat.json"})")));
    const Capture red = capture(rt, out / "red");

    // 3. Updating the file hot-swaps every entity that uses it.
    const auto updated = rpc(rt, "material.write", R"({"material_path":"../materials/hero.yun.mat.json",
        "textures":{"albedo":"../assets/textures/green.png"}})");
    REQUIRE(ok(updated));
    CHECK(updated.find("Hero") != std::string::npos);
    const Capture green = capture(rt, out / "green");

    // 4. Swap the mesh for the imported model.
    REQUIRE(ok(rpc(rt, "asset.apply", R"({"entity_id":"Hero","mesh":"../assets/models/quad.gltf"})")));
    const Capture quad = capture(rt, out / "quad");

    const double albedo_red = changed_percent(before.albedo, red.albedo);
    const double lit_red = changed_percent(before.lit, red.lit);
    const double albedo_green = changed_percent(red.albedo, green.albedo);
    const double lit_green = changed_percent(red.lit, green.lit);
    const double albedo_quad = changed_percent(green.albedo, quad.albedo);
    const auto c0 = center(before.albedo), c1 = center(red.albedo), c2 = center(green.albedo);
    WARN("changed pixels %: before->red albedo " << albedo_red << " lit " << lit_red << "; red->green albedo "
         << albedo_green << " lit " << lit_green << "; cube->quad albedo " << albedo_quad << "; center albedo "
         << c0[0] << "," << c0[1] << "," << c0[2] << " -> " << c1[0] << "," << c1[1] << "," << c1[2] << " -> "
         << c2[0] << "," << c2[1] << "," << c2[2]);
    CHECK(albedo_red > 10.0);
    CHECK(lit_red > 10.0);
    CHECK(c1[0] > c1[1] + 100);
    CHECK(albedo_green > 10.0);
    CHECK(lit_green > 10.0);
    CHECK(c2[1] > c2[0] + 100);
    CHECK(albedo_quad > 1.0);

    // The saved scene keeps the relative references the tools wrote.
    REQUIRE(ok(rpc(rt, "scene.save", R"({"scene_path":"out/result.yun.scene.json"})")));
    std::ifstream in(out / "result.yun.scene.json");
    const std::string saved{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    CHECK(saved.find(R"("../materials/hero.yun.mat.json")") != std::string::npos);
    CHECK(saved.find(R"("../assets/models/quad.gltf")") != std::string::npos);
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
    rt.shutdown();
}
