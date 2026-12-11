// ECR-U08 async preload (monotonic progress, missing-asset fallback, no uploads after it) and the
// ECR-U01 camera view the HUD projects world prompts / the compass with.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/components.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <thread>

namespace {

struct TempDirGuard {
    std::filesystem::path dir;
    explicit TempDirGuard(std::string_view tag) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = std::filesystem::temp_directory_path() /
              ("yr_runtime_preload_" + std::string(tag) + "_" + std::to_string(stamp));
        std::filesystem::create_directories(dir);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

/// Four distinct models (two of them unresolvable, falling back to a sphere) plus a duplicate
/// that must not count twice.
std::filesystem::path write_scene(const std::filesystem::path& dir) {
    const auto scene = dir / "preload.yun.scene.json";
    std::ofstream out(scene, std::ios::binary | std::ios::trunc);
    REQUIRE(out.is_open());
    out << R"({
  "version": "1.0",
  "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 2, 8] },
        "Camera": { "fov_deg": 60.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-50, 20, 0] },
        "DirectionalLight": { "intensity_lux": 60000.0, "cast_shadows": false } } },
    { "id": "A", "components": { "Transform": {}, "MeshRenderer": { "mesh": "procedural://cube", "visible": true } } },
    { "id": "B", "components": { "Transform": { "position": [2, 0, 0] },
        "MeshRenderer": { "mesh": "procedural://uv_sphere", "visible": true } } },
    { "id": "C", "components": { "Transform": { "position": [-2, 0, 0] },
        "MeshRenderer": { "mesh": "procedural://plane", "visible": true } } },
    { "id": "D", "components": { "Transform": { "position": [0, 0, -2] },
        "MeshRenderer": { "mesh": "models/missing.glb", "visible": true } } },
    { "id": "E", "components": { "Transform": { "position": [0, 2, 0] },
        "MeshRenderer": { "mesh": "procedural://cube", "visible": true } } }
  ]
})";
    return scene;
}

yr::runtime::RuntimeConfig make_config() {
    return {.headless = true,
            .enable_validation = true,
            .enable_rhi = true,
            .enable_physics = false,
            .enable_audio = false,
            .enable_animation = false,
            .enable_scripts = false,
            .enable_particles = false,
            .enable_hot_reload = false,
            .width = 96,
            .height = 64};
}

} // namespace

TEST_CASE("Runtime: preload progress rises to total, falls back on a missing model and leaves nothing to upload",
          "[runtime][preload][ecr-u08][gpu]") {
    TempDirGuard tmp("progress");
    const auto scene = write_scene(tmp.dir);
    yr::runtime::EngineRuntime rt;
    if (!rt.initialize(make_config())) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    REQUIRE(rt.load_scene_file(scene).has_value());

    rt.begin_preload();
    yr::runtime::PreloadProgress p = rt.poll_preload();
    REQUIRE(p.total == 4u); // the duplicate cube counts once
    yr::u32 last = p.done;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (!p.finished && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        p = rt.poll_preload();
        CHECK(p.done >= last); // monotonic
        CHECK(p.done <= p.total);
        CHECK(p.total == 4u);
        last = p.done;
    }
    REQUIRE(p.finished);
    CHECK(p.done == 4u);

    auto stats = rt.render_frame();
    REQUIRE(stats.has_value());
    CHECK(stats->model_uploads == 0u); // everything (including the fallback) is already resident
    CHECK(stats->scene_draws > 0u);

    // A finished preload is idempotent: nothing left to load.
    rt.begin_preload();
    p = rt.poll_preload();
    CHECK(p.total == 0u);
    CHECK(p.finished);
    CHECK(rt.render_frame()->model_uploads == 0u);
}

TEST_CASE("Runtime: without a preload the first frame uploads the models synchronously",
          "[runtime][preload][ecr-u08][gpu]") {
    TempDirGuard tmp("sync");
    const auto scene = write_scene(tmp.dir);
    yr::runtime::EngineRuntime rt;
    if (!rt.initialize(make_config())) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    REQUIRE(rt.load_scene_file(scene).has_value());
    CHECK_FALSE(rt.camera_view().valid);
    auto first = rt.render_frame();
    REQUIRE(first.has_value());
    CHECK(first->model_uploads == 4u);
    CHECK(rt.render_frame()->model_uploads == 0u);
}

TEST_CASE("Runtime: camera_view reports heading (north = -Z) and roll; motion blur can be vetoed",
          "[runtime][camera][ecr-u01][gpu]") {
    TempDirGuard tmp("camera");
    const auto scene = write_scene(tmp.dir);
    yr::runtime::EngineRuntime rt;
    if (!rt.initialize(make_config())) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    REQUIRE(rt.load_scene_file(scene).has_value());
    flecs::entity cam = rt.world().raw().lookup("Cam");
    REQUIRE(cam.is_valid());

    const std::pair<yr::f32, yr::f32> cases[] = {{0.0f, 0.0f}, {90.0f, 270.0f}, {180.0f, 180.0f}, {270.0f, 90.0f}};
    for (const auto& [yaw, heading] : cases) {
        INFO("yaw " << yaw);
        cam.set<yr::ecs::Transform>({.position = {0, 2, 8}, .rotation_euler_deg = {0, yaw, 12}});
        REQUIRE(rt.render_frame().has_value());
        const yr::runtime::CameraView v = rt.camera_view();
        CHECK(v.valid);
        const yr::f32 diff = std::fmod(std::abs(v.heading_deg - heading), 360.0f);
        CHECK(std::min(diff, 360.0f - diff) < 0.01f);
        CHECK(v.heading_deg >= 0.0f);
        CHECK(v.heading_deg < 360.0f);
        CHECK(v.roll_deg == Catch::Approx(12.0f));
        CHECK(v.position[2] == Catch::Approx(8.0f));
    }

    rt.set_motion_blur_allowed(false);
    CHECK(rt.render_frame().has_value());
    rt.set_motion_blur_allowed(true);
    CHECK(rt.render_frame().has_value());
}

namespace {

std::string base64(const std::string& in) {
    static constexpr char kTable[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    const auto byte = [&](std::size_t i) { return i < in.size() ? static_cast<unsigned char>(in[i]) : 0u; };
    for (std::size_t i = 0; i < in.size(); i += 3) {
        const unsigned v = (byte(i) << 16u) | (byte(i + 1) << 8u) | byte(i + 2);
        out += kTable[(v >> 18u) & 63u];
        out += kTable[(v >> 12u) & 63u];
        out += i + 1 < in.size() ? kTable[(v >> 6u) & 63u] : '=';
        out += i + 2 < in.size() ? kTable[v & 63u] : '=';
    }
    return out;
}

/// One 1 m triangle facing +Z, instanced by `nodes` glTF nodes spread along X.
void write_triangle_gltf(const std::filesystem::path& path, int nodes) {
    const float pos[9] = {-0.5f, 0.0f, 0.0f, 0.5f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
    const float nrm[9] = {0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f};
    const unsigned idx[3] = {0u, 1u, 2u};
    std::string buf(reinterpret_cast<const char*>(pos), sizeof(pos));
    buf.append(reinterpret_cast<const char*>(nrm), sizeof(nrm));
    buf.append(reinterpret_cast<const char*>(idx), sizeof(idx));
    std::string node_list, node_refs;
    for (int i = 0; i < nodes; ++i) {
        node_list += std::string(i ? "," : "") + R"({"mesh":0,"translation":[)" + std::to_string(1.5 * (i - 1)) + ",1,0]}";
        node_refs += std::string(i ? "," : "") + std::to_string(i);
    }
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    REQUIRE(out.is_open());
    out << R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[)" << node_refs << R"(]}],"nodes":[)" << node_list
        << R"(],"meshes":[{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1},"indices":2}]}],
"buffers":[{"byteLength":84,"uri":"data:application/octet-stream;base64,)" << base64(buf) << R"("}],
"bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":36},
               {"buffer":0,"byteOffset":72,"byteLength":12}],
"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[-0.5,0,0],"max":[0.5,1,0]},
             {"bufferView":1,"componentType":5126,"count":3,"type":"VEC3"},
             {"bufferView":2,"componentType":5125,"count":3,"type":"SCALAR"}]})";
}

/// MeshRenderer node instances drawn by a frame (instancing merges them into fewer draws).
yr::u32 drawn_instances(const yr::runtime::RuntimeFrameStats& s) {
    return s.mesh_lod_instances[0] + s.mesh_lod_instances[1] + s.mesh_lod_instances[2];
}

/// A camera, a sun and one MeshRenderer drawing `models/thing.gltf` (scene-relative).
std::filesystem::path write_thing_scene(const std::filesystem::path& dir) {
    std::filesystem::create_directories(dir);
    const auto scene = dir / "thing.yun.scene.json";
    std::ofstream out(scene, std::ios::binary | std::ios::trunc);
    REQUIRE(out.is_open());
    out << R"({
  "version": "1.0",
  "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 1, 8] }, "Camera": { "fov_deg": 60.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-50, 20, 0] },
        "DirectionalLight": { "intensity_lux": 60000.0, "cast_shadows": false } } },
    { "id": "Thing", "components": { "Transform": {}, "MeshRenderer": { "mesh": "models/thing.gltf", "visible": true } } }
  ]
})";
    return scene;
}

} // namespace

TEST_CASE("Runtime: reloading a scene picks up a model file changed at the same path",
          "[runtime][preload][mesh-cache][gpu]") {
    TempDirGuard tmp("mesh_stale");
    const auto scene = write_thing_scene(tmp.dir);
    write_triangle_gltf(tmp.dir / "models" / "thing.gltf", 1);
    yr::runtime::EngineRuntime rt;
    if (!rt.initialize(make_config())) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    REQUIRE(rt.load_scene_file(scene).has_value());
    auto first = rt.render_frame();
    REQUIRE(first.has_value());
    CHECK(first->model_uploads == 1u);
    CHECK(drawn_instances(*first) == 1u);

    // Unchanged file: the reload keeps the resident model.
    REQUIRE(rt.load_scene_file(scene).has_value());
    auto same = rt.render_frame();
    REQUIRE(same.has_value());
    CHECK(same->model_uploads == 0u);
    CHECK(drawn_instances(*same) == 1u);

    // Same path, new content (three instances): the reload must draw the new file.
    write_triangle_gltf(tmp.dir / "models" / "thing.gltf", 3);
    REQUIRE(rt.load_scene_file(scene).has_value());
    auto changed = rt.render_frame();
    REQUIRE(changed.has_value());
    CHECK(changed->model_uploads == 1u);
    CHECK(drawn_instances(*changed) == 3u);
    CHECK(changed->validation_errors == 0u);
}

TEST_CASE("Runtime: scenes in different folders never share a model by its relative path",
          "[runtime][preload][mesh-cache][gpu]") {
    TempDirGuard tmp("mesh_dirs");
    const auto scene_b = write_thing_scene(tmp.dir / "exp_b");
    const auto scene_c = write_thing_scene(tmp.dir / "exp_c");
    write_triangle_gltf(tmp.dir / "exp_b" / "models" / "thing.gltf", 1);
    write_triangle_gltf(tmp.dir / "exp_c" / "models" / "thing.gltf", 3);
    yr::runtime::EngineRuntime rt;
    if (!rt.initialize(make_config())) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    REQUIRE(rt.load_scene_file(scene_b).has_value());
    auto b = rt.render_frame();
    REQUIRE(b.has_value());
    CHECK(drawn_instances(*b) == 1u);

    REQUIRE(rt.load_scene_file(scene_c).has_value());
    auto c = rt.render_frame();
    REQUIRE(c.has_value());
    CHECK(c->model_uploads == 1u);
    CHECK(drawn_instances(*c) == 3u);
    CHECK(c->validation_errors == 0u);
}
