// ECR-G03/G04 runtime acceptance: glTF COLOR_0 reaches MeshAsset.colors, and a Terrain entity with
// a FoliageField renders GPU-culled foliage (G-Buffer, Hi-Z, CSM, impostor LOD) with wind.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/asset/dds.hpp"
#include "yunreal/asset/image_io.hpp"
#include "yunreal/core/log.hpp"
#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/physics/physics_world.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <spdlog/sinks/callback_sink.h>
#include <spdlog/spdlog.h>

namespace {

struct TempDirGuard {
    std::filesystem::path dir;
    TempDirGuard() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = std::filesystem::temp_directory_path() / ("yr_runtime_foliage_test_" + std::to_string(stamp));
        std::filesystem::create_directories(dir);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

void write_file(const std::filesystem::path& path, std::string_view bytes) {
    std::ofstream out(path, std::ios::out | std::ios::trunc | std::ios::binary);
    REQUIRE(out.is_open());
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

std::string base64(const std::vector<unsigned char>& in) {
    static constexpr char kTable[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (std::size_t i = 0; i < in.size(); i += 3) {
        const unsigned v = (in[i] << 16u) | ((i + 1 < in.size() ? in[i + 1] : 0u) << 8u) | (i + 2 < in.size() ? in[i + 2] : 0u);
        out += kTable[(v >> 18u) & 63u];
        out += kTable[(v >> 12u) & 63u];
        out += i + 1 < in.size() ? kTable[(v >> 6u) & 63u] : '=';
        out += i + 2 < in.size() ? kTable[v & 63u] : '=';
    }
    return out;
}

template <typename T>
void append(std::vector<unsigned char>& buf, const std::vector<T>& values) {
    const auto* p = reinterpret_cast<const unsigned char*>(values.data());
    buf.insert(buf.end(), p, p + values.size() * sizeof(T));
}

/// Two crossed 1 x 2 m quads with COLOR_0: bottom (0, 0, 0.1, 1), top (1, 1, 0.5, 0.5).
/// `uncolored_twin` adds a second primitive over the same geometry without COLOR_0.
void write_plant_gltf(const std::filesystem::path& path, bool uncolored_twin = false,
                      const std::string& normal_map = {}) {
    std::vector<float> pos, nrm, uv, col;
    const auto quad = [&](float ax, float az, float nx, float nz) {
        for (const auto& [s, y] : {std::array{-0.5f, 0.0f}, {0.5f, 0.0f}, {0.5f, 2.0f}, {-0.5f, 2.0f}}) {
            pos.insert(pos.end(), {ax * s, y, az * s});
            nrm.insert(nrm.end(), {nx, 0.0f, nz});
            uv.insert(uv.end(), {s + 0.5f, 1.0f - y * 0.5f});
            col.insert(col.end(), y > 0.0f ? std::initializer_list<float>{1.0f, 1.0f, 0.5f, 0.5f}
                                           : std::initializer_list<float>{0.0f, 0.0f, 0.1f, 1.0f});
        }
    };
    quad(1.0f, 0.0f, 0.0f, 1.0f);
    quad(0.0f, 1.0f, -1.0f, 0.0f);
    const std::vector<unsigned> idx = {0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7};
    std::vector<unsigned char> buf;
    append(buf, pos); // 96
    append(buf, nrm); // 96
    append(buf, uv);  // 64
    append(buf, col); // 128
    append(buf, idx); // 48
    const std::string twin = uncolored_twin ? R"(,{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":4})" : "";
    const std::string material = normal_map.empty() ? "" : R"(,"material":0)";
    const std::string materials =
        normal_map.empty() ? "" : R"("materials":[{"normalTexture":{"index":0},"doubleSided":true}],
"textures":[{"source":0}],"images":[{"uri":")" + normal_map + R"("}],)";
    const std::string json = R"({)" + materials + R"("asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],
"meshes":[{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2,"COLOR_0":3},"indices":4)" + material + "}" + twin + R"(]}],
"buffers":[{"byteLength":)" + std::to_string(buf.size()) + R"(,"uri":"data:application/octet-stream;base64,)" +
                             base64(buf) + R"("}],
"bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":96},{"buffer":0,"byteOffset":96,"byteLength":96},
               {"buffer":0,"byteOffset":192,"byteLength":64},{"buffer":0,"byteOffset":256,"byteLength":128},
               {"buffer":0,"byteOffset":384,"byteLength":48}],
"accessors":[{"bufferView":0,"componentType":5126,"count":8,"type":"VEC3","min":[-0.5,0,-0.5],"max":[0.5,2,0.5]},
             {"bufferView":1,"componentType":5126,"count":8,"type":"VEC3"},
             {"bufferView":2,"componentType":5126,"count":8,"type":"VEC2"},
             {"bufferView":3,"componentType":5126,"count":8,"type":"VEC4"},
             {"bufferView":4,"componentType":5125,"count":12,"type":"SCALAR"}]})";
    write_file(path, json);
}

bool has_pass(const std::vector<yr::ai_bridge::PassTimingReport>& passes, std::string_view prefix) {
    return std::any_of(passes.begin(), passes.end(), [&](const auto& p) { return p.pass_name.starts_with(prefix); });
}

} // namespace

TEST_CASE("Mesh loader packs glTF COLOR_0 into MeshAsset.colors", "[runtime][foliage][asset]") {
    TempDirGuard tmp;
    write_plant_gltf(tmp.dir / "plant.gltf");
    auto scene = yr::asset::load_gltf_scene((tmp.dir / "plant.gltf").string());
    REQUIRE(scene.has_value());
    REQUIRE(scene->meshes.size() == 1u);
    const auto& m = scene->meshes[0];
    REQUIRE(m.colors.size() == m.vertices.size());
    for (std::size_t i = 0; i < m.vertices.size(); ++i) {
        const yr::u32 c = m.colors[i];
        const auto ch = [&](unsigned s) { return static_cast<int>((c >> s) & 0xFFu); };
        INFO("vertex " << i << " y " << m.vertices[i].position[1] << " color " << std::hex << c);
        if (m.vertices[i].position[1] > 1.0f) {
            CHECK((ch(0) == 255 && ch(8) == 255 && std::abs(ch(16) - 128) <= 1 && std::abs(ch(24) - 128) <= 1));
        } else {
            CHECK((ch(0) == 0 && ch(8) == 0 && std::abs(ch(16) - 26) <= 1 && ch(24) == 255));
        }
    }
}

TEST_CASE("Mesh loader gives primitives without COLOR_0 neutral wind weights", "[runtime][foliage][asset]") {
    TempDirGuard tmp;
    write_plant_gltf(tmp.dir / "plant.gltf", true);
    auto scene = yr::asset::load_gltf_scene((tmp.dir / "plant.gltf").string());
    REQUIRE(scene.has_value());
    REQUIRE(scene->meshes.size() == 1u);
    const auto& m = scene->meshes[0];
    REQUIRE(m.colors.size() == m.vertices.size());
    // The twin's vertices match the colored ones in every attribute but color: they must survive
    // the remap as their own vertices with zero flutter/jitter/phase and thickness 1 (not white).
    CHECK(std::count(m.colors.begin(), m.colors.end(), 0xFF000000u) == 8);
    CHECK(std::count(m.colors.begin(), m.colors.end(), 0xFFFFFFFFu) == 0);
}

TEST_CASE("Runtime: a Terrain FoliageField renders GPU-driven foliage with wind", "[runtime][foliage][gpu]") {
    TempDirGuard tmp;
    write_plant_gltf(tmp.dir / "plant.gltf");
    // Flat 129 x 129 heightmap (all zero).
    write_file(tmp.dir / "height.r16", std::string(129u * 129u * 2u, '\0'));
    write_file(tmp.dir / "scene.yun.scene.json", R"({
  "version": "1.0",
  "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 6, 30], "rotation_euler_deg": [-10, 0, 0] },
        "Camera": { "fov_deg": 60.0, "far_plane": 1000.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-40, 30, 0] },
        "DirectionalLight": { "intensity_lux": 80000.0, "cast_shadows": true } } },
    { "id": "Weather", "components": { "WindSettings": { "strength": 1.5 } } },
    { "id": "Ground", "components": { "Transform": { "position": [-64, 0, -64] },
      "Terrain": { "heightmap": "height.r16", "heightmap_width": 129, "heightmap_height": 129,
                   "sample_spacing_m": 1.0, "height_scale": 1.0, "layers": [ {} ] },
      "FoliageField": { "seed": 3, "species": [ { "mesh": "plant.gltf", "density_per_m2": 0.3,
                        "lod1_distance_m": 20.0, "impostor_distance_m": 40.0, "min_height_m": -1.0 } ] } } }
  ]
})");
    yr::runtime::EngineRuntime rt;
    if (auto init = rt.initialize({.headless = true,
                                   .enable_validation = true,
                                   .enable_rhi = true,
                                   .enable_physics = false,
                                   .enable_audio = false,
                                   .enable_animation = false,
                                   .enable_scripts = false,
                                   .enable_particles = false,
                                   .enable_hot_reload = false,
                                   .width = 160,
                                   .height = 96});
        !init) {
        SKIP("Headless Vulkan runtime unavailable: " << yr::describe(init.error()));
    }
    REQUIRE(rt.load_scene_file(tmp.dir / "scene.yun.scene.json").has_value());
    const auto report = rt.profile_frame(2);
    REQUIRE(report.has_value());
    for (const char* pass : {"foliage_cull", "foliage_gbuffer", "foliage_hiz_build", "foliage_cull_late",
                             "foliage_gbuffer_late", "foliage_cull_shadow", "foliage_shadow_"}) {
        INFO(pass);
        CHECK(has_pass(report->passes, pass));
    }
    CHECK(report->validation_errors == 0u);

    // ECR-G03 counters reach frame_report once a readback completed (non-blocking, a few frames).
    auto counted = report;
    for (int i = 0; i < 8 && !counted->foliage.valid; ++i) {
        counted = rt.profile_frame(1);
        REQUIRE(counted.has_value());
    }
    const auto& f = counted->foliage;
    REQUIRE(f.valid);
    CHECK(f.total_instances > 0u);
    CHECK(f.visible_instances > 0u);
    CHECK(f.culled_instances == f.total_instances - f.visible_instances);
    CHECK(f.draw_calls > 0u);
    CHECK(f.shadow_draw_calls > 0u);

    // Hiding the field removes every foliage pass.
    rt.world().raw().lookup("Ground").get_mut<yr::ecs::FoliageField>().visible = false;
    const auto hidden = rt.profile_frame(1);
    REQUIRE(hidden.has_value());
    CHECK_FALSE(has_pass(hidden->passes, "foliage_"));
    CHECK_FALSE(hidden->foliage.valid);
    CHECK(hidden->validation_errors == 0u);
}

TEST_CASE("Runtime: a scene transition builds terrain, foliage and collider like a direct load",
          "[runtime][foliage][terrain][world_stream][gpu]") {
    TempDirGuard tmp;
    write_plant_gltf(tmp.dir / "plant.gltf");
    std::string heights; // a ramp along x: 0 .. 0.5 of height_scale
    for (unsigned i = 0; i < 129u * 129u; ++i) {
        const unsigned h = (i % 129u) * 256u;
        heights += static_cast<char>(h & 0xFFu);
        heights += static_cast<char>(h >> 8u);
    }
    write_file(tmp.dir / "height.r16", heights);
    write_file(tmp.dir / "empty.yun.scene.json", R"({ "version": "1.0", "entities": [
    { "id": "Cam", "components": { "Transform": {}, "Camera": { "primary": true } } } ] })");
    write_file(tmp.dir / "scene.yun.scene.json", R"({ "version": "1.0", "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 12, 30], "rotation_euler_deg": [-10, 0, 0] },
        "Camera": { "fov_deg": 60.0, "far_plane": 1000.0, "primary": true } } },
    { "id": "Ground", "components": { "Transform": { "position": [-64, 0, -64] },
      "Terrain": { "heightmap": "height.r16", "heightmap_width": 129, "heightmap_height": 129,
                   "sample_spacing_m": 1.0, "height_scale": 10.0, "layers": [ {} ] },
      "FoliageField": { "seed": 3, "species": [ { "mesh": "plant.gltf", "density_per_m2": 0.3,
                        "impostor_distance_m": 40.0, "min_height_m": -1.0 } ] } } } ] })");
    struct Seen {
        yr::u32 instances = 0;
        std::vector<yr::f32> ground;
    };
    const auto look = [&](bool transition, Seen& out) {
        yr::runtime::EngineRuntime rt;
        if (!rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true, .enable_physics = true,
                            .enable_audio = false, .enable_animation = false, .enable_scripts = false,
                            .enable_particles = false, .enable_hot_reload = false, .width = 160, .height = 96})) {
            return false;
        }
        if (transition) {
            REQUIRE(rt.load_scene_file(tmp.dir / "empty.yun.scene.json").has_value());
            REQUIRE(rt.render_frame().has_value());
            REQUIRE(rt.begin_scene_transition({.scene_path = (tmp.dir / "scene.yun.scene.json").string(),
                                               .cover = yr::world_stream::CoverMode::Fade, .fade_s = 0.0f})
                        .has_value());
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
            while (rt.scene_transition().active && std::chrono::steady_clock::now() < deadline) {
                REQUIRE(rt.render_frame().has_value());
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            REQUIRE(rt.scene_transition().phase == yr::world_stream::TransitionPhase::Completed);
        } else {
            REQUIRE(rt.load_scene_file(tmp.dir / "scene.yun.scene.json").has_value());
        }
        auto r = rt.profile_frame(2);
        for (int i = 0; i < 8 && r && !r->foliage.valid; ++i) r = rt.profile_frame(1);
        REQUIRE(r.has_value());
        CHECK(r->validation_errors == 0u);
        out.instances = r->foliage.total_instances;
        const auto* pw = rt.physics_world();
        REQUIRE(pw != nullptr);
        for (float x = -60.0f; x < 60.0f; x += 7.3f) {
            const auto hit = pw->raycast(yr::Vec3(x, 100.0f, 0.4f * x), yr::Vec3(0.0f, -1.0f, 0.0f), 300.0f);
            REQUIRE(hit.has_value());
            out.ground.push_back(hit->point.y);
        }
        return true;
    };
    Seen direct, streamed;
    if (!look(false, direct)) SKIP("Headless Vulkan runtime unavailable");
    REQUIRE(look(true, streamed));
    CHECK(direct.instances > 0u);
    CHECK(streamed.instances == direct.instances);
    CHECK(streamed.ground == direct.ground);
}

TEST_CASE("Runtime: FoliageField placements from scene JSON and scene.patch", "[runtime][foliage][gpu][placements]") {
    TempDirGuard tmp;
    write_plant_gltf(tmp.dir / "plant.gltf");
    write_file(tmp.dir / "height.r16", std::string(129u * 129u * 2u, '\0'));
    write_file(tmp.dir / "scene.yun.scene.json", R"({
  "version": "1.0",
  "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 6, 30], "rotation_euler_deg": [-10, 0, 0] },
        "Camera": { "fov_deg": 60.0, "far_plane": 1000.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-40, 30, 0] },
        "DirectionalLight": { "intensity_lux": 80000.0, "cast_shadows": false } } },
    { "id": "Ground", "components": { "Transform": { "position": [-64, 0, -64] },
      "Terrain": { "heightmap": "height.r16", "heightmap_width": 129, "heightmap_height": 129,
                   "sample_spacing_m": 1.0, "height_scale": 1.0, "layers": [ {} ] },
      "FoliageField": { "species": [ { "mesh": "plant.gltf", "density_per_m2": 0.0, "impostor_distance_m": 0.0,
                        "placements": [ { "position": [60, 0, 80], "yaw_deg": 30, "scale": 2.0 },
                                        { "position": [64, 0, 84] }, { "position": [68, 0.5, 80], "scale": 0.7 } ] } ] } } }
  ]
})");
    yr::runtime::EngineRuntime rt;
    if (auto init = rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true,
                                   .enable_physics = false, .enable_audio = false, .enable_animation = false,
                                   .enable_scripts = false, .enable_particles = false, .enable_hot_reload = false,
                                   .width = 160, .height = 96});
        !init) {
        SKIP("Headless Vulkan runtime unavailable: " << yr::describe(init.error()));
    }
    REQUIRE(rt.load_scene_file(tmp.dir / "scene.yun.scene.json").has_value());
    const auto total = [&]() -> yr::u32 {
        for (int i = 0; i < 10; ++i) {
            auto r = rt.profile_frame(1);
            REQUIRE(r.has_value());
            CHECK(r->validation_errors == 0u);
            if (r->foliage.valid) return r->foliage.total_instances;
        }
        return 0u;
    };
    CHECK(total() == 3u);
    // MCP scene.patch (patch_scene_atomic) appends a fourth placement: the field is rebuilt with it.
    REQUIRE(rt.patch_scene_atomic(
                  R"([{"op":"add","path":"/entities/2/components/FoliageField/species/0/placements/-",)"
                  R"("value":{"position":[56,0,80],"yaw_deg":-45,"scale":1.2}}])")
                .has_value());
    CHECK(total() == 4u);
    const auto& field = rt.world().raw().lookup("Ground").get<yr::ecs::FoliageField>();
    REQUIRE(field.species[0].placements.size() == 4u);
    CHECK(field.species[0].placements[3].yaw_deg == -45.0f);
}

TEST_CASE("Runtime: FoliageField placement masks and holes gate the scatter", "[runtime][foliage][gpu][mask]") {
    TempDirGuard tmp;
    write_plant_gltf(tmp.dir / "plant.gltf");
    write_file(tmp.dir / "height.r16", std::string(129u * 129u * 2u, '\0'));
    // 16 x 16 RGBA8 images over the 128 m terrain (pixel (0, 0) = local (0, 0), rows along +Z).
    const auto png = [&](const char* name, auto red) {
        yr::asset::ImageRgba8 img{.width = 16, .height = 16};
        img.pixels.assign(16u * 16u * 4u, 0u);
        for (yr::u32 y = 0; y < 16u; ++y) {
            for (yr::u32 x = 0; x < 16u; ++x) img.pixels[(y * 16u + x) * 4u] = red(x, y);
        }
        REQUIRE(yr::asset::write_png_rgba8((tmp.dir / name).string(), img).has_value());
    };
    png("splat.png", [](yr::u32, yr::u32) { return yr::u8{255}; });                          // layer 0 everywhere
    png("mask_full.png", [](yr::u32, yr::u32) { return yr::u8{255}; });                      // same as the splat
    png("mask_east.png", [](yr::u32 x, yr::u32) { return static_cast<yr::u8>(x >= 8u ? 255 : 0); });      // east half only
    write_file(tmp.dir / "scene.yun.scene.json", R"({
  "version": "1.0",
  "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 200, 0], "rotation_euler_deg": [-90, 0, 0] },
        "Camera": { "fov_deg": 60.0, "far_plane": 1000.0, "primary": true } } },
    { "id": "Ground", "components": { "Transform": { "position": [-64, 0, -64] },
      "Terrain": { "heightmap": "height.r16", "heightmap_width": 129, "heightmap_height": 129,
                   "sample_spacing_m": 1.0, "height_scale": 1.0, "layers": [ {} ], "splatmaps": [ "splat.png" ],
                   "holes": [ { "min": [0, 0], "max": [64, 64] } ] },
      "FoliageField": { "seed": 3, "species": [ { "mesh": "plant.gltf", "density_per_m2": 0.3, "cast_shadows": false,
                        "impostor_distance_m": 0.0, "min_height_m": -1.0, "splat_layer": 0 } ] } } }
  ]
})");
    struct LogCapture {
        std::vector<std::string> lines;
        std::shared_ptr<spdlog::logger> logger = yr::get_logger();
        std::shared_ptr<spdlog::sinks::callback_sink_st> sink = std::make_shared<spdlog::sinks::callback_sink_st>(
            [this](const spdlog::details::log_msg& msg) { lines.emplace_back(msg.payload.data(), msg.payload.size()); });
        LogCapture() { logger->sinks().push_back(sink); }
        ~LogCapture() { std::erase(logger->sinks(), sink); }
        LogCapture(const LogCapture&) = delete;
        LogCapture& operator=(const LogCapture&) = delete;
        [[nodiscard]] std::size_t count(std::string_view needle) const {
            return static_cast<std::size_t>(
                std::count_if(lines.begin(), lines.end(), [&](const std::string& l) { return l.find(needle) != std::string::npos; }));
        }
    } log;
    yr::runtime::EngineRuntime rt;
    if (auto init = rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true,
                                   .enable_physics = false, .enable_audio = false, .enable_animation = false,
                                   .enable_scripts = false, .enable_particles = false, .enable_hot_reload = false,
                                   .width = 96, .height = 64});
        !init) {
        SKIP("Headless Vulkan runtime unavailable: " << yr::describe(init.error()));
    }
    REQUIRE(rt.load_scene_file(tmp.dir / "scene.yun.scene.json").has_value());
    // Scattered instance count once the (non-blocking) counter readback of the current field landed.
    const auto total = [&] {
        yr::u32 n = 0;
        for (int i = 0; i < 8; ++i) {
            const auto r = rt.profile_frame(1);
            REQUIRE(r.has_value());
            CHECK(r->validation_errors == 0u);
            if (r->foliage.valid) n = r->foliage.total_instances;
        }
        return n;
    };
    auto field = [&]() -> yr::ecs::FoliageField& { return rt.world().raw().lookup("Ground").get_mut<yr::ecs::FoliageField>(); };
    const yr::u32 base = total(); // splat rule, holes ignored (default)
    REQUIRE(base > 1000u);
    field().placement_masks = {"mask_full.png"};
    CHECK(total() == base); // a mask equal to the splat places exactly the same instances
    field().placement_masks = {"mask_east.png"};
    const yr::u32 east = total();
    CHECK(std::abs(static_cast<double>(east) / base - 0.5) < 0.05);
    field().placement_masks.clear();
    field().respect_holes = true; // hole = the south-west quarter
    const yr::u32 holed = total();
    CHECK(std::abs(static_cast<double>(holed) / base - 0.75) < 0.05);
    field().respect_holes = false;
    CHECK(total() == base);

    // Same path, new content: the content stamp (re-checked at most once per second) re-scatters.
    field().placement_masks = {"mask_east.png"};
    CHECK(total() == east);
    std::this_thread::sleep_for(std::chrono::milliseconds(1100)); // a new mtime and the throttle passed
    png("mask_east.png", [](yr::u32, yr::u32) { return yr::u8{255}; });
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    CHECK(total() == base);

    // A channel past the given masks (one mask, layer 5): warned, that species is not placed.
    field().placement_masks = {"mask_full.png"};
    field().species[0].splat_layer = 5;
    CHECK(total() == 0u);
    CHECK(log.count("splat_layer 5 needs mask channel 5 but placement_masks has 4") == 1u);
    field().species[0].splat_layer = 0;
    CHECK(total() == base);

    // A missing mask file or a third mask: warned, no foliage at all.
    const auto no_foliage = [&] {
        for (int i = 0; i < 3; ++i) {
            const auto r = rt.profile_frame(1);
            REQUIRE(r.has_value());
            CHECK_FALSE(has_pass(r->passes, "foliage_"));
            CHECK(r->validation_errors == 0u);
        }
    };
    field().placement_masks = {"missing.png"};
    no_foliage();
    CHECK(log.count("Foliage not rendered") == 1u);
    field().placement_masks = {"mask_full.png", "mask_full.png", "mask_full.png"};
    no_foliage();
    CHECK(log.count("at most 2 placement masks") == 1u);
    field().placement_masks = {"mask_full.png"};
    CHECK(total() == base);
}

TEST_CASE("Runtime: impostor-only far cascades and a smaller shadow map keep the foliage shadow",
          "[runtime][foliage][gpu][shadow]") {
    TempDirGuard tmp;
    write_plant_gltf(tmp.dir / "plant.gltf");
    write_file(tmp.dir / "height.r16", std::string(129u * 129u * 2u, '\0'));
    // Dense 2 m plants around a camera looking down at the ground, low sun: every cascade has casters.
    write_file(tmp.dir / "scene.yun.scene.json", R"({
  "version": "1.0",
  "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 8, 12], "rotation_euler_deg": [-35, 0, 0] },
        "Camera": { "fov_deg": 60.0, "far_plane": 1000.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-35, 60, 0] },
        "DirectionalLight": { "intensity_lux": 80000.0, "cast_shadows": true, "shadow_max_distance": 60.0 } } },
    { "id": "Ground", "components": { "Transform": { "position": [-64, 0, -64] },
      "Terrain": { "heightmap": "height.r16", "heightmap_width": 129, "heightmap_height": 129,
                   "sample_spacing_m": 1.0, "height_scale": 1.0, "layers": [ {} ] },
      "FoliageField": { "seed": 5, "species": [ { "mesh": "plant.gltf", "density_per_m2": 0.25,
                        "lod1_distance_m": 10.0, "impostor_distance_m": 25.0, "min_height_m": -1.0 } ] } } }
  ]
})");
    yr::runtime::EngineRuntime rt;
    if (auto init = rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true,
                                   .enable_physics = false, .enable_audio = false, .enable_animation = false,
                                   .enable_scripts = false, .enable_particles = false, .enable_hot_reload = false,
                                   .width = 160, .height = 96});
        !init) {
        SKIP("Headless Vulkan runtime unavailable: " << yr::describe(init.error()));
    }
    REQUIRE(rt.load_scene_file(tmp.dir / "scene.yun.scene.json").has_value());
    auto field = [&]() -> yr::ecs::FoliageField& { return rt.world().raw().lookup("Ground").get_mut<yr::ecs::FoliageField>(); };
    auto sun = [&]() -> yr::ecs::DirectionalLight& { return rt.world().raw().lookup("Sun").get_mut<yr::ecs::DirectionalLight>(); };
    // Mean lit luminance of the lower half (the ground under the plants) and the shadow draw count.
    struct Shot {
        double ground = 0.0;
        yr::u32 shadow_draws = 0;
    };
    int shot_index = 0;
    const auto shoot = [&]() -> Shot {
        Shot out;
        for (int i = 0; i < 8; ++i) {
            const auto r = rt.profile_frame(1);
            REQUIRE(r.has_value());
            CHECK(r->validation_errors == 0u);
            if (r->foliage.valid) out.shadow_draws = r->foliage.shadow_draw_calls;
        }
        const auto dir = tmp.dir / ("shot" + std::to_string(shot_index++));
        REQUIRE(rt.capture_aov({.width = 160, .height = 96, .aovs = {"lit"}, .output_dir = dir.string(), .frames = 8})
                    .has_value());
        const auto img = yr::asset::load_image_rgba8((dir / "lit.png").string());
        REQUIRE(img.has_value());
        double sum = 0.0;
        for (yr::u32 y = img->height / 2u; y < img->height; ++y) {
            for (yr::u32 x = 0; x < img->width; ++x) {
                const auto* p = &img->pixels[(static_cast<std::size_t>(y) * img->width + x) * 4u];
                sum += 0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2];
            }
        }
        out.ground = sum / (static_cast<double>(img->width) * (img->height - img->height / 2u));
        return out;
    };
    const Shot mesh = shoot(); // default: LOD1 mesh casters in all 4 cascades
    field().species[0].cast_shadows = false;
    const Shot unshadowed = shoot();
    field().species[0].cast_shadows = true;
    REQUIRE(unshadowed.ground > mesh.ground + 2.0); // the plants' shadow is visible at all
    const double mesh_dark = unshadowed.ground - mesh.ground;

    // Impostor casters from cascade 1 on, then in every cascade: fewer draws, about the same shadow.
    field().shadow_mesh_cascades = 1u;
    const Shot one = shoot();
    field().shadow_mesh_cascades = 0u;
    const Shot none = shoot();
    CHECK(one.shadow_draws == 2u + 3u);  // cascade 0: mesh + impostor, cascades 1-3: impostor only
    CHECK(none.shadow_draws == 4u);      // impostor only
    CHECK(mesh.shadow_draws == 8u);
    CHECK(std::abs((unshadowed.ground - one.ground) / mesh_dark - 1.0) < 0.25);
    CHECK(std::abs((unshadowed.ground - none.ground) / mesh_dark - 1.0) < 0.25);

    // A 1024 shadow map (scene override of the graph's 2048): same shadow within the softer edge.
    field().shadow_mesh_cascades = 4u;
    sun().shadow_resolution = 1024u;
    const Shot small = shoot();
    CHECK(small.shadow_draws == 8u);
    CHECK(std::abs((unshadowed.ground - small.ground) / mesh_dark - 1.0) < 0.25);
}

TEST_CASE("Runtime: a FoliageField density cut by max_instances is warned and reported", "[runtime][foliage][gpu][budget]") {
    TempDirGuard tmp;
    write_plant_gltf(tmp.dir / "plant.gltf");
    write_file(tmp.dir / "height.r16", std::string(129u * 129u * 2u, '\0'));
    // 128 x 128 m flat terrain: 0.5/m^2 asks for ~8200 plants, max_instances keeps 1000 (the scatter
    // grid itself is coarsened to 4 x 1000 cells first).
    const auto scene = [&](yr::u32 max_instances) {
        write_file(tmp.dir / "scene.yun.scene.json", R"({
  "version": "1.0",
  "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 200, 0], "rotation_euler_deg": [-90, 0, 0] },
        "Camera": { "fov_deg": 60.0, "far_plane": 1000.0, "primary": true } } },
    { "id": "Ground", "components": { "Transform": { "position": [-64, 0, -64] },
      "Terrain": { "heightmap": "height.r16", "heightmap_width": 129, "heightmap_height": 129,
                   "sample_spacing_m": 1.0, "height_scale": 1.0, "layers": [ {} ] },
      "FoliageField": { "seed": 3, "max_instances": )" + std::to_string(max_instances) + R"(,
                        "species": [ { "mesh": "plant.gltf", "density_per_m2": 0.5, "cast_shadows": false,
                                       "impostor_distance_m": 0.0, "min_height_m": -1.0 } ] } } }
  ]
})");
    };
    struct LogCapture {
        std::vector<std::string> lines;
        std::shared_ptr<spdlog::logger> logger = yr::get_logger();
        std::shared_ptr<spdlog::sinks::callback_sink_st> sink = std::make_shared<spdlog::sinks::callback_sink_st>(
            [this](const spdlog::details::log_msg& msg) { lines.emplace_back(msg.payload.data(), msg.payload.size()); });
        LogCapture() { logger->sinks().push_back(sink); }
        ~LogCapture() { std::erase(logger->sinks(), sink); }
        LogCapture(const LogCapture&) = delete;
        LogCapture& operator=(const LogCapture&) = delete;
        [[nodiscard]] std::size_t count(std::string_view needle) const {
            return static_cast<std::size_t>(
                std::count_if(lines.begin(), lines.end(), [&](const std::string& l) { return l.find(needle) != std::string::npos; }));
        }
    } log;
    yr::runtime::EngineRuntime rt;
    if (auto init = rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true,
                                   .enable_physics = false, .enable_audio = false, .enable_animation = false,
                                   .enable_scripts = false, .enable_particles = false, .enable_hot_reload = false,
                                   .width = 96, .height = 64});
        !init) {
        SKIP("Headless Vulkan runtime unavailable: " << yr::describe(init.error()));
    }
    const auto report = [&] {
        yr::ai_bridge::FoliageFrameReport f{};
        for (int i = 0; i < 8; ++i) {
            const auto r = rt.profile_frame(1);
            REQUIRE(r.has_value());
            CHECK(r->validation_errors == 0u);
            if (r->foliage.valid) f = r->foliage;
        }
        return f;
    };
    scene(1000u);
    REQUIRE(rt.load_scene_file(tmp.dir / "scene.yun.scene.json").has_value());
    const auto cut = report();
    REQUIRE(cut.valid);
    CHECK(cut.total_instances == 1000u);
    // Warned once per build, naming the species, the kept share and the fix.
    CHECK(log.count("FoliageField species 0 (plant.gltf): density_per_m2 0.5 cut to 12% by max_instances 1000") == 1u);
    CHECK(log.count("raise max_instances or lower density_per_m2") == 1u);
    CHECK(cut.density_cut_species == 1u);
    CHECK(cut.min_density_kept > 0.10f);
    CHECK(cut.min_density_kept < 0.14f);

    // Enough budget: same field, nothing cut, nothing warned.
    scene(500000u);
    REQUIRE(rt.load_scene_file(tmp.dir / "scene.yun.scene.json").has_value());
    const auto full = report();
    REQUIRE(full.valid);
    CHECK(full.total_instances > 8000u);
    CHECK(full.density_cut_species == 0u);
    CHECK(full.min_density_kept == 1.0f);
    CHECK(log.count("cut to") == 1u);
}

TEST_CASE("Runtime: foliage BC5 normal maps shade like their RGB source", "[runtime][foliage][gpu][normal]") {
    TempDirGuard tmp;
    yr::asset::ImageRgba8 img{.width = 16, .height = 16};
    for (int i = 0; i < 16 * 16; ++i) img.pixels.insert(img.pixels.end(), {200, 100, 229, 255}); // unit normal
    REQUIRE(yr::asset::write_png_rgba8((tmp.dir / "n.png").string(), img).has_value());
    const auto dds = yr::asset::write_dds(yr::asset::compress_bc(img, yr::asset::BcFormat::BC5Unorm));
    write_file(tmp.dir / "n.dds", std::string_view(reinterpret_cast<const char*>(dds.data()), dds.size()));
    write_file(tmp.dir / "height.r16", std::string(129u * 129u * 2u, '\0'));

    const auto render = [&](const std::string& ext) {
        write_plant_gltf(tmp.dir / ("plant_" + ext + ".gltf"), false, "n." + ext);
        write_file(tmp.dir / (ext + ".yun.scene.json"), R"({ "version": "1.0", "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 3, 8], "rotation_euler_deg": [-15, 0, 0] },
        "Camera": { "fov_deg": 60.0, "far_plane": 1000.0, "primary": true },
        "PostProcessVolume": { "taa_enabled": false, "auto_exposure_enabled": false } } },
    { "id": "Ground", "components": { "Transform": { "position": [-64, 0, -64] },
      "Terrain": { "heightmap": "height.r16", "heightmap_width": 129, "heightmap_height": 129,
                   "sample_spacing_m": 1.0, "height_scale": 1.0, "layers": [ {} ] },
      "FoliageField": { "seed": 3, "species": [ { "mesh": "plant_)" + ext + R"(.gltf", "density_per_m2": 0.3,
                        "impostor_distance_m": 0.0, "min_height_m": -1.0 } ] } } } ] })");
        yr::runtime::EngineRuntime rt;
        if (!rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true,
                            .enable_physics = false, .enable_audio = false, .enable_animation = false,
                            .enable_scripts = false, .enable_particles = false, .enable_hot_reload = false,
                            .width = 160, .height = 96})) {
            SKIP("Headless Vulkan runtime unavailable");
        }
        REQUIRE(rt.load_scene_file(tmp.dir / (ext + ".yun.scene.json")).has_value());
        for (int i = 0; i < 3; ++i) REQUIRE(rt.render_frame().has_value());
        rt.rhi_device()->wait_idle();
        const auto normal = rt.rhi_device()->readback_texture(rt.aov_texture("normal"));
        REQUIRE(normal.has_value());
        CHECK(rt.rhi_device()->validation_error_count() == 0u);
        rt.shutdown();
        return *normal;
    };
    const auto png = render("png");
    const auto bc = render("dds");
    REQUIRE(png.size() == bc.size());
    // RGBA16F: compare high bytes (sign, exponent, top mantissa bits) allowing one step.
    std::size_t differing = 0;
    for (std::size_t i = 1; i < png.size(); i += 2) differing += std::abs(png[i] - bc[i]) > 1 ? 1u : 0u;
    WARN("foliage normal AOV channels differing between RGB and BC5: " << differing);
    CHECK(differing < png.size() / 2000u);
}

TEST_CASE("Runtime: a camera-only scene.patch re-uploads no GPU asset", "[runtime][foliage][gpu][patch]") {
    TempDirGuard tmp;
    write_plant_gltf(tmp.dir / "plant.gltf");
    write_file(tmp.dir / "height.r16", std::string(129u * 129u * 2u, '\0'));
    write_file(tmp.dir / "scene.yun.scene.json", R"({
  "version": "1.0",
  "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 6, 30], "rotation_euler_deg": [-10, 0, 0] },
        "Camera": { "fov_deg": 60.0, "far_plane": 1000.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-40, 30, 0] },
        "DirectionalLight": { "intensity_lux": 80000.0, "cast_shadows": true } } },
    { "id": "Prop", "components": { "Transform": { "position": [2, 0, 10] }, "MeshRenderer": { "mesh": "plant.gltf" } } },
    { "id": "Ground", "components": { "Transform": { "position": [-64, 0, -64] },
      "Terrain": { "heightmap": "height.r16", "heightmap_width": 129, "heightmap_height": 129,
                   "sample_spacing_m": 1.0, "height_scale": 1.0, "layers": [ {} ] },
      "FoliageField": { "seed": 3, "species": [ { "mesh": "plant.gltf", "density_per_m2": 0.3,
                        "lod1_distance_m": 20.0, "impostor_distance_m": 40.0, "min_height_m": -1.0 } ] } } }
  ]
})");
    yr::runtime::EngineRuntime rt;
    if (auto init = rt.initialize({.headless = true,
                                   .enable_validation = true,
                                   .enable_rhi = true,
                                   .enable_physics = false,
                                   .enable_audio = false,
                                   .enable_animation = false,
                                   .enable_scripts = false,
                                   .enable_particles = false,
                                   .enable_hot_reload = false,
                                   .width = 160,
                                   .height = 96});
        !init) {
        SKIP("Headless Vulkan runtime unavailable: " << yr::describe(init.error()));
    }
    REQUIRE(rt.load_scene_file(tmp.dir / "scene.yun.scene.json").has_value());
    const auto first = rt.render_frame();
    REQUIRE(first.has_value());
    CHECK(first->model_uploads >= 1u);
    CHECK(first->terrain_builds == 1u);
    CHECK(first->foliage_builds == 1u);
    const auto settled = rt.render_frame();
    REQUIRE(settled.has_value());
    CHECK(settled->model_uploads == 0u);
    CHECK(settled->terrain_builds == 0u);
    CHECK(settled->foliage_builds == 0u);

    // scene.patch recreates every user entity (new flecs ids); only the camera moved, so no GPU
    // asset may be rebuilt or uploaded again.
    REQUIRE(rt.patch_scene_atomic(R"([{"op":"replace","path":"/entities/0/components/Transform/position","value":[4,8,26]}])")
                .has_value());
    const auto moved = rt.render_frame();
    REQUIRE(moved.has_value());
    CHECK(moved->model_uploads == 0u);
    CHECK(moved->terrain_builds == 0u);
    CHECK(moved->foliage_builds == 0u);
    CHECK(moved->terrain_texture_bytes == settled->terrain_texture_bytes);
    CHECK(moved->validation_errors == 0u);
    const auto view = rt.camera_view();
    REQUIRE(view.valid);
    CHECK(std::abs(view.position[0] - 4.0f) < 1e-3f);
    CHECK(std::abs(view.position[1] - 8.0f) < 1e-3f);
    CHECK(std::abs(view.position[2] - 26.0f) < 1e-3f);

    // A patch that does change a Terrain input still rebuilds it.
    REQUIRE(rt.patch_scene_atomic(R"([{"op":"replace","path":"/entities/3/components/Terrain/height_scale","value":2.0}])")
                .has_value());
    const auto rescaled = rt.render_frame();
    REQUIRE(rescaled.has_value());
    CHECK(rescaled->terrain_builds == 1u);
    CHECK(rescaled->foliage_builds == 1u);
}

// Manual measurement (hidden): YR_PATCH_BENCH_SCENE=<scene.yun.scene.json> and
// YR_PATCH_BENCH_CAMERA=<entity array index of its camera>. Prints, per camera-only patch, the
// patch call time, the next frame's time and its GPU asset upload / rebuild counts.
TEST_CASE("Bench: camera-only scene.patch latency on a real scene", "[.][bench][patch]") {
    const char* scene = std::getenv("YR_PATCH_BENCH_SCENE");
    const char* camera = std::getenv("YR_PATCH_BENCH_CAMERA");
    if (scene == nullptr || camera == nullptr) {
        SKIP("YR_PATCH_BENCH_SCENE / YR_PATCH_BENCH_CAMERA not set");
    }
    yr::runtime::EngineRuntime rt;
    if (auto init = rt.initialize({.headless = true, .enable_validation = false, .enable_rhi = true,
                                   .enable_audio = false, .enable_scripts = false, .enable_hot_reload = false,
                                   .width = 1280, .height = 720});
        !init) {
        SKIP("Headless Vulkan runtime unavailable: " << yr::describe(init.error()));
    }
    using Clock = std::chrono::steady_clock;
    const auto ms = [](Clock::duration d) { return std::chrono::duration<double, std::milli>(d).count(); };
    const auto t_load = Clock::now();
    const auto loaded = rt.load_scene_file(std::filesystem::path(scene));
    if (!loaded) FAIL("load_scene_file: " << yr::describe(loaded.error()));
    for (int i = 0; i < 4; ++i) REQUIRE(rt.render_frame().has_value());
    std::printf("[bench] load + 4 frames: %.1f ms\n", ms(Clock::now() - t_load));
    for (int i = 0; i < 3; ++i) {
        const auto t = Clock::now();
        REQUIRE(rt.render_frame().has_value());
        std::printf("[bench] steady frame %d: %.1f ms\n", i, ms(Clock::now() - t));
    }
    const std::string pointer = std::string("/entities/") + camera + "/components/Transform/position";
    const auto cam_pos = rt.camera_view().position;
    for (int i = 0; i < 4; ++i) {
        const float dx = (i % 2 == 0) ? 3.0f : 0.0f;
        const std::string patch = R"([{"op":"replace","path":")" + pointer + R"(","value":[)" +
                                  std::to_string(cam_pos[0] + dx) + "," + std::to_string(cam_pos[1]) + "," +
                                  std::to_string(cam_pos[2]) + "]}]";
        const auto t0 = Clock::now();
        REQUIRE(rt.patch_scene_atomic(patch).has_value());
        const auto t1 = Clock::now();
        const auto frame = rt.render_frame();
        const auto t2 = Clock::now();
        REQUIRE(frame.has_value());
        std::printf("[bench] patch %d: patch %.1f ms, next frame %.1f ms, total %.1f ms, model_uploads %u, "
                    "terrain_builds %u, foliage_builds %u\n",
                    i, ms(t1 - t0), ms(t2 - t1), ms(t2 - t0), frame->model_uploads, frame->terrain_builds,
                    frame->foliage_builds);
        const auto t3 = Clock::now();
        REQUIRE(rt.render_frame().has_value());
        std::printf("[bench] patch %d: second frame %.1f ms\n", i, ms(Clock::now() - t3));
    }
}
