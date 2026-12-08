// MeshRenderer distance LOD: selection with hysteresis, then the same level in the G-Buffer and CSM.
#include <catch2/catch_test_macros.hpp>

#include "runtime_lod.hpp"
#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

namespace fs = std::filesystem;

/// A 12k triangle sphere as .gltf + .bin.
void write_sphere_gltf(const fs::path& dir) {
    const auto mesh = yr::asset::create_procedural_uv_sphere(1.0f, 64u, 96u);
    std::vector<float> positions, normals, uvs;
    for (const auto& v : mesh.vertices) {
        positions.insert(positions.end(), v.position.begin(), v.position.end());
        normals.insert(normals.end(), v.normal.begin(), v.normal.end());
        uvs.insert(uvs.end(), v.uv0.begin(), v.uv0.end());
    }
    const std::size_t n = mesh.vertices.size();
    const std::size_t p = n * 12, u = n * 8, i = mesh.indices.size() * 4;
    std::ofstream bin(dir / "sphere.bin", std::ios::binary);
    bin.write(reinterpret_cast<const char*>(positions.data()), static_cast<std::streamsize>(p));
    bin.write(reinterpret_cast<const char*>(normals.data()), static_cast<std::streamsize>(p));
    bin.write(reinterpret_cast<const char*>(uvs.data()), static_cast<std::streamsize>(u));
    bin.write(reinterpret_cast<const char*>(mesh.indices.data()), static_cast<std::streamsize>(i));
    std::ofstream gltf(dir / "sphere.gltf");
    gltf << R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],)"
         << R"("meshes":[{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3}]}],)"
         << R"("buffers":[{"uri":"sphere.bin","byteLength":)" << (2 * p + u + i) << "}],"
         << R"("bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":)" << p << "},"
         << R"({"buffer":0,"byteOffset":)" << p << R"(,"byteLength":)" << p << "},"
         << R"({"buffer":0,"byteOffset":)" << 2 * p << R"(,"byteLength":)" << u << "},"
         << R"({"buffer":0,"byteOffset":)" << 2 * p + u << R"(,"byteLength":)" << i << "}],"
         << R"("accessors":[{"bufferView":0,"componentType":5126,"count":)" << n
         << R"(,"type":"VEC3","min":[-1,-1,-1],"max":[1,1,1]},)"
         << R"({"bufferView":1,"componentType":5126,"count":)" << n << R"(,"type":"VEC3"},)"
         << R"({"bufferView":2,"componentType":5126,"count":)" << n << R"(,"type":"VEC2"},)"
         << R"({"bufferView":3,"componentType":5125,"count":)" << mesh.indices.size() << R"(,"type":"SCALAR"}]})";
}

} // namespace

TEST_CASE("LOD selection has hysteresis around both boundaries", "[runtime][lod]") {
    using yr::runtime::detail::select_mesh_lod;
    CHECK(select_mesh_lod(5.0f, 10.0f, 20.0f, std::nullopt) == 0);
    CHECK(select_mesh_lod(15.0f, 10.0f, 20.0f, std::nullopt) == 1);
    CHECK(select_mesh_lod(25.0f, 10.0f, 20.0f, std::nullopt) == 2);
    // Just past a boundary keeps the previous level; clearly past it switches.
    CHECK(select_mesh_lod(10.5f, 10.0f, 20.0f, 0u) == 0);
    CHECK(select_mesh_lod(11.5f, 10.0f, 20.0f, 0u) == 1);
    CHECK(select_mesh_lod(9.5f, 10.0f, 20.0f, 1u) == 1);
    CHECK(select_mesh_lod(8.5f, 10.0f, 20.0f, 1u) == 0);
    CHECK(select_mesh_lod(21.0f, 10.0f, 20.0f, 1u) == 1);
    CHECK(select_mesh_lod(23.0f, 10.0f, 20.0f, 1u) == 2);
    CHECK(select_mesh_lod(19.0f, 10.0f, 20.0f, 2u) == 2);
    CHECK(select_mesh_lod(1.0f, 10.0f, 20.0f, 2u) == 0);
    CHECK(select_mesh_lod(100.0f, 10.0f, 20.0f, 0u) == 2);
    CHECK(select_mesh_lod(21.0f, 10.0f, 20.0f, 0u) == 1);
}

TEST_CASE("MeshRenderer LOD fields default for scenes written before them", "[runtime][lod]") {
    const auto doc = yr::ecs::parse_scene_document(
        R"({"version":"1.0","entities":[{"id":"A","components":{"MeshRenderer":{"mesh":"procedural://cube"}}}]})");
    REQUIRE(doc.has_value());
    const auto& mr = *doc->entities.front().components->mesh_renderer;
    CHECK(mr.lod_enabled);
    CHECK(mr.lod1_distance == 0.0f);
    CHECK(mr.lod2_distance == 0.0f);
}

TEST_CASE("Distance LOD reduces G-Buffer and shadow triangles alike", "[runtime][lod][gpu]") {
    const fs::path dir = fs::temp_directory_path() /
                         ("yr_lod_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(dir);
    write_sphere_gltf(dir);
    const auto scene = dir / "s.yun.scene.json";
    std::ofstream(scene, std::ios::binary) << R"({ "version": "1.0", "entities": [
  { "id": "Cam", "components": { "Transform": { "position": [0, 0, 5] },
      "Camera": { "fov_deg": 60.0, "primary": true } } },
  { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-45, 20, 0] },
      "DirectionalLight": {} } },
  { "id": "Ball", "components": { "Transform": {}, "MeshRenderer": { "mesh": "sphere.gltf",
      "lod1_distance": 10.0, "lod2_distance": 20.0 } } } ] })";

    yr::runtime::EngineRuntime rt;
    if (!rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true, .enable_physics = false,
                        .enable_audio = false, .enable_animation = false, .enable_scripts = false,
                        .enable_rt_gi = false, .enable_particles = false, .width = 128, .height = 128})) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    REQUIRE(rt.load_scene_file(scene).has_value());

    struct Sample {
        yr::u64 gbuffer = 0;
        yr::u64 shadow = 0;
        std::array<yr::u32, 3> levels{};
    };
    const auto at = [&](float z, bool enabled = true) {
        REQUIRE(rt.patch_scene_atomic(
                      R"([{"op":"replace","path":"/entities/0/components/Transform/position","value":[0,0,)" +
                      std::to_string(z) +
                      R"(]},{"op":"replace","path":"/entities/2/components/MeshRenderer/lod_enabled","value":)" +
                      (enabled ? "true" : "false") + "}]")
                    .has_value());
        const auto stats = rt.render_frame();
        REQUIRE(stats.has_value());
        const auto report = rt.profile_frame(1);
        REQUIRE(report.has_value());
        Sample s{.levels = stats->mesh_lod_instances};
        for (const auto& pass : report->passes) {
            if (pass.pass_name.find("gbuffer") != std::string::npos) s.gbuffer += pass.triangles;
            if (pass.pass_name.find("csm") != std::string::npos ||
                pass.pass_name.find("shadow") != std::string::npos) {
                s.shadow += pass.triangles;
            }
        }
        return s;
    };

    const Sample near = at(5.0f);
    const Sample mid = at(15.0f);
    const Sample far = at(40.0f);
    CHECK(near.levels == std::array<yr::u32, 3>{1, 0, 0});
    CHECK(mid.levels == std::array<yr::u32, 3>{0, 1, 0});
    CHECK(far.levels == std::array<yr::u32, 3>{0, 0, 1});
    REQUIRE(near.gbuffer > 0);
    REQUIRE(near.shadow > 0);
    CHECK(mid.gbuffer <= near.gbuffer * 55 / 100);
    CHECK(far.gbuffer <= near.gbuffer * 30 / 100);
    // Four cascades draw exactly the G-Buffer's level.
    CHECK(near.shadow == near.gbuffer * 4);
    CHECK(mid.shadow == mid.gbuffer * 4);
    CHECK(far.shadow == far.gbuffer * 4);

    const Sample off = at(40.0f, false);
    CHECK(off.levels == std::array<yr::u32, 3>{1, 0, 0});
    CHECK(off.gbuffer == near.gbuffer);
    CHECK(off.shadow == near.shadow);
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
    rt.shutdown();
    std::error_code ec;
    fs::remove_all(dir, ec);
}
