// ECR-G09 World Partition acceptance: 16x9 sweep, round-trip baseline, hysteresis, delayed GPU
// destruction, commit budget, save/shutdown safety, missing/corrupt cells, physics determinism
// gap-free HLOD switching and per-texture commit units.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/asset/image_io.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <limits>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;
using yr::runtime::EngineRuntime;

constexpr int kGridX = 16;
constexpr int kGridZ = 9;

struct TempDir {
    fs::path dir;
    TempDir() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = fs::temp_directory_path() / ("yr_runtime_stream_" + std::to_string(stamp));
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

struct WorldOptions {
    int markers = 0;            ///< extra transform-only entities per cell (commit units)
    bool physics_ground = false; ///< static box ground + mesh crate in cell (0, 0)
    bool ball = false;          ///< dynamic sphere in the base scene above cell (0, 0)
    int destroy_delay = 2;
    float cell = 10.0f;         ///< cell size (radii scale: load 1.2, unload 1.8, HLOD 6 cells)
    std::string partition_json; ///< overrides the WorldPartition numbers (after cells_dir) when set
};

/// 10 m cells (load 12 m, unload 18 m, HLOD 60 m). Each cell: three rocks with a per-cell model key
/// (missing file -> fallback sphere, so every cell owns an evictable model) and a cube HLOD proxy.
fs::path write_world(const TempDir& tmp, const WorldOptions& o = {}) {
    std::string manifest = R"({ "cells": [)";
    for (int z = 0; z < kGridZ; ++z) {
        for (int x = 0; x < kGridX; ++x) {
            manifest += (x || z ? "," : "") + std::string(R"({ "cell": [)") + std::to_string(x) + "," +
                        std::to_string(z) + R"(], "hlod_mesh": "procedural://cube" })";
            const float cx = (static_cast<float>(x) + 0.5f) * o.cell;
            const float cz = (static_cast<float>(z) + 0.5f) * o.cell;
            const std::string key = "cellmesh_" + std::to_string(x) + "_" + std::to_string(z) + ".gltf";
            std::string cell = R"({ "version": "1.0", "entities": [)";
            for (int i = 0; i < 3; ++i) {
                cell += (i ? "," : "") + std::string(R"({ "id": "Rock)") + std::to_string(i) +
                        R"(", "components": { "Transform": { "position": [)" + std::to_string(cx - 3.0f + 3.0f * i) +
                        ", 0.5, " + std::to_string(cz) + R"(] }, "MeshRenderer": { "mesh": ")" + key + R"(" } } })";
            }
            for (int i = 0; i < o.markers; ++i) { // Marker0 hangs under Rock0: one family, one batch
                cell += R"(, { "id": "Marker)" + std::to_string(i) + (i == 0 ? R"(", "parent": "Rock0)" : "") +
                        R"(", "components": { "Transform": { "position": [0, 1, 0] } } })";
            }
            if (o.physics_ground && x == 0 && z == 0) {
                cell += R"(, { "id": "Ground", "components": { "Transform": { "position": [5, -0.5, 5] },
                           "Collider": { "shape": "box", "half_extents": [5, 0.5, 5] },
                           "RigidBody": { "motion_type": "static" } } },
                         { "id": "Crate", "components": { "Transform": { "position": [8, 0.5, 8] },
                           "MeshRenderer": { "mesh": "procedural://cube" }, "Collider": { "shape": "mesh" } } },
                         { "id": "Thrower", "components": { "ScriptComponent": { "module_path": "x.ts" },
                           "RigidBody": { "motion_type": "dynamic" }, "Collider": { "shape": "sphere" } } })";
            }
            write(tmp.dir / "cells" / ("cell_" + std::to_string(x) + "_" + std::to_string(z) + ".yun.cell.json"),
                  cell + "] }");
        }
    }
    write(tmp.dir / "cells" / "hlod.manifest.json", manifest + "] }");
    const auto scene = tmp.dir / "world.yun.scene.json";
    write(scene, R"({ "version": "1.0", "entities": [
        { "id": "Cam", "components": { "Transform": { "position": [5, 2, 5] }, "Camera": { "primary": true } } },
        { "id": "World", "components": { "Transform": {}, "WorldPartition": { "cells_dir": "cells",
            )" +
                     (o.partition_json.empty()
                          ? R"("cell_size_m": )" + std::to_string(o.cell) + R"(, "load_radius_m": )" +
                                std::to_string(o.cell * 1.2f) + R"(, "unload_radius_m": )" +
                                std::to_string(o.cell * 1.8f) + R"(, "hlod_radius_m": )" + std::to_string(o.cell * 6.0f) +
                                R"(, "commit_budget_ms": 1.5, "destroy_delay_frames": )" +
                                std::to_string(o.destroy_delay)
                          : o.partition_json) +
                     R"( } } })" +
                     (o.ball ? R"(, { "id": "Ball", "components": { "Transform": { "position": [5, 3, 5] },
            "RigidBody": { "motion_type": "dynamic" }, "Collider": { "shape": "sphere", "radius": 0.5 } } })"
                             : "") +
                     "] }");
    return scene;
}

yr::runtime::RuntimeConfig gpu_config(bool sync) {
    return {.headless = true, .enable_validation = true, .enable_rhi = true, .enable_physics = false,
            .enable_audio = false, .enable_animation = false, .enable_scripts = false, .enable_rt_gi = false,
            .enable_particles = false, .width = 64, .height = 64, .synchronous_streaming = sync};
}

void move_camera(EngineRuntime& rt, float x, float z) {
    rt.world().raw().lookup("Cam").get_mut<yr::ecs::Transform>().position = {x, 2.0f, z};
}

yr::runtime::RuntimeFrameStats frame(EngineRuntime& rt) {
    auto r = rt.render_frame();
    REQUIRE(r.has_value());
    return *r;
}

/// Renders until no cell is loading or committing (async workers), at most `max_frames`.
void settle(EngineRuntime& rt, int max_frames = 400) {
    for (int i = 0; i < max_frames; ++i) {
        (void)frame(rt);
        const auto s = rt.streaming_stats();
        if (s.cells_loading == 0 && s.cells_committing == 0) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    FAIL("streaming did not settle");
}

bool hlod_visible(EngineRuntime& rt, int x, int z) {
    auto e = rt.world().raw().lookup(("hlod__c" + std::to_string(x) + "_" + std::to_string(z) + "__").c_str());
    REQUIRE(e.is_valid());
    return e.get<yr::ecs::MeshRenderer>().visible;
}

/// One-triangle `<name>.gltf` textured with `images` as base color, normal, metallic-roughness and
/// emissive (in that order; default `<name>_b.png`, `<name>_n.png`). Each image is a solid 8x8 PNG.
void write_textured_model(const fs::path& dir, const std::string& name, std::vector<std::string> images = {}) {
    if (images.empty()) images = {name + "_b.png", name + "_n.png"};
    REQUIRE(images.size() <= 4u);
    const char* slots[] = {R"("pbrMetallicRoughness":{"baseColorTexture":{"index":0}})", R"("normalTexture":{"index":1})",
                           R"("pbrMetallicRoughness":{"baseColorTexture":{"index":0},"metallicRoughnessTexture":{"index":2}})",
                           R"("emissiveTexture":{"index":3})"};
    std::string material = slots[0], textures, uris;
    for (std::size_t i = 0; i < images.size(); ++i) {
        if (i == 1 || i == 3) material += std::string(",") + slots[i];
        if (i == 2) material.replace(0, std::string(slots[0]).size(), slots[2]);
        textures += (i ? "," : "") + std::string(R"({"source":)") + std::to_string(i) + "}";
        uris += (i ? "," : "") + std::string(R"({"uri":")") + images[i] + R"("})";
    }
    const float attrs[] = {0, 0, 0, 1, 0, 0, 0, 0, 1,  // POSITION
                           0, 1, 0, 0, 1, 0, 0, 1, 0,  // NORMAL
                           0, 0, 1, 0, 0, 1};          // TEXCOORD_0
    const yr::u32 idx[] = {0, 2, 1};
    std::string bin(reinterpret_cast<const char*>(attrs), sizeof(attrs));
    bin.append(reinterpret_cast<const char*>(idx), sizeof(idx));
    write(dir / (name + ".bin"), bin);
    write(dir / (name + ".gltf"), R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],
        "meshes":[{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3,"material":0}]}],
        "materials":[{)" + material + R"(}],"textures":[)" + textures + R"(],"images":[)" + uris + R"(],
        "buffers":[{"uri":")" + name + R"(.bin","byteLength":108}],
        "bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":36},
          {"buffer":0,"byteOffset":72,"byteLength":24},{"buffer":0,"byteOffset":96,"byteLength":12}],
        "accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,0,1]},
          {"bufferView":1,"componentType":5126,"count":3,"type":"VEC3"},
          {"bufferView":2,"componentType":5126,"count":3,"type":"VEC2"},
          {"bufferView":3,"componentType":5125,"count":3,"type":"SCALAR"}]})");
    yr::asset::ImageRgba8 img{.width = 8, .height = 8};
    img.pixels.assign(8u * 8u * 4u, 200);
    for (const auto& image : images) {
        REQUIRE(yr::asset::write_png_rgba8((dir / image).string(), img).has_value());
    }
}

/// Cells 3 and 5 of a 10 m partition (load 12 m, unload 18 m, no HLOD) both draw the textured m.gltf.
fs::path write_shared_model_world(const TempDir& tmp) {
    write_textured_model(tmp.dir, "m");
    write(tmp.dir / "cells" / "hlod.manifest.json",
          R"({ "cells": [{ "cell": [3, 0], "hlod_mesh": "" }, { "cell": [5, 0], "hlod_mesh": "" }] })");
    for (const int x : {3, 5}) {
        write(tmp.dir / "cells" / ("cell_" + std::to_string(x) + "_0.yun.cell.json"),
              R"({ "version": "1.0", "entities": [{ "id": "M", "components": { "Transform": { "position": [)" +
                  std::to_string(x * 10 + 5) + R"(, 0, 5] }, "MeshRenderer": { "mesh": "m.gltf" } } }] })");
    }
    auto scene = tmp.dir / "world.yun.scene.json";
    write(scene, R"({ "version": "1.0", "entities": [
        { "id": "Cam", "components": { "Transform": { "position": [35, 2, 5] }, "Camera": { "primary": true } } },
        { "id": "World", "components": { "Transform": {}, "WorldPartition": { "cells_dir": "cells", "cell_size_m": 10,
          "load_radius_m": 12, "unload_radius_m": 18, "hlod_radius_m": 0, "destroy_delay_frames": 4 } } }] })");
    return scene;
}

} // namespace

TEST_CASE("ECR-G09 streaming 1: async sweep over 16x9 cells", "[runtime][streaming][gpu]") {
    TempDir tmp;
    EngineRuntime rt;
    if (!rt.initialize(gpu_config(false))) SKIP("Headless Vulkan runtime unavailable");
    REQUIRE(rt.load_scene_file(write_world(tmp)).has_value());
    std::set<std::array<yr::i32, 2>> seen;
    for (const float z : {5.0f, 25.0f, 45.0f, 65.0f, 85.0f}) {
        for (float x = 5.0f; x <= 155.0f; x += 5.0f) {
            move_camera(rt, x, z);
            settle(rt);
            const auto s = rt.streaming_stats();
            CHECK(s.cells_active <= 25u); // the 18 m unload radius keeps at most 5x5 cells
            CHECK(s.streamed_entities == s.cells_active * 3u);
            for (const auto& c : s.active_cells) seen.insert(c);
        }
    }
    CHECK(seen.size() == static_cast<std::size_t>(kGridX * kGridZ));
    CHECK(rt.streaming_stats().load_failures == 0u);
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("ECR-G09 streaming 2-4: round trip baseline, hysteresis, delayed destroy", "[runtime][streaming][gpu]") {
    TempDir tmp;
    EngineRuntime rt;
    if (!rt.initialize(gpu_config(true))) SKIP("Headless Vulkan runtime unavailable");
    REQUIRE(rt.load_scene_file(write_world(tmp, {.destroy_delay = 2})).has_value());
    for (int i = 0; i < 3; ++i) (void)frame(rt);
    const auto base = rt.streaming_stats();
    const auto base_entities = rt.world().raw().count<yr::ecs::Transform>();
    REQUIRE(base.cells_active == 4u); // (0..1) x (0..1) around (5, 5)

    // 3. Hysteresis: oscillating across a cell border (load 12 m / unload 18 m) never reloads.
    for (int i = 0; i < 30; ++i) {
        move_camera(rt, i % 2 ? 12.0f : 8.0f, 5.0f);
        (void)frame(rt);
    }
    const auto osc = rt.streaming_stats();
    CHECK(osc.cell_unloads == base.cell_unloads);
    CHECK(osc.cell_loads == base.cell_loads + 2u); // column x = 2 came within 12 m once

    // 4. Far away: cells unload, their GPU data waits destroy_delay_frames + its submission.
    move_camera(rt, 500.0f, 500.0f);
    (void)frame(rt);
    auto far = rt.streaming_stats();
    CHECK(far.cells_active == 0u);
    CHECK(far.streamed_entities == 0u);
    CHECK(far.pending_destroys > 0u);
    CHECK(far.resident_models < base.resident_models);
    (void)frame(rt);
    CHECK(rt.streaming_stats().pending_destroys > 0u); // still within the frame delay
    for (int i = 0; i < 50 && rt.streaming_stats().pending_destroys > 0u; ++i) (void)frame(rt);
    far = rt.streaming_stats();
    CHECK(far.pending_destroys == 0u);
    CHECK(far.hlod_visible == 0u);

    // 2. Back to the start: the baseline (models, textures, motion history, entities) is restored.
    move_camera(rt, 5.0f, 5.0f);
    for (int i = 0; i < 3; ++i) (void)frame(rt);
    const auto back = rt.streaming_stats();
    CHECK(back.cells_active == base.cells_active);
    CHECK(back.active_cells == base.active_cells);
    CHECK(back.resident_models == base.resident_models);
    CHECK(back.resident_textures == base.resident_textures);
    CHECK(back.motion_entries == base.motion_entries);
    CHECK(back.hlod_visible == base.hlod_visible);
    CHECK(rt.world().raw().count<yr::ecs::Transform>() == base_entities);
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("ECR-G09 streaming 5: commit budget carries over with an injected clock", "[runtime][streaming][gpu]") {
    TempDir tmp;
    EngineRuntime rt;
    double fake_ms = 0.0;
    auto cfg = gpu_config(false);
    cfg.streaming_clock = [&fake_ms] { return fake_ms += 0.5; }; // every query costs 0.5 ms
    if (!rt.initialize(cfg)) SKIP("Headless Vulkan runtime unavailable");
    REQUIRE(rt.load_scene_file(write_world(tmp, {.markers = 40})).has_value());
    bool carried_over = false;
    for (int i = 0; i < 400; ++i) {
        (void)frame(rt);
        const auto s = rt.streaming_stats();
        // 1.5 ms budget at 0.5 ms per query: at most budget / unit + 1 units per update.
        CHECK(s.commit_units_last_update <= 4u);
        CHECK(s.commit_ms_last_update <= 1.5 + 2 * 0.5);
        carried_over |= s.cells_committing > 0u;
        if (s.cells_active == 4u && s.cells_loading == 0u && s.cells_committing == 0u) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(carried_over);
    CHECK(rt.streaming_stats().cells_active == 4u);
    CHECK(rt.streaming_stats().streamed_entities == 4u * (3u + 40u));
}

TEST_CASE("ECR-G09 streaming 6: cells are never saved; reload and shutdown mid-load are safe",
          "[runtime][streaming][gpu]") {
    TempDir tmp;
    const auto scene = write_world(tmp);
    {
        EngineRuntime rt;
        if (!rt.initialize(gpu_config(true))) SKIP("Headless Vulkan runtime unavailable");
        REQUIRE(rt.load_scene_file(scene).has_value());
        (void)frame(rt);
        REQUIRE(rt.streaming_stats().streamed_entities > 0u);
        const auto json = yr::ecs::save_scene_json(rt.world());
        REQUIRE(json.has_value());
        CHECK(json->find("c0_0__") == std::string::npos);
        CHECK(json->find("hlod__") == std::string::npos);
        CHECK(json->find("WorldPartition") != std::string::npos);
        // Reloading the scene drops every streamed entity and streams again.
        REQUIRE(rt.load_scene_file(scene).has_value());
        CHECK(rt.streaming_stats().streamed_entities == 0u);
        (void)frame(rt);
        CHECK(rt.streaming_stats().cells_active == 4u);
        CHECK(rt.rhi_device()->validation_error_count() == 0u);
    }
    EngineRuntime rt;
    REQUIRE(rt.initialize(gpu_config(false)));
    REQUIRE(rt.load_scene_file(scene).has_value());
    (void)frame(rt); // workers launched
    move_camera(rt, 75.0f, 45.0f);
    (void)frame(rt);
    REQUIRE(rt.load_scene_file(scene).has_value()); // joins in-flight workers
    (void)frame(rt);
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
    rt.shutdown(); // with cells in flight again
}

TEST_CASE("ECR-G09 streaming 7: missing and corrupt cells warn once and are not retried",
          "[runtime][streaming][gpu]") {
    TempDir tmp;
    const auto scene = write_world(tmp);
    fs::remove(tmp.dir / "cells" / "cell_0_0.yun.cell.json");
    write(tmp.dir / "cells" / "cell_1_0.yun.cell.json", "{ not json");
    EngineRuntime rt;
    if (!rt.initialize(gpu_config(true))) SKIP("Headless Vulkan runtime unavailable");
    REQUIRE(rt.load_scene_file(scene).has_value());
    for (int i = 0; i < 10; ++i) (void)frame(rt);
    const auto s = rt.streaming_stats();
    CHECK(s.load_failures == 2u);
    CHECK(s.cells_active == 2u); // (0, 1) and (1, 1)
    CHECK(hlod_visible(rt, 0, 0)); // a failed cell keeps its proxy
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("ECR-G09 streaming 8: synchronous streaming keeps physics deterministic", "[runtime][streaming]") {
    TempDir tmp;
    const auto scene = write_world(tmp, {.physics_ground = true, .ball = true});
    auto run = [&] {
        EngineRuntime rt;
        REQUIRE(rt.initialize({.headless = true, .enable_rhi = false, .enable_physics = true, .enable_audio = false,
                               .enable_animation = false, .enable_scripts = false, .enable_particles = false,
                               .synchronous_streaming = true}));
        REQUIRE(rt.load_scene_file(scene).has_value());
        auto r = rt.step_simulation(120, 1.0f / 60.0f, 7);
        REQUIRE(r.has_value());
        const auto ball = rt.world().raw().lookup("Ball").get<yr::ecs::Transform>().position;
        CHECK(ball[1] > 0.0f); // landed on the streamed static ground
        CHECK(rt.world().raw().lookup("c0_0__Crate").is_valid());
        CHECK_FALSE(rt.world().raw().lookup("c0_0__Thrower").has<yr::ecs::RigidBody>()); // dynamic body stripped
        return r->physics_state_hash;
    };
    const auto a = run();
    CHECK(a == run());
}

TEST_CASE("ECR-G09 streaming 9: HLOD proxies switch without empty frames and cut draws far away",
          "[runtime][streaming][gpu]") {
    TempDir tmp;
    EngineRuntime rt;
    if (!rt.initialize(gpu_config(true))) SKIP("Headless Vulkan runtime unavailable");
    REQUIRE(rt.load_scene_file(write_world(tmp)).has_value());
    yr::u32 near_draws = 0, far_draws = 0;
    for (float x = -60.0f; x <= 40.0f; x += 2.5f) {
        move_camera(rt, x, 45.0f);
        const auto st = frame(rt);
        const auto s = rt.streaming_stats();
        const std::set<std::array<yr::i32, 2>> active(s.active_cells.begin(), s.active_cells.end());
        for (int cz = 0; cz < kGridZ; ++cz) {
            for (int cx = 0; cx < kGridX; ++cx) {
                const float dx = std::max({cx * 10.0f - x, 0.0f, x - (cx * 10.0f + 10.0f)});
                const float dz = std::max({cz * 10.0f - 45.0f, 0.0f, 45.0f - (cz * 10.0f + 10.0f)});
                if (dx * dx + dz * dz > 60.0f * 60.0f) continue;
                // Exactly one representation: the detail cell or its proxy, never both, never neither.
                CHECK(hlod_visible(rt, cx, cz) != active.contains({cx, cz}));
            }
        }
        if (x == -40.0f) far_draws = st.scene_draws;
        if (x == 40.0f) near_draws = st.scene_draws;
    }
    CHECK(far_draws > 0u);
    CHECK(far_draws < near_draws);
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("ECR-G09 streaming 10: 1.6 km traverse keeps residency and memory bounded",
          "[runtime][streaming][gpu]") {
    TempDir tmp;
    EngineRuntime rt;
    if (!rt.initialize(gpu_config(true))) SKIP("Headless Vulkan runtime unavailable");
    // 16 x 9 cells of 100 m = 1.6 km x 0.9 km; unload radius 180 m keeps at most 5 x 5 cells.
    REQUIRE(rt.load_scene_file(write_world(tmp, {.cell = 100.0f})).has_value());
    yr::u32 peak_cells = 0, peak_models = 0, peak_entities = 0, peak_pending = 0;
    std::set<std::array<yr::i32, 2>> seen;
    for (float x = 50.0f; x <= 1550.0f; x += 25.0f) {
        move_camera(rt, x, 450.0f);
        (void)frame(rt);
        const auto s = rt.streaming_stats();
        peak_cells = std::max(peak_cells, s.cells_active);
        peak_models = std::max(peak_models, s.resident_models);
        peak_entities = std::max(peak_entities, s.streamed_entities);
        peak_pending = std::max(peak_pending, s.pending_destroys);
        for (const auto& c : s.active_cells) seen.insert(c);
    }
    CHECK(peak_cells <= 25u);
    CHECK(peak_entities <= 25u * 3u);
    CHECK(peak_models <= 25u + 1u); // one model per active cell + the shared HLOD cube
    CHECK(peak_pending <= 25u * 3u); // evicted GPU data is reclaimed, not accumulated
    CHECK(seen.size() >= 16u * 3u);  // the sweep really crossed the whole 1.6 km span
    CHECK(rt.streaming_stats().load_failures == 0u);
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("ECR-G09 streaming 10b: an async traverse without settling keeps residency bounded",
          "[runtime][streaming][gpu]") {
    TempDir tmp;
    EngineRuntime rt;
    if (!rt.initialize(gpu_config(false))) SKIP("Headless Vulkan runtime unavailable");
    // One frame per 100 m step, so a new cell column launches every update while others load: a
    // pin taken on a model kept alive only by another loading cell's pin would chain forever.
    REQUIRE(rt.load_scene_file(write_world(tmp, {.cell = 100.0f})).has_value());
    yr::u32 peak_models = 0;
    for (int pass = 0; pass < 2; ++pass) {
        for (float x = 50.0f; x <= 1550.0f; x += 100.0f) {
            move_camera(rt, pass == 0 ? x : 1600.0f - x, 450.0f);
            (void)frame(rt);
            peak_models = std::max(peak_models, rt.streaming_stats().resident_models);
        }
    }
    // Active cells (<= 25) + cells still loading or committing (<= one 5-cell column ahead) + the cube.
    CHECK(peak_models <= 25u + 5u + 1u);
    CHECK(rt.streaming_stats().load_failures == 0u);
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("ECR-G09 streaming 11: a cell-load frame adds < 3 ms of commit time", "[runtime][streaming][gpu]") {
    TempDir tmp;
    EngineRuntime rt;
    if (!rt.initialize(gpu_config(false))) SKIP("Headless Vulkan runtime unavailable");
    REQUIRE(rt.load_scene_file(write_world(tmp, {.markers = 40})).has_value());
    double worst = 0.0;
    for (int i = 0; i < 400; ++i) {
        (void)frame(rt);
        const auto s = rt.streaming_stats();
        worst = std::max(worst, s.commit_ms_last_update);
        if (s.cells_active == 4u && s.cells_loading == 0u && s.cells_committing == 0u) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(rt.streaming_stats().cells_active == 4u);
    CHECK(worst < 3.0); // 1.5 ms budget + at most one unit of overshoot
}

TEST_CASE("ECR-G09 streaming 12: invalid configuration and extreme coordinates are survivable",
          "[runtime][streaming][gpu]") {
    TempDir tmp;
    EngineRuntime rt;
    if (!rt.initialize(gpu_config(true))) SKIP("Headless Vulkan runtime unavailable");
    // JSON cannot carry NaN/inf: use values the codec accepts but a streamer must clamp.
    const std::string bad = R"("cell_size_m": 10, "load_radius_m": 12, "unload_radius_m": -5,
        "hlod_radius_m": -1, "commit_budget_ms": -3, "destroy_delay_frames": 4000000000)";
    REQUIRE(rt.load_scene_file(write_world(tmp, {.partition_json = bad})).has_value());
    for (int i = 0; i < 3; ++i) (void)frame(rt);
    CHECK(rt.streaming_stats().cells_active == 4u); // unload < load raised to load; streaming still works

    auto& part = rt.world().raw().lookup("World").get_mut<yr::ecs::WorldPartition>();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    part.unload_radius_m = nan;
    part.hlod_radius_m = inf;
    part.commit_budget_ms = nan;
    part.load_radius_m = inf; // invalid -> 2 cells
    for (int i = 0; i < 3; ++i) (void)frame(rt);
    CHECK(rt.streaming_stats().cells_active > 0u);
    CHECK(rt.streaming_stats().cells_active <= 25u);
    part.load_radius_m = 1.0e30f; // capped to 64 cells: no cell explosion
    (void)frame(rt);

    for (const float v : {1.0e30f, -1.0e30f, nan, inf, -inf}) {
        move_camera(rt, v, v);
        (void)frame(rt); // no crash, no integer-overflow UB, no load storm
        CHECK(rt.streaming_stats().cells_loading == 0u);
    }
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("ECR-G09 streaming 13: one commit budget per frame, one texture per unit; mid-commit unloads free them",
          "[runtime][streaming][gpu]") {
    TempDir tmp;
    write_textured_model(tmp.dir, "hlod");
    write_textured_model(tmp.dir, "tex");
    write(tmp.dir / "cells" / "hlod.manifest.json",
          R"({ "cells": [{ "cell": [0, 0], "hlod_mesh": "hlod.gltf" }, { "cell": [5, 0], "hlod_mesh": "" }] })");
    write(tmp.dir / "cells" / "cell_0_0.yun.cell.json", R"({ "version": "1.0", "entities": [] })");
    write(tmp.dir / "cells" / "cell_5_0.yun.cell.json", R"({ "version": "1.0", "entities": [{ "id": "Tex",
        "components": { "Transform": { "position": [55, 0, 5] }, "MeshRenderer": { "mesh": "tex.gltf" } } }] })");
    const auto scene = tmp.dir / "world.yun.scene.json";
    write(scene, R"({ "version": "1.0", "entities": [
        { "id": "Cam", "components": { "Transform": { "position": [200, 2, 5] }, "Camera": { "primary": true } } },
        { "id": "World", "components": { "Transform": {}, "WorldPartition": { "cells_dir": "cells", "cell_size_m": 10,
          "load_radius_m": 12, "unload_radius_m": 18, "hlod_radius_m": 60, "commit_budget_ms": 1.5,
          "destroy_delay_frames": 1 } } }] })");
    EngineRuntime rt;
    double fake_ms = 0.0;
    auto cfg = gpu_config(false);
    cfg.streaming_clock = [&fake_ms] { return fake_ms += 2.0; }; // every query spends the budget: one unit
    if (!rt.initialize(cfg)) SKIP("Headless Vulkan runtime unavailable");
    REQUIRE(rt.load_scene_file(scene).has_value());
    const auto base = rt.streaming_stats();
    bool texture_ahead = false;
    int rendered = 0;
    // A player frame: fixed-step substeps, then the render. All of them share one budget.
    auto run_until = [&](auto done) {
        for (int i = 0; i < 400; ++i) {
            yr::u32 frame_units = 0;
            for (int step = 0; step < 2; ++step) {
                REQUIRE(rt.step_simulation(1, 1.0f / 60.0f, 1).has_value());
                frame_units += rt.streaming_stats().commit_units_last_update;
            }
            (void)frame(rt);
            const auto s = rt.streaming_stats();
            frame_units += s.commit_units_last_update;
            if (rendered++ > 0) CHECK(frame_units <= 1u); // until the first render every update refills
            texture_ahead |= s.resident_textures > base.resident_textures && s.resident_models == base.resident_models;
            if (done(s)) return s;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        FAIL("streaming did not reach the expected state");
        return rt.streaming_stats();
    };
    // 1. HLOD: texture, texture, then buffers in three updates; the textures are resident first.
    const auto hlod = run_until([&](const auto& s) { return s.resident_models == base.resident_models + 1u; });
    CHECK(texture_ahead);
    CHECK(hlod.resident_textures == base.resident_textures + 2u);

    // 2. The cell leaves range after its model's first texture: that texture is released at once.
    move_camera(rt, 55.0f, 5.0f);
    (void)run_until([&](const auto& s) {
        return s.cells_committing == 1u && s.resident_textures == hlod.resident_textures + 1u;
    });
    move_camera(rt, 200.0f, 5.0f);
    (void)frame(rt);
    auto s = rt.streaming_stats();
    CHECK(s.cells_committing == 0u);
    CHECK(s.resident_textures == hlod.resident_textures);
    CHECK(s.resident_models == hlod.resident_models);
    CHECK(s.pending_destroys >= 1u);

    // 3. A full load uploads both textures and the model; leaving range evicts all of it again.
    move_camera(rt, 55.0f, 5.0f);
    const auto loaded = run_until([](const auto& st) {
        return st.cells_active == 1u && st.cells_loading == 0u && st.cells_committing == 0u;
    });
    CHECK(loaded.resident_models == hlod.resident_models + 1u);
    CHECK(loaded.resident_textures == hlod.resident_textures + 2u);
    CHECK(loaded.streamed_entities == 1u);
    move_camera(rt, 200.0f, 5.0f);
    (void)frame(rt);
    s = rt.streaming_stats();
    CHECK(s.resident_models == hlod.resident_models);
    CHECK(s.resident_textures == hlod.resident_textures);
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("ECR-G09 streaming 14: evicting a model keeps a texture another cell staged mid-commit",
          "[runtime][streaming][gpu]") {
    TempDir tmp;
    // X (cell 5) stages the shared texture first (smallest key), then three more; Y (cell 3, earlier in
    // commit order) uses only the shared one and commits and unloads while X is still committing.
    write_textured_model(tmp.dir, "x", {"a_shared.png", "z1.png", "z2.png", "z3.png"});
    write_textured_model(tmp.dir, "y", {"a_shared.png"});
    write(tmp.dir / "cells" / "hlod.manifest.json",
          R"({ "cells": [{ "cell": [3, 0], "hlod_mesh": "" }, { "cell": [5, 0], "hlod_mesh": "" }] })");
    write(tmp.dir / "cells" / "cell_3_0.yun.cell.json", R"({ "version": "1.0", "entities": [{ "id": "Y",
        "components": { "Transform": { "position": [35, 0, 5] }, "MeshRenderer": { "mesh": "y.gltf" } } }] })");
    write(tmp.dir / "cells" / "cell_5_0.yun.cell.json", R"({ "version": "1.0", "entities": [{ "id": "X",
        "components": { "Transform": { "position": [55, 0, 5] }, "MeshRenderer": { "mesh": "x.gltf" } } }] })");
    const auto scene = tmp.dir / "world.yun.scene.json";
    write(scene, R"({ "version": "1.0", "entities": [
        { "id": "Cam", "components": { "Transform": { "position": [59, 2, 5] }, "Camera": { "primary": true } } },
        { "id": "World", "components": { "Transform": {}, "WorldPartition": { "cells_dir": "cells", "cell_size_m": 10,
          "load_radius_m": 12, "unload_radius_m": 18, "hlod_radius_m": 0, "commit_budget_ms": 1.5,
          "destroy_delay_frames": 1 } } }] })");
    EngineRuntime rt;
    double fake_ms = 0.0;
    auto cfg = gpu_config(false);
    cfg.streaming_clock = [&fake_ms] { return fake_ms += 2.0; }; // one unit per frame
    if (!rt.initialize(cfg)) SKIP("Headless Vulkan runtime unavailable");
    REQUIRE(rt.load_scene_file(scene).has_value());
    const auto base = rt.streaming_stats();
    auto run_until = [&](auto done) {
        for (int i = 0; i < 400; ++i) {
            (void)frame(rt);
            const auto s = rt.streaming_stats();
            if (done(s)) return s;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        FAIL_CHECK("streaming did not reach the expected state"); // FAIL would leave the return unreachable (C4702)
        return rt.streaming_stats();
    };
    // 1. Only X is in range (Y is 19 m away): X stages the shared texture.
    (void)run_until([&](const auto& s) {
        return s.cells_committing == 1u && s.resident_textures == base.resident_textures + 1u;
    });
    // 2. Y comes into range; its load finishes while nothing updates, so Y commits before X goes on.
    move_camera(rt, 50.0f, 5.0f);
    (void)frame(rt); // requests Y; X stages z1
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    const auto y_active = run_until([](const auto& s) { return s.cells_active == 1u; });
    REQUIRE(y_active.cells_committing == 1u); // X still mid-commit
    CHECK(y_active.resident_textures == base.resident_textures + 2u);
    // 3. Y leaves range: evicting its model must keep the shared texture X staged (X stages z2).
    move_camera(rt, 59.0f, 5.0f);
    (void)frame(rt);
    auto s = rt.streaming_stats();
    CHECK(s.cells_active == 0u);
    CHECK(s.resident_textures == base.resident_textures + 3u);
    const auto x_active = run_until([](const auto& st) {
        return st.cells_active == 1u && st.cells_loading == 0u && st.cells_committing == 0u;
    });
    CHECK(x_active.resident_models == base.resident_models + 1u);
    CHECK(x_active.resident_textures == base.resident_textures + 4u);
    // 4. X leaves too: every texture goes (an invalid entry for a lost texture would stay cached).
    move_camera(rt, 200.0f, 5.0f);
    (void)frame(rt);
    s = rt.streaming_stats();
    CHECK(s.resident_models == base.resident_models);
    CHECK(s.resident_textures == base.resident_textures);
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("ECR-G09 streaming 15: a host that only steps after rendering commits every step",
          "[runtime][streaming][gpu]") {
    TempDir tmp;
    write_textured_model(tmp.dir, "tex");
    write(tmp.dir / "cells" / "hlod.manifest.json", R"({ "cells": [{ "cell": [5, 0], "hlod_mesh": "" }] })");
    write(tmp.dir / "cells" / "cell_5_0.yun.cell.json", R"({ "version": "1.0", "entities": [{ "id": "Tex",
        "components": { "Transform": { "position": [55, 0, 5] }, "MeshRenderer": { "mesh": "tex.gltf" } } }] })");
    const auto scene = tmp.dir / "world.yun.scene.json";
    write(scene, R"({ "version": "1.0", "entities": [
        { "id": "Cam", "components": { "Transform": { "position": [200, 2, 5] }, "Camera": { "primary": true } } },
        { "id": "World", "components": { "Transform": {}, "WorldPartition": { "cells_dir": "cells", "cell_size_m": 10,
          "load_radius_m": 12, "unload_radius_m": 18, "hlod_radius_m": 0, "commit_budget_ms": 1.5 } } }] })");
    EngineRuntime rt;
    double fake_ms = 0.0;
    auto cfg = gpu_config(false);
    cfg.streaming_clock = [&fake_ms] { return fake_ms += 2.0; }; // one unit per budget
    if (!rt.initialize(cfg)) SKIP("Headless Vulkan runtime unavailable");
    REQUIRE(rt.load_scene_file(scene).has_value());
    (void)frame(rt); // the runtime has rendered (editor), then a playtest steps without rendering
    move_camera(rt, 55.0f, 5.0f);
    bool active = false;
    for (int step = 1; step <= 400 && !active; ++step) {
        const auto prev = rt.streaming_stats();
        REQUIRE(rt.step_simulation(1, 1.0f / 60.0f, 1).has_value());
        const auto s = rt.streaming_stats();
        // The first 8 steps may still be one player frame's substeps sharing a budget.
        if (step > 8 && prev.cells_committing > 0u) CHECK(s.commit_units_last_update >= 1u);
        active = s.cells_active == 1u && s.cells_committing == 0u;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(active);
}

TEST_CASE("ECR-G09 streaming 16: a model a loading cell relies on is not evicted before that cell commits",
          "[runtime][streaming][gpu]") {
    TempDir tmp;
    // Y (cell 3) and X (cell 5) share m.gltf. X starts loading while Y keeps m resident, so X's worker
    // skips m; Y unloads before X commits. Evicting m then forced X's commit to reload it on the main
    // thread (glTF read + texture decode inside the frame).
    const auto scene = write_shared_model_world(tmp);
    EngineRuntime rt;
    if (!rt.initialize(gpu_config(false))) SKIP("Headless Vulkan runtime unavailable");
    REQUIRE(rt.load_scene_file(scene).has_value());
    settle(rt);
    const auto base = rt.streaming_stats();
    REQUIRE(base.cells_active == 1u);
    move_camera(rt, 44.0f, 5.0f); // X in range (6 m), Y kept (4 m): X launches with m resident
    (void)frame(rt);
    std::this_thread::sleep_for(std::chrono::milliseconds(300)); // X's worker finishes
    move_camera(rt, 60.0f, 5.0f); // Y leaves (20 m > 18 m) in the update that accepts X
    (void)frame(rt);
    auto s = rt.streaming_stats();
    CHECK(s.pending_destroys == 0u); // m (buffers + textures) was not evicted
    settle(rt);
    s = rt.streaming_stats();
    CHECK(s.cells_active == 1u);
    CHECK(s.resident_models == base.resident_models);
    CHECK(s.resident_textures == base.resident_textures);
    CHECK(s.pending_destroys == 0u);
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("ECR-G09 streaming 17: launch pins are released by an unload mid-load and by a scene reset",
          "[runtime][streaming][gpu]") {
    TempDir tmp;
    const auto scene = write_shared_model_world(tmp);
    EngineRuntime rt;
    if (!rt.initialize(gpu_config(false))) SKIP("Headless Vulkan runtime unavailable");
    REQUIRE(rt.load_scene_file(scene).has_value());
    settle(rt);
    REQUIRE(rt.streaming_stats().resident_models == 1u);

    SECTION("unloading the loading cell and the active one evicts the shared model") {
        move_camera(rt, 44.0f, 5.0f); // X launches pinning m (Y active)
        (void)frame(rt);
        move_camera(rt, 150.0f, 5.0f); // both leave before X commits
        (void)frame(rt);
        settle(rt);
        const auto s = rt.streaming_stats();
        CHECK(s.cells_active == 0u);
        CHECK(s.resident_models == 0u); // no pin left behind on m
    }
    SECTION("reloading the scene while a cell loads drops its pins") {
        move_camera(rt, 44.0f, 5.0f);
        (void)frame(rt);
        REQUIRE(rt.load_scene_file(scene).has_value()); // joins the worker, resets streaming
        CHECK(rt.streaming_stats().resident_models == 0u);
        settle(rt);
        CHECK(rt.streaming_stats().cells_active == 1u);
        CHECK(rt.streaming_stats().resident_models == 1u);
    }
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("ECR-G09 streaming 18: culling streamed draws per pass records fewer draws, renders byte-identically",
          "[runtime][streaming][gpu]") {
    // Same walk twice, culling on and off: the final image of every frame must match byte for byte
    // (cells committing, HLOD proxies switching, shadows of off-screen cells) while the culled run
    // records fewer draws.
    struct Run {
        std::vector<std::vector<yr::u8>> frames;
        yr::u64 draw_calls = 0;
    };
    const auto run = [](bool cull, Run& out) {
        TempDir tmp;
        EngineRuntime rt;
        auto cfg = gpu_config(true);
        cfg.width = 160;
        cfg.height = 90;
        cfg.cull_streamed_draws = cull;
        if (!rt.initialize(cfg)) return false;
        REQUIRE(rt.load_scene_file(write_world(tmp)).has_value());
        // Non-streamed ground under the grid: it receives the cells' and proxies' shadows.
        rt.world().raw().entity("Ground").set(yr::ecs::Transform{.position = {80.0f, -0.6f, 45.0f},
                                                                 .scale = {400.0f, 1.0f, 400.0f}})
            .set(yr::ecs::MeshRenderer{.mesh = "procedural://cube"});
        auto sun = rt.world().raw().entity("Sun");
        sun.set(yr::ecs::Transform{.rotation_euler_deg = {-35.0f, 60.0f, 0.0f}});
        sun.set(yr::ecs::DirectionalLight{});
        auto& cam = rt.world().raw().lookup("Cam").get_mut<yr::ecs::Transform>();
        cam.rotation_euler_deg = {-12.0f, -70.0f, 0.0f}; // looks along the grid: proxies in and out of view
        for (float x = 20.0f; x <= 60.0f; x += 5.0f) {
            rt.world().raw().lookup("Cam").get_mut<yr::ecs::Transform>().position = {x, 6.0f, 40.0f};
            out.draw_calls += frame(rt).draw_calls;
            rt.rhi_device()->wait_idle();
            auto rb = rt.rhi_device()->readback_texture(rt.aov_texture("final_ldr"));
            REQUIRE(rb.has_value());
            out.frames.push_back(std::move(*rb));
        }
        CHECK(rt.rhi_device()->validation_error_count() == 0u);
        return true;
    };
    Run culled, full;
    if (!run(true, culled)) SKIP("Headless Vulkan runtime unavailable");
    REQUIRE(run(false, full));
    REQUIRE(culled.frames.size() == full.frames.size());
    for (std::size_t i = 0; i < culled.frames.size(); ++i) {
        INFO("frame " << i);
        CHECK(culled.frames[i] == full.frames[i]);
    }
    // Not a blank image: the walk really draws cells and proxies.
    const auto& last = full.frames.back();
    CHECK(std::ranges::any_of(last, [&](yr::u8 v) { return v != last.front(); }));
    CHECK(culled.draw_calls < full.draw_calls);
}

TEST_CASE("ECR-G09 streaming 18b: culled off-screen casters still shadow the view, edge meshes still draw",
          "[runtime][streaming][gpu]") {
    // One 100 m cell around a camera at (50, 3, 50) looking down -Z under a low sun that also points
    // down -Z. Streamed: a tall pillar behind the camera (culled by the G-Buffer, its shadow runs
    // across the visible ground), a box straddling the right screen edge, a box off screen left.
    // Each has its own mesh key (fallback sphere), so DrawBatcher cannot merge them.
    const auto write_pillar_world = [](const TempDir& tmp, bool pillar) {
        write(tmp.dir / "cells" / "hlod.manifest.json", R"({ "cells": [{ "cell": [0, 0], "hlod_mesh": "" }] })");
        const auto ent = [](const char* id, const char* pos, const char* scale) {
            return std::string(R"({ "id": ")") + id + R"(", "components": { "Transform": { "position": [)" + pos +
                   R"(], "scale": [)" + scale + R"(] }, "MeshRenderer": { "mesh": ")" + id + R"(.gltf" } } })";
        };
        write(tmp.dir / "cells" / "cell_0_0.yun.cell.json",
              R"({ "version": "1.0", "entities": [)" + (pillar ? ent("pillar", "50, 20, 62", "4, 40, 4") + "," : "") +
                  ent("edge", "70.5, 1, 30", "4, 2, 4") + "," + ent("side", "10, 1, 30", "4, 2, 4") + "] }");
        const auto scene = tmp.dir / "world.yun.scene.json";
        write(scene, R"({ "version": "1.0", "entities": [
            { "id": "Cam", "components": { "Transform": { "position": [50, 3, 50] }, "Camera": { "primary": true } } },
            { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-25, 0, 0] }, "DirectionalLight": {} } },
            { "id": "Ground", "components": { "Transform": { "position": [50, -0.5, 50], "scale": [400, 1, 400] },
              "MeshRenderer": { "mesh": "procedural://cube" } } },
            { "id": "World", "components": { "Transform": {}, "WorldPartition": { "cells_dir": "cells",
              "cell_size_m": 100, "load_radius_m": 150, "unload_radius_m": 200, "hlod_radius_m": 0 } } }] })");
        return scene;
    };
    struct Run {
        std::vector<std::vector<yr::u8>> frames;
        yr::u64 draw_calls = 0;
    };
    const auto run = [&](bool cull, bool pillar, Run& out) {
        TempDir tmp;
        EngineRuntime rt;
        auto cfg = gpu_config(true);
        cfg.width = 160;
        cfg.height = 90;
        cfg.cull_streamed_draws = cull;
        if (!rt.initialize(cfg)) return false;
        REQUIRE(rt.load_scene_file(write_pillar_world(tmp, pillar)).has_value());
        for (int i = 0; i < 6; ++i) {
            move_camera(rt, 49.0f + 0.4f * static_cast<float>(i), 50.0f);
            rt.world().raw().lookup("Cam").get_mut<yr::ecs::Transform>().position[1] = 3.0f;
            out.draw_calls += frame(rt).draw_calls;
            rt.rhi_device()->wait_idle();
            auto rb = rt.rhi_device()->readback_texture(rt.aov_texture("final_ldr"));
            REQUIRE(rb.has_value());
            out.frames.push_back(std::move(*rb));
        }
        CHECK(rt.streaming_stats().cells_active == 1u);
        CHECK(rt.rhi_device()->validation_error_count() == 0u);
        return true;
    };
    Run culled, full, no_pillar;
    if (!run(true, true, culled)) SKIP("Headless Vulkan runtime unavailable");
    REQUIRE(run(false, true, full));
    REQUIRE(run(true, false, no_pillar));
    REQUIRE(culled.frames.size() == full.frames.size());
    for (std::size_t i = 0; i < culled.frames.size(); ++i) {
        INFO("frame " << i);
        CHECK(culled.frames[i] == full.frames[i]);
    }
    // The scene really exercises the cull: the pillar's shadow is on screen although the pillar is
    // not, and the culled run recorded fewer draws.
    CHECK(culled.frames.back() != no_pillar.frames.back());
    CHECK(culled.draw_calls < full.draw_calls);
}
