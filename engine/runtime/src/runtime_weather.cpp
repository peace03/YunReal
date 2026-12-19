// Item 181 dynamic weather (runtime side): advances every Weather by the simulation step, builds the
// weather particles at scene activation, feeds the audio ambience parameters and serves the MCP
// weather.set / weather.get tools. The per-frame application to the sky, fog, wind, wetness and
// water lives next to each consumer (runtime_frame / _foliage / _grass / _water.cpp).
#include "runtime_internal.hpp"

#include "yunreal/core/log.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/weather.hpp"

#include <glaze/glaze.hpp>

#include <cmath>
#include <optional>
#include <string>

namespace yr::runtime {

namespace weather_detail {

struct WeatherSetParams {
    std::string state;
    std::optional<f32> intensity;
    std::optional<f32> transition_s;
    std::optional<bool> particles;
    std::optional<f32> particle_density;
    std::optional<bool> audio_beds;
    std::optional<bool> enabled;
};

struct WeatherGetResponse {
    bool ok = true;
    bool exists = false;
    std::string entity;
    ecs::Weather weather{};
    /// true right after weather.set: the derived values and particle counts below are still those of
    /// the last rendered frame (the previous weather) until the next frame is rendered.
    bool frame_pending = false;
    /// Derived in the last rendered frame: what the consumers received.
    f32 fog_density = 0.0f;
    f32 wind_strength = 0.0f;
    f32 sun_scale = 1.0f;
    f32 water_wind_mps = 0.0f;
    u32 rain_particles = 0;
    u32 mote_particles = 0;
    u32 leaf_particles = 0;
    u32 particle_capacity = 0;
    std::vector<std::string> audio_beds;
};

constexpr glz::opts kLenient{.error_on_unknown_keys = false};

[[nodiscard]] bool finite_in(f32 v, f32 lo, f32 hi) noexcept { return std::isfinite(v) && v >= lo && v <= hi; }

} // namespace weather_detail

void EngineRuntime::Impl::advance_weather(f32 dt) {
    world.raw().each([dt](ecs::Weather& w) { ecs::advance_weather(w, dt); });
}

#ifdef YR_RUNTIME_HAS_PHASE3
bool EngineRuntime::Impl::ensure_weather_particles() {
    if (weather_particles.initialized()) return true;
    if (weather_particles_failed || !config.enable_particles || !device) return false;
    if (auto r = weather_particles.initialize(*device); !r) {
        weather_particles_failed = true;
        log_warn("Weather particles unavailable (Weather keeps the sky, fog, wind and wetness): " + describe(r.error()));
        return false;
    }
    return true;
}
#endif

void EngineRuntime::Impl::update_weather_audio() {
#ifdef YR_RUNTIME_HAS_PHASE3
    const ecs::WeatherMix m = ecs::active_weather(world.raw()).value_or(ecs::WeatherMix{});
    const std::array<f32, 4> values{m.rain, m.wind, m.fog, m.wetness};
    static constexpr std::array<const char*, 4> kNames{"weather.rain", "weather.wind", "weather.fog", "weather.wetness"};
    for (usize i = 0; i < values.size(); ++i) {
        // Only changes go to the audio thread (one command each, no per-step traffic when settled).
        if (values[i] != weather_audio_params[i]) {
            audio_engine.set_ambience_parameter(kNames[i], values[i]);
            weather_audio_params[i] = values[i];
        }
    }
#endif
}

Result<std::string> EngineRuntime::Impl::weather_get_json() {
    weather_detail::WeatherGetResponse resp;
    world.raw().each([&](flecs::entity e, const ecs::Weather& w) {
        if (resp.exists) return;
        resp.exists = true;
        resp.entity = std::string(e.name().c_str());
        resp.weather = w;
    });
    resp.frame_pending = weather_frame_pending;
    resp.fog_density = weather_frame_info.fog_density;
    resp.wind_strength = weather_frame_info.wind_strength;
    resp.sun_scale = weather_frame_info.sun_scale;
    resp.water_wind_mps = weather_frame_info.water_wind_mps;
#ifdef YR_RUNTIME_HAS_PHASE3
    const render::WeatherParticleStats s = weather_particles.stats();
    resp.rain_particles = s.rain;
    resp.mote_particles = s.motes;
    resp.leaf_particles = s.leaves;
    resp.particle_capacity = s.capacity;
#endif
    world.raw().each([&](flecs::entity e, const ecs::AmbientLayer& layer) {
        if (layer.parameter.starts_with("weather.")) resp.audio_beds.emplace_back(e.name().c_str());
    });
    std::string out;
    if (glz::write_json(resp, out)) return make_error(ErrorCode::ParseError, "Failed to serialize weather.get.");
    return out;
}

Result<std::string> EngineRuntime::Impl::weather_set_json(std::string_view params) {
    weather_detail::WeatherSetParams p;
    if (!params.empty() && glz::read<weather_detail::kLenient>(p, params)) {
        return make_error(ErrorCode::ParseError, "Failed to parse weather.set parameters.");
    }
    if (!ecs::is_weather_state(p.state)) {
        return make_error(ErrorCode::InvalidArgument, "weather.set: state must be clear | fog | rain | wind | storm.",
                          p.state);
    }
    using weather_detail::finite_in;
    if ((p.intensity && !finite_in(*p.intensity, 0.0f, 1.0f)) ||
        (p.particle_density && !finite_in(*p.particle_density, 0.0f, 1.0f)) ||
        (p.transition_s && !finite_in(*p.transition_s, 0.0f, 3600.0f))) {
        return make_error(ErrorCode::InvalidArgument,
                          "weather.set: intensity and particle_density must be 0-1, transition_s 0-3600.");
    }
    flecs::world& w = world.raw();
    flecs::entity target;
    w.each([&](flecs::entity e, const ecs::Weather&) {
        if (!target.is_valid()) target = e;
    });
    if (!target.is_valid()) target = w.entity("Weather");
    ecs::Weather weather = target.has<ecs::Weather>() ? target.get<ecs::Weather>() : ecs::Weather{};
    weather.state = p.state;
    if (p.intensity) weather.intensity = *p.intensity;
    if (p.transition_s) weather.transition_s = *p.transition_s;
    if (p.particles) weather.particles = *p.particles;
    if (p.particle_density) weather.particle_density = *p.particle_density;
    if (p.enabled) weather.enabled = *p.enabled;
    if (!(weather.transition_s > 0.0f)) ecs::settle_weather(weather);
    target.set<ecs::Weather>(weather);
    weather_frame_pending = true;

    if (p.audio_beds.value_or(false)) {
        const auto has_bed = [&](std::string_view param) {
            bool found = false;
            w.each([&](const ecs::AmbientLayer& l) { found = found || l.parameter == param; });
            return found;
        };
        // proc: drives (rain intensity, wind strength) follow the weather through the audio gather;
        // the parameter gates the bed so a clear sky stays silent.
        const auto add_bed = [&](const char* name, const char* clip, const char* param, f32 volume) {
            if (has_bed(param)) return;
            w.entity(name).set<ecs::AmbientLayer>(
                {.clip = clip, .volume = volume, .parameter = param, .range_min = 0.02f, .range_max = 1.0f,
                 .fade_width = 0.05f, .fade_seconds = 1.5f});
        };
        add_bed("WeatherRainBed", "proc:rain", "weather.rain", 0.8f);
        add_bed("WeatherWindBed", "proc:wind", "weather.wind", 0.7f);
    }
#ifdef YR_RUNTIME_HAS_PHASE3
    // Pipelines now, at the tool call, never on the frame the weather starts.
    (void)ensure_weather_particles();
#endif
    return weather_get_json();
}

} // namespace yr::runtime
