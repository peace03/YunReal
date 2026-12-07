// Grounded placement on a Terrain heightmap through the MCP tools: bottom-face error against the
// authored height field on flat ground, planar slopes and rough (twisted) cells.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <glaze/glaze.hpp>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

constexpr yr::u32 kSamples = 65;
constexpr float kSpacing = 1.5f;
constexpr float kScale = 60.0f;
constexpr float kOffset = -4.0f;
constexpr std::array<float, 3> kOrigin{-48.0f, 3.0f, -20.0f};

// Entity-local height in metres: flat (x < 20 m), a ~27 degree planar ramp (20..50 m), then bumps.
float authored_height(float x, float z) {
    if (x < 19.5f) {
        return 5.0f;
    }
    if (x <= 51.0f) {
        return 5.0f + 0.5f * (x - 19.5f);
    }
    return 18.0f + 2.5f * std::sin(0.9f * x) * std::cos(0.7f * z);
}

// The stored (16-bit quantized) sample at grid point (i, j), in entity-local metres.
float stored(yr::u32 i, yr::u32 j) {
    const float n = std::clamp((authored_height(i * kSpacing, j * kSpacing) - kOffset) / kScale, 0.0f, 1.0f);
    return kOffset + kScale * (std::round(n * 65535.0f) / 65535.0f);
}

// Surface the renderer and Jolt draw / collide: two triangles per cell, diagonal (0,0)-(1,1).
// Written out here independently of the engine's sampler.
float surface(float world_x, float world_z, bool bilinear = false) {
    const float u = (world_x - kOrigin[0]) / kSpacing;
    const float v = (world_z - kOrigin[2]) / kSpacing;
    const auto i = std::min(static_cast<yr::u32>(u), kSamples - 2);
    const auto j = std::min(static_cast<yr::u32>(v), kSamples - 2);
    const float fx = u - static_cast<float>(i);
    const float fz = v - static_cast<float>(j);
    const float a = stored(i, j), b = stored(i + 1, j), c = stored(i, j + 1), d = stored(i + 1, j + 1);
    if (bilinear) {
        return kOrigin[1] + (a * (1 - fx) + b * fx) * (1 - fz) + (c * (1 - fx) + d * fx) * fz;
    }
    const float h = fz >= fx ? a + fz * (c - a) + fx * (d - c) : a + fx * (b - a) + fz * (d - b);
    return kOrigin[1] + h;
}

struct TerrainScene {
    fs::path dir;
    TerrainScene() {
        dir = fs::temp_directory_path() /
              ("yr_ground_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(dir);
        std::ofstream map(dir / "land.r16", std::ios::binary);
        for (yr::u32 j = 0; j < kSamples; ++j) {
            for (yr::u32 i = 0; i < kSamples; ++i) {
                const float n = (stored(i, j) - kOffset) / kScale;
                const auto q = static_cast<yr::u16>(std::lround(n * 65535.0f));
                const char bytes[2] = {static_cast<char>(q & 0xFF), static_cast<char>(q >> 8)};
                map.write(bytes, 2);
            }
        }
        std::ofstream(dir / "g.yun.scene.json") << R"({ "version": "1.0", "entities": [
  { "id": "land", "components": { "Transform": { "position": [-48, 3, -20] },
      "Terrain": { "heightmap": "land.r16", "heightmap_width": 65, "heightmap_height": 65,
                   "sample_spacing_m": 1.5, "height_scale": 60, "height_offset": -4,
                   "holes": [ { "min": [3, 3], "max": [9, 9] } ] } } },
  { "id": "crate", "components": { "Transform": { "position": [0, 90, 0] },
      "Collider": { "shape": "box", "half_extents": [0.4, 0.35, 0.4] } } } ] })";
    }
    ~TerrainScene() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

yr::ecs::SceneDocument inspect(yr::ai_bridge::IMcpToolRegistry& reg) {
    auto json = reg.invoke("scene.inspect", "{}");
    REQUIRE(json.has_value());
    yr::ecs::SceneDocument doc{};
    REQUIRE_FALSE(glz::read<glz::opts{.error_on_unknown_keys = false}>(doc, *json));
    return doc;
}

std::array<float, 3> position_of(const yr::ecs::SceneDocument& doc, std::string_view id) {
    const auto it = std::ranges::find(doc.entities, id, &yr::ecs::SceneEntityDesc::id);
    REQUIRE(it != doc.entities.end());
    return it->components->transform->position;
}

} // namespace

TEST_CASE("MCP: grounded placement follows the terrain within 1 cm", "[runtime][mcp][terrain][grounding]") {
    TerrainScene scene;
    yr::runtime::EngineRuntime rt;
    REQUIRE(rt.initialize({.headless = true, .enable_rhi = false, .enable_physics = false,
                           .enable_audio = false, .enable_hot_reload = false})
                .has_value());
    REQUIRE(rt.load_scene_file(scene.dir / "g.yun.scene.json").has_value());
    auto& reg = rt.mcp_registry();

    struct Stats {
        float max_cm = 0.0f;
        float sum_cm = 0.0f;
        int n = 0;
        void add(float err_m) {
            max_cm = std::max(max_cm, 100.0f * std::abs(err_m));
            sum_cm += 100.0f * std::abs(err_m);
            ++n;
        }
    } flat, slope, rough;
    float bilinear_max_cm = 0.0f;

    // Terrain-local x bands: flat, planar ramp, bumps.
    const std::array<std::pair<std::array<float, 2>, Stats*>, 3> bands{{
        {{1.0f, 18.0f}, &flat}, {{22.0f, 49.0f}, &slope}, {{55.0f, 94.0f}, &rough}}};
    for (const auto& [range, stats] : bands) {
        for (int k = 0; k < 12; ++k) {
            const float lx = range[0] + (range[1] - range[0]) * (static_cast<float>(k) / 11.0f);
            const float lz = 12.37f + 6.113f * static_cast<float>(k);
            const float x = kOrigin[0] + lx;
            const float z = kOrigin[2] + lz;
            const auto res = reg.invoke("scene.place_grounded",
                                        R"({"entity_id":"crate","x":)" + std::to_string(x) + R"(,"z":)" +
                                            std::to_string(z) + "}");
            REQUIRE(res.has_value());
            CHECK(res->find(R"("on_terrain":true)") != std::string::npos);
            const auto p = position_of(inspect(reg), "crate");
            const float bottom = p[1] - 0.35f;
            stats->add(bottom - surface(p[0], p[2]));
            // Analytic ground truth where the cells are planar.
            if (stats != &rough) {
                CHECK(std::abs(bottom - (kOrigin[1] + authored_height(p[0] - kOrigin[0], lz))) < 0.01f);
            } else {
                bilinear_max_cm = std::max(
                    bilinear_max_cm, 100.0f * std::abs(surface(p[0], p[2], true) - surface(p[0], p[2])));
            }
        }
    }
    for (const auto& [name, s] : {std::pair{"flat", flat}, {"slope", slope}, {"rough", rough}}) {
        WARN("grounding error cm [" << name << "] max=" << s.max_cm << " mean=" << s.sum_cm / s.n
                                    << " n=" << s.n);
        CHECK(s.max_cm < 1.0f);
    }
    WARN("bilinear would differ from the drawn surface by up to " << bilinear_max_cm << " cm");

    // A hole and the outside of the heightmap have no terrain: default_ground_y applies.
    for (const char* args : {R"({"entity_id":"crate","x":-42.0,"z":-14.0,"default_ground_y":-7})",
                             R"({"entity_id":"crate","x":500.0,"z":500.0,"default_ground_y":-7})"}) {
        const auto res = reg.invoke("scene.place_grounded", args);
        REQUIRE(res.has_value());
        CHECK(std::abs(position_of(inspect(reg), "crate")[1] - (-7.0f + 0.35f)) < 1e-4f);
    }

    const auto scattered = reg.invoke(
        "scene.scatter_grounded",
        R"({"id_prefix":"rock","count":40,"min_x":-5,"max_x":45,"min_z":0,"max_z":70,"min_spacing":2})");
    REQUIRE(scattered.has_value());
    const auto doc = inspect(reg);
    Stats rocks;
    for (int i = 0; i < 40; ++i) {
        const auto p = position_of(doc, "rock_" + std::to_string(i));
        rocks.add((p[1] - 0.5f) - surface(p[0], p[2]));
    }
    WARN("grounding error cm [scatter] max=" << rocks.max_cm << " mean=" << rocks.sum_cm / rocks.n);
    CHECK(rocks.max_cm < 1.0f);
}

TEST_CASE("MCP: grounded placement fails loudly on a broken heightmap", "[runtime][mcp][terrain][grounding]") {
    TerrainScene scene;
    yr::runtime::EngineRuntime rt;
    REQUIRE(rt.initialize({.headless = true, .enable_rhi = false, .enable_physics = false,
                           .enable_audio = false, .enable_hot_reload = false})
                .has_value());
    REQUIRE(rt.load_scene_file(scene.dir / "g.yun.scene.json").has_value());
    fs::remove(scene.dir / "land.r16");
    CHECK_FALSE(rt.mcp_registry()
                    .invoke("scene.place_grounded", R"({"entity_id":"crate","x":0,"z":0})")
                    .has_value());
}
