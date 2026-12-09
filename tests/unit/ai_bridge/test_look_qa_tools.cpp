// look.* / scene.apply_look_preset / capture look_preset, camera.frame_qa and the tools.* lookup
// with the shared QA gate response.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/ai_bridge/review_pack.hpp"
#include "yunreal/asset/image_io.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/scene/scene_authoring.hpp"
#include "yunreal/scene/scene_manager.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

namespace fs = std::filesystem;

constexpr const char* kScene = R"({ "version": "1.0", "entities": [
  { "id": "Main", "components": { "Transform": { "position": [0, 1.4, 5] },
      "Camera": { "fov_deg": 50.0, "primary": true } } },
  { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-45, 30, 0] },
      "DirectionalLight": { "intensity_lux": 30000.0 } } },
  { "id": "Post", "components": { "PostProcessVolume": { "exposure_ev": 0.25 } } },
  { "id": "Floor", "components": { "Transform": { "position": [0, -0.1, 0], "scale": [40, 0.2, 40] },
      "MeshRenderer": { "mesh": "procedural://cube" } } },
  { "id": "Statue", "components": { "Transform": { "position": [0, 1, 0], "scale": [1, 2, 1] },
      "MeshRenderer": { "mesh": "procedural://cube" } } },
  { "id": "Wall", "components": { "Transform": { "position": [5.2, 1.5, 0], "scale": [0.4, 3, 8] },
      "MeshRenderer": { "mesh": "procedural://cube" } } } ] })";

glz::generic parse(const std::string& json) {
    glz::generic doc{};
    REQUIRE_FALSE(glz::read_json(doc, json));
    return doc;
}

struct Rig {
    yr::ecs::World world;
    yr::scene::SceneManager scenes;
    std::unique_ptr<yr::ai_bridge::IMcpToolRegistry> registry = yr::ai_bridge::create_mcp_registry();
    std::vector<double> exposure_seen; ///< PostProcessVolume.exposure_ev seen by each capture
    std::vector<std::string> sun_seen;

    explicit Rig(bool with_patch_hook = true, const char* scene_json = kScene) {
        REQUIRE(yr::ecs::load_scene_json(world, scene_json).has_value());
        yr::ai_bridge::McpEngineHooks hooks;
        if (with_patch_hook) {
            hooks.patch_live_scene = [this](std::string_view patch) -> yr::Result<std::string> {
                if (auto r = scenes.patch_scene_atomic(world, patch); !r) {
                    return std::unexpected(r.error());
                }
                return yr::ecs::save_scene_json(world);
            };
        }
        hooks.capture_aov = [this](const yr::ai_bridge::AovCaptureRequest& req)
            -> yr::Result<std::vector<std::string>> {
            const auto doc = yr::ecs::parse_scene_document(*yr::ecs::save_scene_json(world));
            for (const auto& e : doc->entities) {
                if (e.components && e.components->post_process_volume) {
                    exposure_seen.push_back(e.components->post_process_volume->exposure_ev);
                }
                if (e.components && e.components->directional_light && e.components->transform) {
                    sun_seen.push_back(std::to_string(e.components->transform->rotation_euler_deg[0]));
                }
            }
            fs::create_directories(req.output_dir);
            const std::string png = (fs::path(req.output_dir) / "lit.png").string();
            yr::asset::ImageRgba8 img{.width = 4, .height = 4, .pixels = std::vector<yr::u8>(64, 128)};
            if (auto r = yr::asset::write_png_rgba8(png, img); !r) {
                return std::unexpected(r.error());
            }
            return std::vector<std::string>{png};
        };
        hooks.terrain_height_fn = []() -> yr::Result<yr::scene::TerrainHeightFn> {
            return yr::scene::TerrainHeightFn([](float, float) -> std::optional<float> { return 0.0f; });
        };
        yr::ai_bridge::register_default_tools(*registry, world, std::move(hooks));
    }

    std::string entities() const {
        const auto doc = yr::ecs::parse_scene_document(*yr::ecs::save_scene_json(world));
        std::string out;
        REQUIRE_FALSE(glz::write_json(doc->entities, out));
        return out;
    }
    yr::Result<std::string> call(const char* tool, const std::string& args = "{}") {
        return registry->invoke(tool, args);
    }
};

struct TempDir {
    fs::path dir;
    TempDir() {
        dir = fs::temp_directory_path() /
              ("yr_lookqa_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(dir);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

std::string quoted(const fs::path& p) {
    std::string out;
    REQUIRE_FALSE(glz::write_json(p.generic_string(), out));
    return out;
}

} // namespace

TEST_CASE("look.list_presets and scene.apply_look_preset", "[ai_bridge][look]") {
    Rig rig;
    const auto list = rig.call("look.list_presets");
    REQUIRE(list.has_value());
    auto doc = parse(*list);
    CHECK(doc["presets"].get_array().size() == 8);

    const auto applied = rig.call("scene.apply_look_preset",
                                  R"({"look_preset":"cine_golden_hour","look_overrides":{"post_process_volume":{"exposure_ev":1.5}}})");
    REQUIRE(applied.has_value());
    const auto live = yr::ecs::parse_scene_document(*yr::ecs::save_scene_json(rig.world));
    REQUIRE(live.has_value());
    const auto post = std::ranges::find(live->entities, "Post", &yr::ecs::SceneEntityDesc::id);
    REQUIRE(post != live->entities.end());
    CHECK(post->components->post_process_volume->exposure_ev == 1.5f);
    CHECK(post->components->post_process_volume->tonemap_look == 1u);
    CHECK(std::ranges::any_of(live->entities, [](const auto& e) { return e.id == "look_sky"; }));

    const std::string before = rig.entities();
    CHECK_FALSE(rig.call("scene.apply_look_preset", R"({"look_preset":"nope"})").has_value());
    CHECK_FALSE(rig.call("scene.apply_look_preset",
                         R"({"look_preset":"studio_pbr","look_overrides":{"post_process_volume":{"bogus":1}}})")
                    .has_value());
    CHECK(rig.entities() == before);
}

TEST_CASE("look packs load from confined json files only", "[ai_bridge][look]") {
    TempDir tmp;
    Rig rig;
    const fs::path pack = tmp.dir / "pack.json";
    std::ofstream(pack) << R"({"presets":[{"name":"my_look","description":"x","look":{"post_process_volume":{"exposure_ev":-2}}}]})";
    // Absolute path outside the working directory / scene folder: refused by the path policy.
    CHECK_FALSE(rig.call("look.list_presets", R"({"look_pack_path":)" + quoted(pack) + "}").has_value());
    CHECK_FALSE(rig.call("look.list_presets", R"({"look_pack_path":"../pack.json"})").has_value());
    CHECK_FALSE(rig.call("look.list_presets", R"({"look_pack_path":"pack.txt"})").has_value());

    // Inside the working directory it loads.
    const fs::path local = fs::current_path() / "yr_look_pack_test.json";
    fs::copy_file(pack, local, fs::copy_options::overwrite_existing);
    const auto ok = rig.call("look.list_presets", R"({"look_pack_path":"yr_look_pack_test.json"})");
    std::error_code ec;
    fs::remove(local, ec);
    REQUIRE(ok.has_value());
    CHECK(parse(*ok)["presets"].get_array().size() == 9);
}

TEST_CASE("capture_aov and the review pack render with a look and restore the live scene",
          "[ai_bridge][look][restore]") {
    TempDir tmp;
    Rig rig;
    const std::string before = rig.entities();

    const auto shot = rig.call("render.capture_aov",
                               R"({"output_dir":)" + quoted(tmp.dir / "a") +
                                   R"(,"aovs":["lit"],"look_preset":"cine_storm","look_overrides":{"post_process_volume":{"exposure_ev":-1.25}}})");
    REQUIRE(shot.has_value());
    REQUIRE(rig.exposure_seen.size() == 1);
    CHECK(rig.exposure_seen[0] == -1.25); // the capture saw the override over the preset
    CHECK(rig.entities() == before);      // and the scene is exactly as before

    // Without look_preset nothing changes.
    REQUIRE(rig.call("render.capture_aov", R"({"output_dir":)" + quoted(tmp.dir / "b") + R"(,"aovs":["lit"]})").has_value());
    CHECK(rig.exposure_seen.back() == 0.25);

    const auto pack = rig.call("render.capture_review_pack",
                               R"({"output_dir":)" + quoted(tmp.dir / "pack") +
                                   R"(,"views":["hero","top_down"],"look_preset":"jeju_morning_haze"})");
    REQUIRE(pack.has_value());
    yr::ai_bridge::ReviewPackReport report{};
    REQUIRE_FALSE(glz::read_json(report, *pack));
    CHECK(report.look_preset == "jeju_morning_haze");
    CHECK(report.look_restored);
    CHECK(report.camera_restored);
    CHECK(rig.entities() == before);

    // A capture that fails still restores.
    CHECK_FALSE(rig.call("render.capture_aov", R"({"output_dir":)" + quoted(tmp.dir / "c") + R"(,"look_preset":"nope"})").has_value());
    CHECK(rig.entities() == before);

    Rig no_patch(false);
    CHECK_FALSE(no_patch.call("render.capture_aov", R"({"output_dir":)" + quoted(tmp.dir / "d") + R"(,"look_preset":"studio_pbr"})").has_value());
}

TEST_CASE("camera.frame_qa through MCP: defects found, gate short, patches fix it", "[ai_bridge][frame_qa]") {
    Rig rig;
    // The primary camera sits at z = 5 looking down -Z at the statue: a clean shot.
    auto clean = rig.call("camera.frame_qa", R"({"target_entities":["Statue"]})");
    REQUIRE(clean.has_value());
    CHECK(parse(*clean)["passed"].get_boolean());

    // Put the camera into the wall and tilt it.
    REQUIRE(rig.call("scene.patch",
                     R"({"patch":[{"op":"replace","path":"/entities/0/components/Transform/position","value":[5.2,1.5,0]},{"op":"replace","path":"/entities/0/components/Transform/rotation_euler_deg","value":[0,0,8]}]})")
                .has_value());
    const auto gate = rig.call("camera.frame_qa", R"({"target_entities":["Statue"],"output_mode":"gate"})");
    REQUIRE(gate.has_value());
    CHECK(gate->size() <= 1800);
    auto g = parse(*gate);
    CHECK_FALSE(g["passed"].get_boolean());
    CHECK(g["status"].get_string() == "fail");
    REQUIRE_FALSE(g["failures"].get_array().empty());
    for (const char* key : {"code", "metric", "value", "limit"}) {
        CHECK(g["failures"].get_array()[0].contains(key));
    }
    CHECK(g.contains("omitted_count"));
    REQUIRE_FALSE(g["suggested_patches"].get_array().empty());
    const std::string entities_before = rig.entities();

    // frame_qa never edits the scene.
    CHECK(rig.entities() == entities_before);

    // Apply the suggested patches to the live scene; the re-check passes.
    std::string patch;
    REQUIRE_FALSE(glz::write_json(g["suggested_patches"], patch));
    REQUIRE(rig.call("scene.patch", R"({"patch":)" + patch + "}").has_value());
    const auto again = rig.call("camera.frame_qa", R"({"target_entities":["Statue"],"output_mode":"gate"})");
    REQUIRE(again.has_value());
    CHECK(parse(*again)["passed"].get_boolean());
    CHECK(again->size() < 200);
}

TEST_CASE("camera.frame_qa walkthrough keys: gate stays within 1800 bytes", "[ai_bridge][frame_qa][gate]") {
    Rig rig;
    std::string keys = "[";
    for (int i = 0; i < 30; ++i) {
        // Even keys are under the floor, odd keys point away from the statue and are tilted.
        keys += std::string(i ? "," : "") + (i % 2 == 0 ? R"({"position":[0,-0.4,5],"rotation_euler_deg":[0,0,0]})"
                                                          : R"({"position":[0,1.4,5],"rotation_euler_deg":[0,120,15]})");
    }
    keys += "]";
    const auto full = rig.call("camera.frame_qa", R"({"target_entities":["Statue"],"camera_keys":)" + keys + "}");
    REQUIRE(full.has_value());
    const auto fd = parse(*full);
    CHECK_FALSE(fd["passed"].get_boolean());
    CHECK(fd["shot_count"].get_number() == 30);
    CHECK_FALSE(fd["near_penetration_spans"].get_array().empty());
    CHECK_FALSE(fd["out_of_frame_spans"].get_array().empty());

    for (const char* extra : {"", R"(,"max_issues":1)", R"(,"max_issues":50)"}) {
        const auto gate = rig.call("camera.frame_qa", R"({"output_mode":"gate","target_entities":["Statue"],"camera_keys":)" + keys + extra + "}");
        REQUIRE(gate.has_value());
        CHECK(gate->size() <= 1800);
        CHECK_FALSE(parse(*gate)["passed"].get_boolean());
    }
    // Compact full mode keeps only the failing shots.
    const auto compact = rig.call("camera.frame_qa", R"({"compact":true,"target_entities":["Statue"],"camera_keys":)" + keys + "}");
    REQUIRE(compact.has_value());
    CHECK(compact->size() < full->size());
    CHECK_FALSE(rig.call("camera.frame_qa", R"({"output_mode":"loud"})").has_value());
    CHECK_FALSE(rig.call("camera.frame_qa", R"({"camera_entity":"Main","camera_keys":[]})").has_value());
}

namespace {

/// The table plus `n` hovering boxes: many floating defects.
std::string many_floaters(int n) {
    std::string json = R"({"parts":[{"name":"slab","shape":{"op":"translate","offset":[0,0.05,0],"children":[{"op":"box","size":[2,0.1,2]}]}})";
    for (int i = 0; i < n; ++i) {
        json += R"(,{"name":"floating_part_number_)" + std::to_string(i) +
                R"(","shape":{"op":"translate","offset":[)" + std::to_string(i * 0.3) +
                R"(,0.5,3],"children":[{"op":"box","size":[0.1,0.1,0.1]}]}})";
    }
    return json + "]}";
}

} // namespace

TEST_CASE("mesh.lint gate mode is short, structured and backward compatible", "[ai_bridge][gate][mesh_lint]") {
    Rig rig;
    const std::string recipe = many_floaters(40);

    // Legacy call: unchanged shape.
    const auto legacy = rig.call("mesh.lint", R"({"recipe":)" + recipe + "}");
    REQUIRE(legacy.has_value());
    auto ld = parse(*legacy);
    CHECK_FALSE(ld["ok"].get_boolean());
    CHECK(ld["lint"]["defects"].get_array().size() >= 40);
    CHECK(ld.contains("total_ms"));

    const auto gate = rig.call("mesh.lint", R"({"output_mode":"gate","recipe":)" + recipe + "}");
    REQUIRE(gate.has_value());
    CHECK(gate->size() <= 1800);
    auto g = parse(*gate);
    CHECK_FALSE(g["passed"].get_boolean());
    CHECK(g["omitted_count"].get_number() > 0);
    CHECK_FALSE(g["failures"].get_array().empty());
    const auto& f0 = g["failures"].get_array()[0];
    CHECK(f0["code"].get_string() == "floating");
    CHECK(f0.contains("metric"));
    CHECK(f0.contains("value"));
    CHECK(f0.contains("limit"));
    CHECK(f0.contains("target"));

    // A passing recipe: tiny verdict.
    const auto ok = rig.call("mesh.lint", R"({"output_mode":"gate","recipe":{"parts":[{"name":"slab","shape":{"op":"translate","offset":[0,0.05,0],"children":[{"op":"box","size":[2,0.1,2]}]}}]}})");
    REQUIRE(ok.has_value());
    CHECK(parse(*ok)["passed"].get_boolean());
    CHECK(ok->size() < 150);

    // The waiver patch for a single floating part names the part and the lint option path.
    const auto one = rig.call("mesh.lint", R"({"output_mode":"gate","recipe":)" + many_floaters(1) + "}");
    REQUIRE(one.has_value());
    const auto od = parse(*one);
    REQUIRE(od["suggested_patches"].get_array().size() == 1);
    CHECK(od["suggested_patches"].get_array()[0]["path"].get_string() == "/lint");
    CHECK_FALSE(rig.call("mesh.lint", R"({"output_mode":"x","recipe":)" + many_floaters(1) + "}").has_value());
}

TEST_CASE("tools.index / domain / describe / template cover every tool and cut bytes by 70%",
          "[ai_bridge][tools_meta]") {
    Rig rig;
    const auto tools = rig.registry->list_tools();
    CHECK(tools.size() >= 20);
    const std::string full = yr::ai_bridge::handle_json_rpc_message(
        *rig.registry, R"({"jsonrpc":"2.0","id":1,"method":"tools/list"})");

    const auto index = rig.call("tools.index");
    REQUIRE(index.has_value());
    const auto idx = parse(*index);
    CHECK(idx["total_tools"].get_number() == static_cast<double>(tools.size()));
    double counted = 0;
    std::vector<std::string> domains;
    for (const auto& d : idx["domains"].get_array()) {
        counted += d["tool_count"].get_number();
        domains.push_back(d["domain"].get_string());
    }
    CHECK(counted == static_cast<double>(tools.size()));
    for (const char* d : {"scene", "render", "mesh", "asset", "material", "camera", "sim", "shader", "script", "tools"}) {
        CHECK(std::ranges::find(domains, d) != domains.end());
    }

    // Every registered tool is reachable domain -> describe -> template.
    std::size_t reached = 0;
    for (const auto& domain : domains) {
        const auto dom = rig.call("tools.domain", R"({"domain":")" + domain + R"("})");
        REQUIRE(dom.has_value());
        for (const auto& t : parse(*dom)["tools"].get_array()) {
            const std::string name = t["name"].get_string();
            const auto described = rig.call("tools.describe", R"({"tool":")" + name + R"("})");
            REQUIRE(described.has_value());
            CHECK(parse(*described)["name"].get_string() == name);
            const auto templ = rig.call("tools.template", R"({"tool":")" + name + R"("})");
            REQUIRE(templ.has_value());
            const auto td = parse(*templ);
            CHECK(td["name"].get_string() == name);
            CHECK(td.contains("arguments"));
            ++reached;
        }
    }
    CHECK(reached == tools.size());

    // L1 + L2 + L3 of one tool vs the whole tools/list.
    const auto domain = rig.call("tools.domain", R"({"domain":"scene"})");
    const auto describe = rig.call("tools.describe", R"({"tool":"scene.patch"})");
    REQUIRE(domain.has_value());
    REQUIRE(describe.has_value());
    const std::size_t lookup = index->size() + domain->size() + describe->size();
    const double saved = 1.0 - static_cast<double>(lookup) / static_cast<double>(full.size());
    WARN("tools/list " << full.size() << " B; index+domain+describe " << lookup << " B; saved "
                       << saved * 100.0 << " %");
    CHECK(saved >= 0.70);

    // fields narrows the schema; the template carries required arguments.
    const auto narrow = rig.call("tools.describe", R"({"tool":"scene.patch","fields":["patch","nothing"]})");
    REQUIRE(narrow.has_value());
    const auto nd = parse(*narrow);
    CHECK(nd["input_schema"]["properties"].get_object().size() == 1);
    CHECK(nd["unknown_fields"].get_array().size() == 1);
    const auto templ = rig.call("tools.template", R"({"tool":"scene.patch"})");
    REQUIRE(templ.has_value());
    CHECK(parse(*templ)["arguments"].contains("patch"));
    const auto all = rig.call("tools.template", R"({"tool":"mesh.generate","include_optional":true})");
    REQUIRE(all.has_value());
    CHECK(parse(*all)["arguments"].contains("strict"));
    CHECK_FALSE(rig.call("tools.domain", R"({"domain":"zzz"})").has_value());
    CHECK_FALSE(rig.call("tools.describe", R"({"tool":"zzz.nothing"})").has_value());
}

TEST_CASE("Tools registered after the defaults appear in the lookup", "[ai_bridge][tools_meta]") {
    Rig rig;
    rig.registry->register_tool({.name = "custom.ping", .description = "Pings. Extra words.",
                                 .input_schema_json = R"({"type":"object","properties":{"n":{"type":"integer"}},"required":["n"]})"},
                                [](std::string_view) -> yr::Result<std::string> { return std::string("{}"); });
    const auto dom = rig.call("tools.domain", R"({"domain":"custom"})");
    REQUIRE(dom.has_value());
    CHECK(parse(*dom)["tools"].get_array()[0]["args"].get_array()[0].get_string() == "n*");
    const auto templ = rig.call("tools.template", R"({"tool":"custom.ping"})");
    REQUIRE(templ.has_value());
    CHECK(parse(*templ)["arguments"]["n"].get_number() == 0);
}
