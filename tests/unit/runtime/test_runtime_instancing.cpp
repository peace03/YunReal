#include <catch2/catch_test_macros.hpp>

#include "yunreal/ai_bridge/frame_report.hpp"
#include "yunreal/asset/image_io.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace {

struct TempDirGuard {
    std::filesystem::path dir;
    explicit TempDirGuard(std::string_view tag) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = std::filesystem::temp_directory_path() /
              ("yr_runtime_inst_test_" + std::string(tag) + "_" + std::to_string(stamp));
        std::filesystem::create_directories(dir);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

void write_text_file(const std::filesystem::path& path, std::string_view text) {
    std::ofstream out(path, std::ios::out | std::ios::trunc | std::ios::binary);
    REQUIRE(out.is_open());
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    REQUIRE(out.good());
}

std::string to_utf8(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

// One triangle (0,0,0)-(1,0,0)-(0,1,0) as glTF mesh 0; `nodes_json` places it.
void write_triangle_model(const std::filesystem::path& path, std::string_view nodes_json,
                          std::string_view scene_nodes) {
    write_text_file(path, std::string(R"({
  "asset": { "version": "2.0" },
  "buffers": [{ "byteLength": 44,
    "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAABAAIAAAA=" }],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0, "byteLength": 36 },
    { "buffer": 0, "byteOffset": 36, "byteLength": 6 }
  ],
  "accessors": [
    { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
      "min": [0.0, 0.0, 0.0], "max": [1.0, 1.0, 0.0] },
    { "bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR" }
  ],
  "meshes": [{ "primitives": [{ "attributes": { "POSITION": 0 }, "indices": 1 }] }],
  "nodes": )") + std::string(nodes_json) + R"(,
  "scenes": [{ "nodes": )" + std::string(scene_nodes) + R"( }]
})");
}

std::string scene_json(std::string_view model_entities) {
    return std::string(R"({
  "version": "1.0",
  "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 1, 6] },
        "Camera": { "fov_deg": 60.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-50, 20, 0] },
        "DirectionalLight": { "intensity_lux": 90000.0, "cast_shadows": true } } })") +
           std::string(model_entities) + R"(
  ]
})";
}

[[nodiscard]] bool init_runtime(yr::runtime::EngineRuntime& rt) {
    return rt.initialize({.headless = true,
                          .enable_validation = true,
                          .enable_rhi = true,
                          .enable_physics = false,
                          .enable_audio = false,
                          .enable_animation = false,
                          .enable_scripts = false,
                          .width = 64,
                          .height = 64})
        .has_value();
}

} // namespace

TEST_CASE("Runtime: a glTF mesh used by several nodes is one instanced draw over one shared buffer",
          "[runtime][gltf][instancing][gpu]") {
    TempDirGuard tmp("nodes");
    write_triangle_model(tmp.dir / "one.gltf",
                         R"([{ "mesh": 0 }, { "translation": [9, 0, 0] }, { "translation": [0, 9, 0] }])",
                         "[0, 1, 2]");
    write_triangle_model(tmp.dir / "three.gltf",
                         R"([{ "mesh": 0 }, { "mesh": 0, "translation": [2, 0, 0] }, { "mesh": 0, "translation": [-2, 0, 0] }])",
                         "[0, 1, 2]");
    auto make_scene = [&](const char* name, const char* model) {
        const auto path = tmp.dir / name;
        write_text_file(path, scene_json(std::string(R"(,
    { "id": "Model", "components": { "Transform": {},
        "MeshRenderer": { "mesh": ")") + model + R"(", "visible": true } } })"));
        return path;
    };

    yr::runtime::EngineRuntime rt;
    if (!init_runtime(rt)) {
        SKIP("Headless Vulkan runtime unavailable");
    }

    REQUIRE(rt.load_scene_file(make_scene("one.yun.scene.json", "one.gltf")).has_value());
    auto one = rt.render_frame();
    REQUIRE(one.has_value());
    const auto three_scene = make_scene("three.yun.scene.json", "three.gltf");
    REQUIRE(rt.load_scene_file(three_scene).has_value());
    auto three = rt.render_frame();
    REQUIRE(three.has_value());

    // All three node placements of the shared mesh are batched into a single draw call.
    CHECK(one->scene_draws == 1u);
    CHECK(three->scene_draws == 1u);
    CHECK(three->validation_errors == 0u);

    // Instances share a model's vertex data: the model is one cache entry, not one per node.
    const auto model = rt.load_scene_model("three.gltf");
    CHECK(model.meshes.size() == 1u);
    CHECK(model.instances.size() == 3u);

    // Every instance still lands on screen: the triangles at x = -2, 0, +2 project to three
    // separate column bands of the 64x64 albedo (camera at z = 6, 60 deg vertical fov).
    auto paths = rt.capture_aov({.scene_path = to_utf8(three_scene),
                                 .width = 64,
                                 .height = 64,
                                 .aovs = {"albedo"},
                                 .output_dir = to_utf8(tmp.dir / "capture")});
    REQUIRE(paths.has_value());
    REQUIRE(paths->size() == 1u);
    auto img = yr::asset::load_image_rgba8(paths->front());
    REQUIRE(img.has_value());
    REQUIRE(img->width == 64u);
    auto covered_in = [&](yr::u32 x0, yr::u32 x1) {
        yr::u32 n = 0;
        for (yr::u32 y = 0; y < img->height; ++y) {
            for (yr::u32 x = x0; x < x1; ++x) {
                n += img->pixels[(static_cast<size_t>(y) * img->width + x) * 4u + 3u] > 128u ? 1u : 0u;
            }
        }
        return n;
    };
    CHECK(covered_in(10, 26) > 5u);  // node at x = -2
    CHECK(covered_in(29, 44) > 5u);  // node at x = 0
    CHECK(covered_in(47, 62) > 5u);  // node at x = +2
    CHECK(covered_in(0, 10) == 0u);
    CHECK(rt.last_frame_stats().validation_errors == 0u);
}

TEST_CASE("Runtime: many entities sharing a glTF mesh batch per material across moving frames",
          "[runtime][gltf][instancing][gpu]") {
    TempDirGuard tmp("entities");
    write_triangle_model(tmp.dir / "three.gltf",
                         R"([{ "mesh": 0 }, { "mesh": 0, "translation": [2, 0, 0] }, { "mesh": 0, "translation": [-2, 0, 0] }])",
                         "[0, 1, 2]");
    write_text_file(tmp.dir / "tint.yun.mat.json",
                    R"({ "shader": "pbr_deferred", "vectors": { "base_color": [0.1, 0.9, 0.1, 1.0] } })");

    // 12 plain entities (36 node instances, one batch) + 2 tinted ones (6 instances, a second batch).
    std::string entities;
    for (int i = 0; i < 14; ++i) {
        const bool tinted = i >= 12;
        entities += R"(,
    { "id": "M)" + std::to_string(i) + R"(", "components": { "Transform": { "position": [)" +
                    std::to_string((i % 4) * 0.5 - 0.75) + ", " + std::to_string((i / 4) * 0.4 - 0.5) +
                    R"(, -2] },
        "MeshRenderer": { "mesh": "three.gltf", )" +
                    (tinted ? std::string(R"("material": "tint.yun.mat.json", )") : std::string()) +
                    R"("visible": true } } })";
    }
    const auto scene_path = tmp.dir / "many.yun.scene.json";
    write_text_file(scene_path, scene_json(entities));

    yr::runtime::EngineRuntime rt;
    if (!init_runtime(rt)) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    REQUIRE(rt.load_scene_file(scene_path).has_value());

    // Several frames in flight with every instance moving: prev_model differs from model each
    // frame and the per-frame instance buffers overlap on the GPU.
    for (int frame = 0; frame < 4; ++frame) {
        INFO("frame " << frame);
        auto stats = rt.render_frame();
        REQUIRE(stats.has_value());
        CHECK(stats->scene_draws == 2u);
        CHECK(stats->validation_errors == 0u);
        rt.world().raw().each([](flecs::entity, yr::ecs::Transform& tr, const yr::ecs::MeshRenderer&) {
            tr.position[0] += 0.15f;
        });
    }
    REQUIRE(rt.rhi_device() != nullptr);
    rt.rhi_device()->wait_idle();
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
}
