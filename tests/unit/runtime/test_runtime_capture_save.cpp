// MCP capture and save workflow on a real EngineRuntime: scene.save round trip and path rules,
// capture_aov with camera_entity, and a review pack that poses the primary camera by itself.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/ai_bridge/review_pack.hpp"
#include "yunreal/asset/image_io.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <memory>
#include <fstream>
#include <glaze/glaze.hpp>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

constexpr const char* kScene = R"({ "version": "1.0", "entities": [
  { "id": "Side", "components": { "Transform": { "position": [9, 1, 0], "rotation_euler_deg": [0, 90, 0] },
      "Camera": { "fov_deg": 60.0, "primary": false } } },
  { "id": "Main", "components": { "Transform": { "position": [0, 1.5, 7] },
      "Camera": { "fov_deg": 60.0, "primary": true } } },
  { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-45, 30, 0] },
      "DirectionalLight": { "intensity_lux": 30000.0, "shadow_max_distance": 80.0 } } },
  { "id": "Floor", "components": { "Transform": { "position": [0, -0.1, 0], "scale": [12, 0.2, 12] },
      "MeshRenderer": { "mesh": "procedural://cube", "visible": true } } },
  { "id": "Tall", "components": { "Transform": { "position": [-1.5, 1.5, 0], "scale": [0.6, 3, 0.6] },
      "MeshRenderer": { "mesh": "procedural://cube", "visible": true } } },
  { "id": "Wide", "components": { "Transform": { "position": [1.5, 0.4, 1], "scale": [2, 0.8, 0.5] },
      "MeshRenderer": { "mesh": "procedural://cube", "visible": true } } } ] })";

struct TempScene {
    fs::path dir;
    fs::path scene;
    TempScene() {
        dir = fs::temp_directory_path() /
              ("yr_capsave_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(dir);
        scene = dir / "c.yun.scene.json";
        std::ofstream(scene, std::ios::binary) << kScene;
    }
    ~TempScene() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

std::string quoted(const fs::path& p) {
    std::string out;
    REQUIRE_FALSE(glz::write_json(p.generic_string(), out));
    return out;
}

double mean_abs_diff(const fs::path& a, const fs::path& b) {
    const auto ia = yr::asset::load_image_rgba8(a.string());
    const auto ib = yr::asset::load_image_rgba8(b.string());
    REQUIRE(ia.has_value());
    REQUIRE(ib.has_value());
    REQUIRE(ia->pixels.size() == ib->pixels.size());
    double sum = 0.0;
    for (std::size_t i = 0; i < ia->pixels.size(); ++i) {
        sum += std::abs(int(ia->pixels[i]) - int(ib->pixels[i]));
    }
    return sum / static_cast<double>(ia->pixels.size());
}

} // namespace

TEST_CASE("MCP scene.save round-trips the live scene and refuses unsafe paths", "[runtime][mcp][scene_save]") {
    TempScene tmp;
    yr::runtime::EngineRuntime rt;
    REQUIRE(rt.initialize({.headless = true, .enable_rhi = false, .enable_physics = false,
                           .enable_audio = false, .enable_hot_reload = false})
                .has_value());
    REQUIRE(rt.load_scene_file(tmp.scene).has_value());
    auto& reg = rt.mcp_registry();
    REQUIRE(reg.invoke("scene.patch",
                       R"({"patch":[{"op":"replace","path":"/entities/1/components/Transform/position","value":[3,4,5]}]})")
                .has_value());

    const auto live = yr::ecs::save_scene_json(rt.world());
    REQUIRE(live.has_value());
    const fs::path saved = tmp.dir / "saved.yun.scene.json";
    const auto res = reg.invoke("scene.save", R"({"scene_path":)" + quoted(saved) + "}");
    REQUIRE(res.has_value());
    CHECK(res->find(R"("entity_count":6)") != std::string::npos);
    CHECK_FALSE(fs::exists(fs::path(saved) += ".tmp"));

    yr::ecs::World reloaded;
    REQUIRE(yr::ecs::load_scene_file(reloaded, saved).has_value());
    const auto again = yr::ecs::save_scene_json(reloaded);
    REQUIRE(again.has_value());
    const auto doc_a = yr::ecs::parse_scene_document(*live);
    const auto doc_b = yr::ecs::parse_scene_document(*again);
    REQUIRE(doc_a.has_value());
    REQUIRE(doc_b.has_value());
    std::string a;
    std::string b;
    REQUIRE_FALSE(glz::write_json(doc_a->entities, a));
    REQUIRE_FALSE(glz::write_json(doc_b->entities, b));
    CHECK(a == b);
    CHECK(a.find("[3,4,5]") != std::string::npos);
    CHECK(a.find(R"("shadow_max_distance":80)") != std::string::npos);

    CHECK_FALSE(reg.invoke("scene.save", R"({"scene_path":""})").has_value());
    CHECK_FALSE(reg.invoke("scene.save", R"({"scene_path":)" + quoted(tmp.dir / "x.exe") + "}").has_value());
    CHECK_FALSE(reg.invoke("scene.save", R"({"scene_path":"../escape.json"})").has_value());
}

TEST_CASE("MCP scene.save stays inside the allowed roots", "[runtime][mcp][scene_save]") {
    TempScene tmp;
    const fs::path root = tmp.dir / "allowed";
    fs::create_directories(root);
    yr::runtime::EngineRuntime rt;
    REQUIRE(rt.initialize({.headless = true, .enable_rhi = false, .enable_physics = false,
                           .enable_audio = false, .enable_hot_reload = false,
                           .allowed_path_roots = {root}})
                .has_value());
    REQUIRE(rt.load_scene_file(tmp.scene).has_value());
    auto& reg = rt.mcp_registry();
    CHECK(reg.invoke("scene.save", R"({"scene_path":)" + quoted(root / "ok.json") + "}").has_value());
    CHECK_FALSE(reg.invoke("scene.save", R"({"scene_path":)" + quoted(tmp.dir / "out.json") + "}").has_value());
    CHECK_FALSE(
        reg.invoke("scene.save", R"({"scene_path":)" + quoted(root / ".." / "out.json") + "}").has_value());
    CHECK_FALSE(fs::exists(tmp.dir / "out.json"));
}

TEST_CASE("Capture uses camera_entity and the review pack poses the primary camera", "[runtime][mcp][capture][gpu]") {
    TempScene tmp;
    yr::runtime::EngineRuntime rt;
    if (!rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true, .enable_physics = false,
                        .enable_audio = false, .enable_animation = false, .enable_scripts = false,
                        .enable_rt_gi = false, .enable_particles = false, .width = 160, .height = 90})) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    REQUIRE(rt.load_scene_file(tmp.scene).has_value());

    const auto shot = [&](const char* name, const std::string& camera) {
        const fs::path out = tmp.dir / name;
        REQUIRE(rt.capture_aov({.camera_entity = camera, .width = 160, .height = 90, .aovs = {"lit"},
                                .output_dir = out.string(), .frames = 16u})
                    .has_value());
        return out / "lit.png";
    };
    const auto primary = shot("primary", "");
    const auto by_main = shot("main", "Main");
    const auto by_side = shot("side", "Side");
    const double same = mean_abs_diff(primary, by_main);
    const double other = mean_abs_diff(primary, by_side);
    WARN("capture_aov mean abs diff (0..255): primary vs Main=" << same << " vs Side=" << other);
    CHECK(same < 2.0);
    CHECK(other > 5.0);
    const auto missing = rt.capture_aov({.camera_entity = "Nobody", .width = 160, .height = 90,
                                         .aovs = {"lit"}, .output_dir = (tmp.dir / "no").string()});
    REQUIRE_FALSE(missing.has_value());
    CHECK(missing.error().code == yr::ErrorCode::NotFound);

    const auto res = rt.mcp_registry().invoke(
        "render.capture_review_pack",
        R"({"output_dir":)" + quoted(tmp.dir / "pack") +
            R"(,"bounds_min":[-3,0,-2],"bounds_max":[3,3,2],"width":160,"height":90})");
    REQUIRE(res.has_value());
    yr::ai_bridge::ReviewPackReport report{};
    REQUIRE_FALSE(glz::read_json(report, *res));
    CHECK(report.camera_applied);
    CHECK(report.camera_restored);
    CHECK(report.camera_entity == "Main");
    const std::vector<std::string> views{"hero", "orbit_front", "orbit_back", "orbit_left", "orbit_right", "top_down"};
    double closest = 255.0;
    for (std::size_t i = 0; i < views.size(); ++i) {
        for (std::size_t j = 0; j < i; ++j) {
            closest = (std::min)(closest, mean_abs_diff(tmp.dir / "pack" / views[i] / "lit.png",
                                                        tmp.dir / "pack" / views[j] / "lit.png"));
        }
    }
    WARN("review pack 6 views: smallest pairwise mean abs diff=" << closest);
    CHECK(closest > 1.0);

    // The camera is back where it was.
    const auto after = shot("after", "");
    CHECK(mean_abs_diff(primary, after) < 2.0);
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
    rt.shutdown();
}

namespace {

// Entities of the live scene as JSON: values and array order.
std::string live_entities(yr::runtime::EngineRuntime& rt) {
    const auto json = yr::ecs::save_scene_json(rt.world());
    REQUIRE(json.has_value());
    const auto doc = yr::ecs::parse_scene_document(*json);
    REQUIRE(doc.has_value());
    std::string out;
    REQUIRE_FALSE(glz::write_json(doc->entities, out));
    return out;
}

// A review pack over the runtime's real scene patching; capture itself only records a PNG.
std::unique_ptr<yr::ai_bridge::IMcpToolRegistry> pack_registry(
    yr::runtime::EngineRuntime& rt,
    std::function<yr::Result<std::string>(std::string_view)> patch) {
    yr::ai_bridge::McpEngineHooks hooks;
    hooks.patch_live_scene = std::move(patch);
    hooks.capture_aov = [](const yr::ai_bridge::AovCaptureRequest& req)
        -> yr::Result<std::vector<std::string>> {
        fs::create_directories(req.output_dir);
        const std::string png = (fs::path(req.output_dir) / "lit.png").string();
        yr::asset::ImageRgba8 img{.width = 4, .height = 4, .pixels = std::vector<yr::u8>(64, 128)};
        if (auto r = yr::asset::write_png_rgba8(png, img); !r) {
            return std::unexpected(r.error());
        }
        return std::vector<std::string>{png};
    };
    auto registry = yr::ai_bridge::create_mcp_registry();
    yr::ai_bridge::register_default_tools(*registry, rt.world(), std::move(hooks));
    return registry;
}

yr::ai_bridge::ReviewPackReport run_pack(yr::ai_bridge::IMcpToolRegistry& registry,
                                         const fs::path& out, const std::string& extra) {
    const auto res = registry.invoke("render.capture_review_pack",
                                     R"({"output_dir":)" + quoted(out) + extra + "}");
    REQUIRE(res.has_value());
    yr::ai_bridge::ReviewPackReport report{};
    REQUIRE_FALSE(glz::read_json(report, *res));
    return report;
}

} // namespace

TEST_CASE("Review pack leaves every live entity exactly as it was", "[runtime][mcp][review_pack][restore]") {
    TempScene tmp;
    yr::runtime::EngineRuntime rt;
    REQUIRE(rt.initialize({.headless = true, .enable_rhi = false, .enable_physics = false,
                           .enable_audio = false, .enable_hot_reload = false})
                .has_value());
    REQUIRE(rt.load_scene_file(tmp.scene).has_value());
    auto registry = pack_registry(rt, [&](std::string_view p) { return rt.patch_scene_atomic(p); });

    const std::string before = live_entities(rt);
    // The reported call shape: an explicit index pointer to "Main" (second entity), repeated.
    for (const char* run : {"first", "second"}) {
        const auto report = run_pack(*registry, tmp.dir / run,
                                     R"(,"camera_transform_pointer":"/entities/1/components/Transform")");
        CHECK(report.camera_applied);
        CHECK(report.camera_restored);
        CHECK(report.camera_entity == "Main");
        CHECK(live_entities(rt) == before);
    }
    // An ordinary patch keeps the array order, so a client's index pointers stay valid.
    REQUIRE(rt.patch_scene_atomic(R"([{"op":"replace","path":"/entities/1/components/Camera/fov_deg","value":60.0}])")
                .has_value());
    CHECK(live_entities(rt) == before);
}

TEST_CASE("Review pack reports camera_restored=false when the scene cannot be restored",
          "[runtime][mcp][review_pack][restore]") {
    TempScene tmp;
    yr::runtime::EngineRuntime rt;
    REQUIRE(rt.initialize({.headless = true, .enable_rhi = false, .enable_physics = false,
                           .enable_audio = false, .enable_hot_reload = false})
                .has_value());
    REQUIRE(rt.load_scene_file(tmp.scene).has_value());

    // Every patch after the six view poses is accepted but only moves another entity.
    int calls = 0;
    auto registry = pack_registry(rt, [&](std::string_view p) -> yr::Result<std::string> {
        if (++calls <= 6) {
            return rt.patch_scene_atomic(p);
        }
        return rt.patch_scene_atomic(R"([{"op":"replace","path":"/entities/2/components/Transform/position","value":[1,2,3]}])");
    });
    const auto report = run_pack(*registry, tmp.dir / "bad", "");
    CHECK(report.camera_applied);
    CHECK_FALSE(report.camera_restored);
}
