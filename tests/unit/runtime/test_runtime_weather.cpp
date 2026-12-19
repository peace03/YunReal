// Item 181 dynamic weather, headless: a settled clear Weather renders bit-identical to no Weather,
// weather.set / weather.get over MCP, rain particles and fog reach the image, transitions advance
// with the simulation, audio beds, validation-clean.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/components.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace weather_test {

struct WeatherGet {
    bool ok = false;
    bool exists = false;
    std::string entity;
    yr::ecs::Weather weather{};
    bool frame_pending = false;
    float fog_density = 0.0f;
    float wind_strength = 0.0f;
    float sun_scale = 1.0f;
    float water_wind_mps = 0.0f;
    yr::u32 rain_particles = 0;
    yr::u32 mote_particles = 0;
    yr::u32 leaf_particles = 0;
    yr::u32 particle_capacity = 0;
    std::vector<std::string> audio_beds;
};

} // namespace weather_test

namespace {

using weather_test::WeatherGet;

struct TempDirGuard {
    std::filesystem::path dir;
    TempDirGuard() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = std::filesystem::temp_directory_path() / ("yr_runtime_weather_test_" + std::to_string(stamp));
        std::filesystem::create_directories(dir);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

constexpr yr::u32 kW = 128;
constexpr yr::u32 kH = 96;

std::filesystem::path write_scene(const std::filesystem::path& dir, std::string_view name, std::string_view extra) {
    std::string s = R"({ "version": "1.0", "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 1.6, 6] },
        "Camera": { "fov_deg": 60.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-40, 30, 0] },
        "DirectionalLight": { "intensity_lux": 60000.0, "cast_shadows": true } } },
    { "id": "Sky", "components": { "SkyAtmosphere": { "dynamic_sky": true },
        "PostProcessVolume": { "volumetric_fog_enabled": true, "fog_density": 0.001 } } },
    { "id": "Floor", "components": { "Transform": { "position": [0, -0.1, 0], "scale": [40, 0.2, 40] },
        "MeshRenderer": { "mesh": "procedural://cube", "visible": true } } },
    { "id": "Wall", "components": { "Transform": { "position": [0, 2, -8], "scale": [12, 4, 0.4] },
        "MeshRenderer": { "mesh": "procedural://cube", "visible": true } } })";
    s += extra;
    s += "\n] }";
    const auto path = dir / (std::string(name) + ".yun.scene.json");
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    REQUIRE(out.is_open());
    out.write(s.data(), static_cast<std::streamsize>(s.size()));
    return path;
}

struct Session {
    yr::runtime::EngineRuntime rt;
    bool ok = false;
    explicit Session(const std::filesystem::path& scene) {
        ok = rt.initialize({.headless = true,
                            .enable_validation = true,
                            .enable_rhi = true,
                            .enable_physics = false,
                            .enable_audio = false,
                            .enable_animation = false,
                            .enable_scripts = false,
                            .enable_rt_gi = false,
                            .enable_particles = true,
                            .width = kW,
                            .height = kH})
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
    bool ran(std::string_view prefix) const {
        return std::ranges::any_of(rt.last_pass_reports(), [&](const auto& p) { return p.pass_name.starts_with(prefix); });
    }
    std::string call(std::string_view tool, std::string_view params) {
        auto r = rt.mcp_registry().invoke(tool, params);
        REQUIRE(r.has_value());
        return *r;
    }
};

WeatherGet parse(const std::string& json) {
    WeatherGet g;
    REQUIRE_FALSE(glz::read<glz::opts{.error_on_unknown_keys = false}>(g, json));
    return g;
}

long long abs_diff(const std::vector<yr::u8>& a, const std::vector<yr::u8>& b) {
    REQUIRE(a.size() == b.size());
    long long d = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (i % 4u != 3u) d += std::abs(int(a[i]) - int(b[i]));
    }
    return d;
}

constexpr int kFrames = 6;

} // namespace

TEST_CASE("Runtime weather: a settled clear Weather is bit-identical to no Weather", "[runtime][weather][phase-b3][gpu]") {
    TempDirGuard tmp;
    Session base(write_scene(tmp.dir, "base", ""));
    if (!base.ok) SKIP("Headless Vulkan runtime unavailable");
    base.frames(kFrames);
    const auto base_img = base.read();

    Session clear(write_scene(tmp.dir, "clear", R"(,
    { "id": "Weather", "components": { "Weather": { "state": "clear" } } })"));
    REQUIRE(clear.ok);
    clear.frames(kFrames);
    CHECK_FALSE(clear.ran("weather_particles"));
    const bool same = clear.read() == base_img;
    CHECK(same);
    CHECK(clear.rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("Runtime weather: weather.set drives particles, fog, wind and sun; weather.get reports them",
          "[runtime][weather][phase-b3][gpu]") {
    TempDirGuard tmp;
    Session s(write_scene(tmp.dir, "mcp", ""));
    if (!s.ok) SKIP("Headless Vulkan runtime unavailable");
    s.frames(kFrames);
    const auto clear_img = s.read();
    CHECK_FALSE(parse(s.call("weather.get", "{}")).exists);

    // Bad input is rejected without touching the scene.
    CHECK_FALSE(s.rt.mcp_registry().invoke("weather.set", R"({"state":"hail"})").has_value());
    CHECK_FALSE(s.rt.mcp_registry().invoke("weather.set", R"({"state":"rain","intensity":2})").has_value());

    SECTION("rain now: particles drawn, sun dimmed, ground wet, image changes, back to clear restores it") {
        const WeatherGet set = parse(s.call("weather.set", R"({"state":"rain","transition_s":0})"));
        CHECK(set.exists);
        CHECK(set.entity == "Weather");
        CHECK(set.weather.rain == 1.0f);
        CHECK(set.weather.wetness == 1.0f);
        CHECK(set.frame_pending); // derived values still describe the clear frame before the call
        CHECK(set.rain_particles == 0u);
        s.frames(kFrames);
        CHECK(s.ran("weather_particles"));
        const WeatherGet g = parse(s.call("weather.get", "{}"));
        CHECK_FALSE(g.frame_pending);
        CHECK(g.rain_particles > 1000u);
        CHECK(g.mote_particles == 0u);
        CHECK(g.sun_scale < 0.3f);
        CHECK(g.wind_strength > 0.0f); // rain brings a breeze even without WindSettings
        CHECK(g.fog_density > 0.001f);
        CHECK(abs_diff(s.read(), clear_img) > static_cast<long long>(kW * kH)); // clearly visible

        (void)s.call("weather.set", R"({"state":"clear","transition_s":0})");
        s.frames(40); // TAA history settles
        CHECK_FALSE(s.ran("weather_particles"));
        // Same frame count without any weather (TAA jitter / noise phases match): no trace is left.
        Session ref(write_scene(tmp.dir, "ref", ""));
        REQUIRE(ref.ok);
        ref.frames(2 * kFrames + 40);
        const auto after = s.read();
        const auto expect = ref.read();
        int max_diff = 0;
        for (std::size_t i = 0; i < after.size(); ++i) {
            if (i % 4u != 3u) max_diff = (std::max)(max_diff, std::abs(int(after[i]) - int(expect[i])));
        }
        // What is left is the last TAA / dynamic-sky IBL history of the rain decaying (a few LSB).
        INFO("abs diff after clearing: " << abs_diff(after, expect) << ", max " << max_diff);
        CHECK(max_diff <= 2);
    }

    SECTION("fog: denser froxel fog and fog motes") {
        (void)s.call("weather.set", R"({"state":"fog","intensity":1,"transition_s":0})");
        s.frames(kFrames);
        const WeatherGet g = parse(s.call("weather.get", "{}"));
        CHECK(g.fog_density > 0.02f);
        CHECK(g.mote_particles > 1000u);
        CHECK(g.rain_particles == 0u);
    }

    SECTION("storm over a transition: weights follow the simulation clock") {
        (void)s.call("weather.set", R"({"state":"storm","transition_s":2,"particle_density":0.5})");
        REQUIRE(s.rt.step_simulation(60, 1.0f / 60.0f, 1).has_value()); // 1 s of a 2 s blend
        WeatherGet g = parse(s.call("weather.get", "{}"));
        CHECK(g.weather.rain > 0.4f);
        CHECK(g.weather.rain < 0.6f);
        CHECK(g.weather.wetness < g.weather.rain); // the ground lags
        REQUIRE(s.rt.step_simulation(90, 1.0f / 60.0f, 1).has_value());
        s.frames(2);
        g = parse(s.call("weather.get", "{}"));
        CHECK(g.weather.rain == 1.0f);
        CHECK(g.leaf_particles > 0u);
        CHECK(g.rain_particles <= g.particle_capacity / 2u); // density 0.5
        CHECK(g.wind_strength > 1.5f); // a gale on a still scene (default WindSettings, ~1.9x capped for foliage cost)
    }

    SECTION("audio_beds adds the proc:rain / proc:wind ambience once") {
        (void)s.call("weather.set", R"({"state":"wind","audio_beds":true})");
        (void)s.call("weather.set", R"({"state":"wind","audio_beds":true})");
        const WeatherGet g = parse(s.call("weather.get", "{}"));
        CHECK(g.audio_beds.size() == 2u);
        auto bed = s.rt.world().raw().lookup("WeatherRainBed");
        REQUIRE(bed.is_valid());
        CHECK(bed.get<yr::ecs::AmbientLayer>().clip == "proc:rain");
        CHECK(bed.get<yr::ecs::AmbientLayer>().parameter == "weather.rain");
    }
    CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
}
