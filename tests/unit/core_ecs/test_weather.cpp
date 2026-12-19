// Item 181 dynamic weather: blend math, no-op guarantee of a settled clear sky, scene codec and schema.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/core/source_path.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/ecs/weather.hpp"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace {

template <class T>
bool same_bytes(const T& a, const T& b) {
    static_assert(std::is_trivially_copyable_v<T>);
    return std::memcmp(&a, &b, sizeof(T)) == 0;
}

std::string read_repo_schema() {
    auto p = yr::source_path(__FILE__).parent_path();
    for (int i = 0; i < 6 && !std::filesystem::exists(p / "schemas"); ++i) p = p.parent_path();
    std::ifstream f(p / "schemas" / "yun.scene.schema.json");
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

} // namespace

using Catch::Approx;
using yr::ecs::Weather;
using yr::ecs::WeatherMix;

TEST_CASE("Weather targets per state scale with intensity", "[ecs][weather]") {
    CHECK(yr::ecs::weather_targets("clear", 1.0f) == std::array<float, 3>{0.0f, 0.0f, 0.0f});
    CHECK(yr::ecs::weather_targets("fog", 0.5f) == std::array<float, 3>{0.5f, 0.0f, 0.0f});
    CHECK((*yr::ecs::weather_targets("rain", 1.0f))[1] == 1.0f);
    CHECK((*yr::ecs::weather_targets("wind", 0.25f))[2] == 0.25f);
    const auto storm = *yr::ecs::weather_targets("storm", 1.0f);
    CHECK(storm[1] == 1.0f);
    CHECK(storm[2] > 0.5f);
    CHECK((*yr::ecs::weather_targets("rain", 7.0f))[1] == 1.0f); // intensity clamped
    CHECK_FALSE(yr::ecs::weather_targets("snow", 1.0f).has_value());
    CHECK_FALSE(yr::ecs::is_weather_state(""));
}

TEST_CASE("advance_weather blends linearly over transition_s and jumps at 0", "[ecs][weather]") {
    Weather w{.state = "fog", .intensity = 1.0f, .transition_s = 10.0f};
    yr::ecs::advance_weather(w, 2.5f);
    CHECK(w.fog == Approx(0.25f));
    for (int i = 0; i < 10; ++i) yr::ecs::advance_weather(w, 1.0f);
    CHECK(w.fog == 1.0f); // never overshoots
    w.state = "rain";
    yr::ecs::advance_weather(w, 5.0f);
    CHECK(w.fog == Approx(0.5f));
    CHECK(w.rain == Approx(0.5f));
    CHECK(w.wind == Approx(0.2f)); // rain brings a breeze: target 0.2, reached
    // Ground wetness lags the rain (wets over ~30 s).
    CHECK(w.wetness > 0.0f);
    CHECK(w.wetness < w.rain);

    Weather jump{.state = "storm", .transition_s = 0.0f};
    yr::ecs::advance_weather(jump, 0.016f);
    CHECK(jump.rain == 1.0f);
    CHECK(jump.wetness == 1.0f);

    // Bad input keeps the state.
    Weather bad{.state = "hail", .fog = 0.3f};
    yr::ecs::advance_weather(bad, 1.0f);
    CHECK(bad.fog == 0.3f);
}

TEST_CASE("Ground wetness dries slower than it wets", "[ecs][weather]") {
    Weather w{.state = "rain", .transition_s = 0.0f};
    yr::ecs::settle_weather(w);
    REQUIRE(w.wetness == 1.0f);
    w.state = "clear";
    w.transition_s = 1.0f;
    yr::ecs::advance_weather(w, 1.0f); // rain stops within a second
    CHECK(w.rain == 0.0f);
    CHECK(w.wetness == Approx(1.0f - 1.0f / yr::ecs::kWeatherDrySeconds));
    for (int i = 0; i < 200; ++i) yr::ecs::advance_weather(w, 1.0f);
    CHECK(w.wetness == 0.0f);
}

TEST_CASE("A settled clear Weather leaves every component bit-identical", "[ecs][weather]") {
    const WeatherMix clear = yr::ecs::weather_mix(Weather{});
    CHECK_FALSE(clear.active());
    const WeatherMix disabled = yr::ecs::weather_mix(Weather{.enabled = false, .rain = 1.0f});
    CHECK_FALSE(disabled.active());

    yr::ecs::SkyAtmosphere sky{.cloud_enabled = true, .cloud_coverage = 0.3f};
    const auto sky0 = sky;
    yr::ecs::apply_weather(sky, clear);
    CHECK(sky.cloud_coverage == sky0.cloud_coverage);
    CHECK(sky.mie_scattering == sky0.mie_scattering);
    CHECK(sky.sky_tint == sky0.sky_tint);
    CHECK(yr::ecs::weather_sun_scale(clear) == 1.0f);

    yr::ecs::PostProcessVolume vol;
    const auto vol0 = vol;
    yr::ecs::apply_weather(vol, clear);
    CHECK(vol.fog_density == vol0.fog_density);
    CHECK(vol.fog_height_falloff == vol0.fog_height_falloff);

    yr::ecs::WindSettings wind{.enabled = false};
    const auto wind0 = wind;
    yr::ecs::apply_weather(wind, clear);
    CHECK(same_bytes(wind, wind0));

    yr::ecs::SurfaceWetness wet;
    const auto wet0 = wet;
    yr::ecs::apply_weather(wet, clear);
    CHECK(same_bytes(wet, wet0));

    const yr::ecs::WaterSurface water;
    const auto ww = yr::ecs::weather_water(water, clear);
    CHECK(ww.wind_speed_mps == water.wind_speed_mps);
    CHECK(ww.choppiness == water.choppiness);
}

TEST_CASE("Weather drives sky, sun, fog, wind, wetness and water in the expected direction", "[ecs][weather]") {
    const WeatherMix rain{.rain = 1.0f, .wind = 0.2f, .wetness = 1.0f};
    yr::ecs::SkyAtmosphere sky{.cloud_coverage = 0.3f};
    const auto sky0 = sky;
    yr::ecs::apply_weather(sky, rain);
    CHECK(sky.cloud_coverage > 0.9f);
    CHECK(sky.mie_scattering > sky0.mie_scattering);
    CHECK(sky.sky_intensity < sky0.sky_intensity);
    CHECK(sky.sun_intensity < sky0.sun_intensity);
    CHECK(yr::ecs::weather_sun_scale(rain) < 0.25f);
    CHECK(yr::ecs::weather_cloud_overcast(rain) == 1.0f);
    CHECK(yr::ecs::weather_cloud_overcast(WeatherMix{}) == 0.0f);

    const WeatherMix fog{.fog = 1.0f};
    yr::ecs::PostProcessVolume vol{.fog_density = 0.0004f};
    yr::ecs::apply_weather(vol, fog);
    CHECK(vol.fog_density == Approx(0.0204f));
    CHECK(vol.fog_height_falloff <= 0.02f);

    // A still scene (wind disabled) moves in a gale; the strength grows past the authored one.
    const WeatherMix gale{.wind = 1.0f};
    yr::ecs::WindSettings wind{.strength = 0.6f, .gust_strength = 0.4f, .enabled = false};
    yr::ecs::apply_weather(wind, gale);
    CHECK(wind.enabled);
    CHECK(wind.strength > 1.1f);
    CHECK(wind.gust_strength >= 0.75f);

    yr::ecs::SurfaceWetness wet{.wetness = 0.1f, .puddle_coverage = 0.0f, .rain_intensity = 0.0f, .enabled = false};
    yr::ecs::apply_weather(wet, rain);
    CHECK(wet.enabled);
    CHECK(wet.wetness == Approx(0.85f));
    CHECK(wet.puddle_coverage > 0.4f);
    CHECK(wet.rain_intensity == 1.0f);

    yr::ecs::WaterSurface sea;
    sea.wind_speed_mps = 9.0f;
    sea.choppiness = 0.6f;
    const auto ww = yr::ecs::weather_water(sea, gale);
    CHECK(ww.wind_speed_mps == Approx(20.0f));
    CHECK(ww.choppiness == Approx(1.2f));
}

TEST_CASE("Weather round-trips through the scene codec and the schema lists every field", "[ecs][weather][schema]") {
    yr::ecs::World world;
    const std::string json = R"({"version":"1.0","entities":[{"id":"sky_weather","components":{
        "Weather":{"state":"storm","intensity":0.7,"transition_s":5.0,"particle_density":0.5,"rain":0.4,"wetness":0.2}}}]})";
    REQUIRE(yr::ecs::load_scene_json(world, json).has_value());
    auto e = world.raw().lookup("sky_weather");
    REQUIRE(e.has<Weather>());
    CHECK(e.get<Weather>().state == "storm");
    CHECK(e.get<Weather>().rain == 0.4f);
    CHECK(e.get<Weather>().particles); // default kept

    auto active = yr::ecs::active_weather(world.raw());
    REQUIRE(active.has_value());
    CHECK(active->rain == 0.4f);

    auto saved = yr::ecs::save_scene_json(world, yr::ecs::SceneSettings{});
    REQUIRE(saved.has_value());
    yr::ecs::World world2;
    REQUIRE(yr::ecs::load_scene_json(world2, *saved).has_value());
    const Weather& w2 = world2.raw().lookup("sky_weather").get<Weather>();
    CHECK(w2.intensity == 0.7f);
    CHECK(w2.transition_s == 5.0f);
    CHECK(w2.particle_density == 0.5f);
    CHECK(w2.wetness == 0.2f);

    const std::string schema = read_repo_schema();
    REQUIRE(schema.find("\"Weather\": {") != std::string::npos);
    for (const char* field : {"state", "intensity", "transition_s", "particles", "particle_density", "enabled", "fog",
                              "rain", "wind", "wetness"}) {
        CHECK(schema.find(std::string("\"") + field + "\":") != std::string::npos);
    }
}
