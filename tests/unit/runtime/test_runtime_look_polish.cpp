// Phase H-b, headless: grass.set / grass.get biome looks on a live terrain, camera.lens /
// camera.splash, rain driving the lens (pitch, roof), and the 0-pixel guarantee while off.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/components.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <glaze/glaze.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace look_polish_test {

struct Grass {
    bool exists = false;
    std::string entity;
    yr::ecs::GrassField field{};
    std::vector<glz::raw_json> presets;
};
struct Lens {
    bool enabled = false;
    float wet = 0.0f;
    float splash = 0.0f;
    float dust = 0.0f;
    float indoor = 0.0f;
    float exposure = 0.0f;
    float size = 0.0f;
    std::string note;
};

} // namespace look_polish_test

namespace {

using look_polish_test::Grass;
using look_polish_test::Lens;

struct TempDir {
    std::filesystem::path dir;
    TempDir() {
        dir = std::filesystem::temp_directory_path() /
              ("yr_look_polish_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(dir);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

/// `cam` = Transform fields of the camera; `extra` = more entities (leading comma).
std::filesystem::path write_scene(const std::filesystem::path& dir, const std::string& name, const std::string& cam,
                                  const std::string& extra, bool lens = false) {
    {
        std::ofstream h(dir / "flat.r16", std::ios::binary);
        const std::vector<char> zero(65u * 65u * 2u, 0);
        h.write(zero.data(), static_cast<std::streamsize>(zero.size()));
    }
    const auto path = dir / (name + ".yun.scene.json");
    std::ofstream out(path, std::ios::binary);
    out << R"({ "version": "1.0", "entities": [
    { "id": "Cam", "components": { "Transform": { )" << cam << R"( }, "Camera": { "fov_deg": 60.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-40, 30, 0] },
        "DirectionalLight": { "intensity_lux": 60000.0, "cast_shadows": true } } },
    { "id": "Ground", "components": { "Transform": { "position": [-32, 0, -32] },
        "Terrain": { "heightmap": "flat.r16", "heightmap_width": 65, "heightmap_height": 65, "sample_spacing_m": 1.0,
                     "height_scale": 1.0, "layers": [{ "tiling_m": 4.0 }] } } },
    { "id": "Post", "components": { "PostProcessVolume": { "taa_enabled": false, "lens_droplets_enabled": )"
        << (lens ? "true" : "false") << R"( } } },
    { "id": "Wall", "components": { "Transform": { "position": [0, 2, -8], "scale": [12, 4, 0.4] },
        "MeshRenderer": { "mesh": "procedural://cube", "visible": true } } })"
        << extra << "\n] }";
    return path;
}

constexpr const char* kLevel = R"("position": [0, 1.6, 6])";

struct Session {
    yr::runtime::EngineRuntime rt;
    bool ok = false;
    explicit Session(const std::filesystem::path& scene, bool physics = false) {
        ok = rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true, .enable_physics = physics,
                            .enable_audio = false, .enable_animation = false, .enable_scripts = false,
                            .enable_rt_gi = false, .enable_particles = false, .width = 160, .height = 96})
                 .has_value();
        if (ok) REQUIRE(rt.load_scene_file(scene).has_value());
    }
    void frames(int n) {
        for (int i = 0; i < n; ++i) REQUIRE(rt.render_frame().has_value());
    }
    std::vector<yr::u8> read() {
        rt.rhi_device()->wait_idle();
        auto rb = rt.rhi_device()->readback_texture(rt.aov_texture("lit"));
        REQUIRE(rb.has_value());
        return *rb;
    }
    template <class T>
    T call(std::string_view tool, std::string_view params) {
        auto r = rt.mcp_registry().invoke(tool, params);
        INFO(tool << " " << params << (r ? "" : r.error().message));
        REQUIRE(r.has_value());
        T out{};
        REQUIRE_FALSE(glz::read<glz::opts{.error_on_unknown_keys = false}>(out, *r));
        return out;
    }
    bool fails(std::string_view tool, std::string_view params) { return !rt.mcp_registry().invoke(tool, params).has_value(); }
};

/// A bool, so a failure does not print two images.
bool differs(const std::vector<yr::u8>& a, const std::vector<yr::u8>& b) { return a != b; }

constexpr float kDt = 1.0f / 60.0f;

} // namespace

TEST_CASE("Runtime grass.set: presets and parameters restyle the live terrain grass", "[runtime][grass][biome][gpu]") {
    TempDir tmp;
    Session s(write_scene(tmp.dir, "grass", kLevel, ""));
    if (!s.ok) SKIP("Headless Vulkan runtime unavailable");
    s.frames(3);
    const auto bare = s.read();
    auto g = s.call<Grass>("grass.get", "{}");
    CHECK_FALSE(g.exists);
    CHECK(g.presets.size() == 4u);

    g = s.call<Grass>("grass.set", R"({"preset":"meadow"})");
    CHECK(g.exists);
    CHECK(g.entity == "Ground");
    s.frames(3);
    const auto meadow = s.read();
    CHECK(differs(meadow, bare));
    const auto autumn_field = s.call<Grass>("grass.set", R"({"preset":"autumn_gold","params":{"width_m":0.03}})").field;
    CHECK(autumn_field.width_m == 0.03f);
    CHECK(autumn_field.tip_color != g.field.tip_color);
    s.frames(3);
    CHECK(differs(s.read(), meadow));

    CHECK(s.fails("grass.set", R"({"preset":"jungle"})"));
    CHECK(s.fails("grass.set", R"({"params":{"width_m":-1}})"));
    CHECK(s.fails("grass.set", R"({"params":{"colour":1}})"));
    CHECK(s.call<Grass>("grass.get", "{}").field.width_m == 0.03f); // errors changed nothing
    CHECK(s.call<Grass>("grass.set", R"({"reset":true})").field.width_m == yr::ecs::GrassField{}.width_m);
    CHECK_FALSE(s.call<Grass>("grass.set", R"({"visible":false})").field.visible);
    s.frames(3);
    // Same frame number (per-frame noise) in a session that never had grass.
    Session never(write_scene(tmp.dir, "never", kLevel, ""));
    REQUIRE(never.ok);
    never.frames(12);
    CHECK_FALSE(differs(s.read(), never.read()));
    CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("Runtime lens droplets: off is 0 pixels, rain and splashes show, evaporation clears",
          "[runtime][lens][gpu]") {
    TempDir tmp;
    const std::string rain = R"(, { "id": "Weather", "components": { "Weather": { "state": "rain", "rain": 1.0,
        "particles": false } } })";
    Session s(write_scene(tmp.dir, "lens", kLevel, rain));
    if (!s.ok) SKIP("Headless Vulkan runtime unavailable");
    // Two identical runs of the same steps, one with an ignored splash: the lens is off.
    const auto play = [](Session& x, bool splash) {
        x.frames(2);
        if (splash) {
            const auto l = x.call<Lens>("camera.splash", R"({"kind":"water"})");
            CHECK(l.splash == 0.0f);
            CHECK_FALSE(l.note.empty());
        }
        REQUIRE(x.rt.step_simulation(30, kDt, 1).has_value());
        x.frames(4);
        return x.read();
    };
    const auto off = play(s, true);
    Session plain(write_scene(tmp.dir, "plain", kLevel, rain));
    REQUIRE(plain.ok);
    CHECK_FALSE(differs(play(plain, false), off));

    auto l = s.call<Lens>("camera.lens", R"({"enabled":true,"size":1.5})");
    CHECK(l.enabled);
    CHECK(l.size == 1.5f);
    CHECK(l.wet == 0.0f);
    REQUIRE(s.rt.step_simulation(240, kDt, 1).has_value());
    l = s.call<Lens>("camera.lens", "{}");
    CHECK(l.wet > 0.3f);
    CHECK(l.indoor == 0.0f);
    s.frames(4);
    CHECK(differs(s.read(), off));

    s.call<Lens>("camera.lens", R"({"clear":true,"evaporation_s":1.0})");
    REQUIRE(s.rt.mcp_registry().invoke("weather.set", R"({"state":"clear","transition_s":0})").has_value());
    l = s.call<Lens>("camera.splash", R"({"kind":"dust","intensity":0.7,"uv":[0.2,0.3]})");
    CHECK(l.dust == 0.7f);
    CHECK(s.call<Lens>("camera.splash", R"({"intensity":0.5})").splash == 0.5f);
    REQUIRE(s.rt.step_simulation(600, kDt, 1).has_value());
    l = s.call<Lens>("camera.lens", "{}");
    CHECK(l.splash == 0.0f);
    CHECK(l.dust == 0.0f);

    CHECK(s.fails("camera.splash", R"({"kind":"mud"})"));
    CHECK(s.fails("camera.splash", R"({"intensity":3})"));
    CHECK(s.fails("camera.lens", R"({"size":-1})"));
    REQUIRE(s.rt.splash_camera("water", 1.0f).has_value());
    CHECK(s.call<Lens>("camera.lens", "{}").splash == 1.0f);
    CHECK_FALSE(s.call<Lens>("camera.lens", R"({"enabled":false})").enabled);
    CHECK(s.call<Lens>("camera.lens", "{}").splash == 0.0f);
    CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("Runtime lens droplets: pitch and a roof decide how much rain arrives", "[runtime][lens][physics][gpu]") {
    TempDir tmp;
    const std::string rain = R"(, { "id": "Weather", "components": { "Weather": { "state": "rain", "rain": 1.0,
        "particles": false } } })";
    const std::string roof = rain + R"(, { "id": "Roof", "components": { "Transform": { "position": [0, 4, 6], "scale": [20, 0.3, 20] },
        "RigidBody": { "motion_type": "static" }, "Collider": { "shape": "box", "half_extents": [10, 0.15, 10] } } })";
    const auto wet = [&](const char* name, const std::string& cam, const std::string& extra) {
        Session s(write_scene(tmp.dir, name, cam, extra, true), true);
        if (!s.ok) SKIP("Headless Vulkan runtime unavailable");
        s.frames(1);
        REQUIRE(s.rt.step_simulation(300, kDt, 1).has_value());
        return s.call<Lens>("camera.lens", "{}");
    };
    const Lens open = wet("open", kLevel, rain);
    const Lens up = wet("up", std::string(kLevel) + R"(, "rotation_euler_deg": [40, 0, 0])", rain);
    const Lens down = wet("down", std::string(kLevel) + R"(, "rotation_euler_deg": [-60, 0, 0])", rain);
    const Lens covered = wet("covered", kLevel, roof);
    INFO("open " << open.wet << " up " << up.wet << " down " << down.wet << " covered " << covered.wet << " / "
                 << covered.indoor);
    CHECK(up.wet > open.wet + 0.1f);
    CHECK(open.wet > down.wet + 0.1f);
    CHECK(covered.indoor > 0.95f);
    CHECK(covered.wet < 0.05f);
    CHECK(open.indoor == 0.0f);
}
