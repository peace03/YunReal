// Item 181 dynamic weather blend math (see weather.hpp). Constants are tuned on path D (forest,
// dusk) and the MS1 coast (FFT ocean); docs/experiments/phase_b3/LOG.md.
#include "yunreal/ecs/weather.hpp"

#include <flecs.h>

#include <algorithm>
#include <cmath>

namespace yr::ecs {

namespace {

[[nodiscard]] f32 lerp(f32 a, f32 b, f32 t) noexcept { return a + (b - a) * t; }
[[nodiscard]] f32 unit(f32 v) noexcept { return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f; }

/// Moves `v` toward `target` by at most `step` (step < 0: jump).
[[nodiscard]] f32 approach(f32 v, f32 target, f32 step) noexcept {
    if (!(step >= 0.0f) || !std::isfinite(step)) return target;
    return v < target ? (std::min)(v + step, target) : (std::max)(v - step, target);
}

/// How overcast the sky is: rain and fog close it, wind breaks a clear sky up a little.
[[nodiscard]] f32 overcast(const WeatherMix& m) noexcept {
    return unit((std::max)(m.rain, 0.8f * m.fog) + 0.3f * m.wind * (1.0f - m.rain));
}

} // namespace

std::optional<std::array<f32, 3>> weather_targets(std::string_view state, f32 intensity) noexcept {
    const f32 k = unit(intensity);
    if (state == "clear") return std::array<f32, 3>{0.0f, 0.0f, 0.0f};
    if (state == "fog") return std::array<f32, 3>{k, 0.0f, 0.0f};
    if (state == "rain") return std::array<f32, 3>{0.0f, k, 0.2f * k};
    if (state == "wind") return std::array<f32, 3>{0.0f, 0.0f, k};
    if (state == "storm") return std::array<f32, 3>{0.0f, k, 0.85f * k};
    return std::nullopt;
}

bool is_weather_state(std::string_view state) noexcept { return weather_targets(state, 1.0f).has_value(); }

void advance_weather(Weather& w, f32 dt) noexcept {
    const auto target = weather_targets(w.state, w.intensity);
    if (!target || !(dt >= 0.0f) || !std::isfinite(dt)) return;
    w.fog = unit(w.fog);
    w.rain = unit(w.rain);
    w.wind = unit(w.wind);
    w.wetness = unit(w.wetness);
    const bool jump = !(w.transition_s > 0.0f) || !std::isfinite(w.transition_s);
    const f32 step = jump ? -1.0f : dt / w.transition_s;
    w.fog = approach(w.fog, (*target)[0], step);
    w.rain = approach(w.rain, (*target)[1], step);
    w.wind = approach(w.wind, (*target)[2], step);
    // Ground wetness follows the falling rain: wets in ~30 s, dries in ~2 min.
    const f32 wet_step = jump ? -1.0f : dt / (w.rain > w.wetness ? kWeatherWetSeconds : kWeatherDrySeconds);
    w.wetness = approach(w.wetness, w.rain, wet_step);
}

void settle_weather(Weather& w) noexcept {
    const auto target = weather_targets(w.state, w.intensity);
    if (!target) return;
    w.fog = (*target)[0];
    w.rain = (*target)[1];
    w.wind = (*target)[2];
    w.wetness = w.rain;
}

WeatherMix weather_mix(const Weather& w) noexcept {
    if (!w.enabled) return {};
    return {.fog = unit(w.fog),
            .rain = unit(w.rain),
            .wind = unit(w.wind),
            .wetness = unit(w.wetness),
            .particles = w.particles,
            .particle_density = unit(w.particle_density)};
}

std::optional<WeatherMix> active_weather(flecs::world& world) {
    std::optional<WeatherMix> out;
    bool found = false;
    world.each([&](const Weather& w) {
        if (found || !w.enabled) return;
        found = true;
        if (const WeatherMix m = weather_mix(w); m.active()) out = m;
    });
    return out;
}

void apply_weather(SkyAtmosphere& sky, const WeatherMix& m) noexcept {
    if (!m.active()) return;
    const f32 o = overcast(m);
    const f32 grey = (std::max)(m.rain, m.fog);
    sky.cloud_coverage = lerp(sky.cloud_coverage, (std::max)(sky.cloud_coverage, 0.97f), o);
    sky.cloud_type = lerp(sky.cloud_type, (std::min)(sky.cloud_type, 0.08f), grey);
    sky.cloud_density *= 1.0f + 1.5f * m.rain + 0.5f * m.fog;
    sky.cloud_wind[0] *= 1.0f + 2.0f * m.wind;
    sky.cloud_wind[1] *= 1.0f + 2.0f * m.wind;
    sky.mie_scattering *= 1.0f + 8.0f * m.fog + 1.0f * m.rain;
    sky.sky_intensity *= (1.0f - 0.35f * m.rain) * (1.0f - 0.15f * m.fog);
    // The deck hides the sun from the air below it too: dimmer sky light, IBL and aerial haze (the
    // atmosphere model itself has no cloud occlusion), so a rainy sunset is not a golden one.
    sky.sun_intensity *= (1.0f - 0.6f * m.rain) * (1.0f - 0.35f * m.fog);
    // Overcast light loses the blue of a clear sky.
    const std::array<f32, 3> overcast_tint{1.0f, 0.97f, 0.9f};
    for (usize i = 0; i < 3u; ++i) sky.sky_tint[i] *= lerp(1.0f, overcast_tint[i], 0.8f * grey);
}

f32 weather_cloud_overcast(const WeatherMix& m) noexcept {
    if (!m.active()) return 0.0f;
    return unit((std::max)(m.rain, m.fog));
}

f32 weather_sun_scale(const WeatherMix& m) noexcept {
    if (!m.active()) return 1.0f;
    return (1.0f - 0.85f * m.rain) * (1.0f - 0.6f * m.fog) * (1.0f - 0.1f * m.wind);
}

void apply_weather(PostProcessVolume& vol, const WeatherMix& m) noexcept {
    if (!m.active()) return;
    vol.fog_density += 0.02f * m.fog + 0.003f * m.rain;
    vol.fog_height_falloff = lerp(vol.fog_height_falloff, (std::min)(vol.fog_height_falloff, 0.02f), m.fog);
}

void apply_weather(WindSettings& wind, const WeatherMix& m) noexcept {
    if (!m.active() || !(m.wind > 0.0f || m.rain > 0.0f)) return;
    wind.enabled = true; // an explicit weather request moves the foliage even where the scene keeps it still
    // Foliage G-Buffer cost grows with the sway strength (not with gusts or the gust scroll): path D
    // +0.28 ms at 1.1, +0.47 ms at 1.5, +0.8 ms at 2.6 against the authored 0.6 (phase_b3 LOG.md). A
    // gale stays near 1.9x the calm strength; the faster gust scroll and stronger gusts sell the rest.
    wind.strength = wind.strength * (1.0f + 0.5f * m.wind) + 0.25f * m.wind + 0.05f * m.rain;
    wind.gust_strength = lerp(wind.gust_strength, (std::max)(wind.gust_strength, 0.75f), m.wind);
    wind.scroll_speed *= 1.0f + 1.5f * m.wind;
}

void apply_weather(SurfaceWetness& wet, const WeatherMix& m) noexcept {
    if (!m.active() || !(m.wetness > 0.0f || m.rain > 0.0f)) return;
    wet.enabled = true;
    wet.wetness = (std::max)(wet.wetness, 0.85f * m.wetness);
    wet.puddle_coverage = (std::max)(wet.puddle_coverage, 0.45f * m.wetness);
    wet.rain_intensity = (std::max)(wet.rain_intensity, m.rain);
}

WaterWeather weather_water(const WaterSurface& water, const WeatherMix& m) noexcept {
    const f32 base_wind = std::isfinite(water.wind_speed_mps) ? (std::max)(water.wind_speed_mps, 0.0f) : 0.0f;
    const f32 base_chop = std::isfinite(water.choppiness) ? (std::max)(water.choppiness, 0.0f) : 0.0f;
    if (!m.active()) return {.wind_speed_mps = base_wind, .choppiness = base_chop};
    // Strong wind = a gale (20 m/s, Beaufort 8); rain squalls add a little.
    const f32 wind = lerp(base_wind, (std::max)(base_wind, 20.0f), m.wind) + 3.0f * m.rain;
    const f32 chop = (std::min)(base_chop + 0.6f * m.wind + 0.15f * m.rain, (std::max)(base_chop, 1.5f));
    return {.wind_speed_mps = wind, .choppiness = chop};
}

} // namespace yr::ecs
