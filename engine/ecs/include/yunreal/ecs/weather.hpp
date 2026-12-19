#pragma once

// Item 181 dynamic weather: pure blend math shared by the runtime (sky, sun, fog, wind, water,
// wetness, particles) and the audio gather (procedural rain / wind drive). Every apply_weather()
// works on a per-frame copy of an authored component and leaves it bit-identical when the mix is
// inactive (all weights 0).

#include "yunreal/core/types.hpp"
#include "yunreal/ecs/components.hpp"

#include <array>
#include <optional>
#include <string_view>

namespace flecs {
struct world;
}

namespace yr::ecs {

/// Sanitized live weights (0-1) of the first enabled Weather.
struct WeatherMix {
    f32 fog = 0.0f;
    f32 rain = 0.0f;
    f32 wind = 0.0f;
    f32 wetness = 0.0f;
    bool particles = true;
    f32 particle_density = 1.0f;

    [[nodiscard]] bool active() const noexcept { return fog > 0.0f || rain > 0.0f || wind > 0.0f || wetness > 0.0f; }
};

/// Target weights (fog, rain, wind) of a state name at `intensity`; nullopt for an unknown state.
[[nodiscard]] std::optional<std::array<f32, 3>> weather_targets(std::string_view state, f32 intensity) noexcept;
[[nodiscard]] bool is_weather_state(std::string_view state) noexcept;

/// Ground wetness time constants (s): wetting under full rain, drying once it stops.
inline constexpr f32 kWeatherWetSeconds = 30.0f;
inline constexpr f32 kWeatherDrySeconds = 120.0f;

/// Moves the live weights toward the target by dt (a full 0 -> 1 blend takes transition_s; <= 0
/// jumps). Ground wetness follows the rain weight with its own wet/dry rates (jumps with it when
/// transition_s <= 0). Unknown states and non-finite inputs keep the weights as they are.
void advance_weather(Weather& w, f32 dt) noexcept;
/// Sets the live weights to the target at once (wetness = rain).
void settle_weather(Weather& w) noexcept;

[[nodiscard]] WeatherMix weather_mix(const Weather& w) noexcept;
/// First enabled Weather in the world; nullopt when there is none or its mix is inactive.
[[nodiscard]] std::optional<WeatherMix> active_weather(flecs::world& world);

/// Sky: cloud cover / type / density / drift, haze (Mie), sky brightness.
void apply_weather(SkyAtmosphere& sky, const WeatherMix& m) noexcept;
/// Direct sun illuminance scale (overcast, fog).
[[nodiscard]] f32 weather_sun_scale(const WeatherMix& m) noexcept;
/// How grey the cloud deck's ambient turns (rain / fog close the deck); 0 without weather.
[[nodiscard]] f32 weather_cloud_overcast(const WeatherMix& m) noexcept;
/// Froxel fog density (absolute m^-1 added) and height falloff.
void apply_weather(PostProcessVolume& vol, const WeatherMix& m) noexcept;
/// Wind strength, gusts and gust scroll speed (foliage Pivot wind, grass, audio).
void apply_weather(WindSettings& wind, const WeatherMix& m) noexcept;
/// Ground darkening, puddles and rain ripples.
void apply_weather(SurfaceWetness& wet, const WeatherMix& m) noexcept;
/// Water: effective wind (m/s) for whitecaps / audio and the choppiness; the wave amplitude scale
/// needs the spectrum and is computed by the renderer side (runtime_water.cpp).
struct WaterWeather {
    f32 wind_speed_mps = 0.0f;
    f32 choppiness = 0.0f;
};
[[nodiscard]] WaterWeather weather_water(const WaterSurface& water, const WeatherMix& m) noexcept;

} // namespace yr::ecs
