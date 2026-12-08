// A --scene path without a directory part ("level.yun.scene.json") must resolve the scene's assets
// next to the scene file, exactly like a path with directories.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

namespace fs = std::filesystem;

/// A one-triangle binary glTF, so the real mesh is trivially distinct from the placeholder sphere.
void write_triangle_glb(const fs::path& path) {
    std::string json =
        R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],)"
        R"("meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],"buffers":[{"byteLength":36}],)"
        R"("bufferViews":[{"buffer":0,"byteLength":36}],"accessors":[{"bufferView":0,)"
        R"("componentType":5126,"count":3,"type":"VEC3","min":[-1,-1,0],"max":[1,1,0]}]})";
    json.resize((json.size() + 3u) & ~std::size_t{3}, ' ');
    const std::array<float, 9> positions{-1.0f, -1.0f, 0.0f, 1.0f, -1.0f, 0.0f, 0.0f, 1.0f, 0.0f};

    std::ofstream out(path, std::ios::binary);
    const auto put = [&](std::uint32_t v) { out.write(reinterpret_cast<const char*>(&v), sizeof(v)); };
    const auto json_size = static_cast<std::uint32_t>(json.size());
    constexpr auto bin_size = static_cast<std::uint32_t>(sizeof(positions));
    put(0x46546C67u); // "glTF"
    put(2u);
    put(12u + 8u + json_size + 8u + bin_size);
    put(json_size);
    put(0x4E4F534Au); // "JSON"
    out.write(json.data(), static_cast<std::streamsize>(json.size()));
    put(bin_size);
    put(0x004E4942u); // "BIN"
    out.write(reinterpret_cast<const char*>(positions.data()), sizeof(positions));
}

/// Runs the test inside a fresh directory and restores the working directory afterwards.
struct ScopedWorkingDir {
    fs::path previous = fs::current_path();
    fs::path dir = fs::temp_directory_path() /
                   ("yr_scene_path_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    ScopedWorkingDir() {
        fs::create_directories(dir);
        fs::current_path(dir);
    }
    ~ScopedWorkingDir() {
        std::error_code ec;
        fs::current_path(previous, ec);
        fs::remove_all(dir, ec);
    }
    ScopedWorkingDir(const ScopedWorkingDir&) = delete;
    ScopedWorkingDir& operator=(const ScopedWorkingDir&) = delete;
};

} // namespace

TEST_CASE("load_gltf_scene accepts a file name without a directory", "[runtime][scene_path]") {
    const ScopedWorkingDir cwd;
    write_triangle_glb("tri.glb");

    const auto loaded = yr::asset::load_gltf_scene("tri.glb");
    INFO((loaded ? std::string{} : loaded.error().message));
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->meshes.size() == 1);
    CHECK(loaded->meshes.front().indices.size() == 3);
}

TEST_CASE("A scene given by file name alone loads its GLB instead of the placeholder", "[runtime][scene_path]") {
    const ScopedWorkingDir cwd;
    write_triangle_glb("tri.glb");
    std::ofstream("level.yun.scene.json", std::ios::binary) << R"({ "version": "1.0", "entities": [
  { "id": "Cam", "components": { "Transform": { "position": [0, 0, 4] },
      "Camera": { "fov_deg": 60.0, "primary": true } } },
  { "id": "Tri", "components": { "Transform": {}, "MeshRenderer": { "mesh": "tri.glb" } } } ] })";

    yr::runtime::EngineRuntime rt;
    if (!rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true, .enable_physics = false,
                        .enable_audio = false, .enable_animation = false, .enable_scripts = false,
                        .enable_rt_gi = false, .enable_particles = false, .width = 128, .height = 128})) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    REQUIRE(rt.load_scene_file("level.yun.scene.json").has_value());

    const auto model = rt.load_scene_model("tri.glb");
    REQUIRE(model.meshes.size() == 1);
    CHECK(model.meshes.front().indices.size() == 3);

    const auto frame = rt.render_frame();
    REQUIRE(frame.has_value());
    CHECK(frame->validation_errors == 0);
    const auto report = rt.profile_frame(1);
    REQUIRE(report.has_value());
    yr::u64 gbuffer_triangles = 0;
    for (const auto& pass : report->passes) {
        if (pass.pass_name.find("gbuffer") != std::string::npos) gbuffer_triangles += pass.triangles;
    }
    CHECK(gbuffer_triangles == 1);
    rt.shutdown();
}
