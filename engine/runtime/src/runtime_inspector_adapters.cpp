// Item 229 (Phase F3-A): runtime subsystem adapters for yr::inspector (SubsystemBrowser MIT pattern).
// Every adapter is a non-owning view over EngineRuntime::Impl and reads/writes live state strictly
// on demand (zero per-frame overhead).

#include "runtime_internal.hpp"
#include "runtime_inspector_state.hpp"
#include "runtime_narrative_state.hpp"

#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/weather.hpp"
#include "yunreal/inspector/subsystem_inspector.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace yr::runtime {

void EngineRuntime::Impl::install_inspector_adapters() {
    if (!inspector_rt) return;
    using namespace inspector;
    using ImplRef = EngineRuntime::Impl;

    auto summarize = [](const SubsystemSnapshot& snap) -> SubsystemInfo {
        u32 writable = 0;
        for (const PropertyEntry& p : snap.properties) {
            if (p.writable) ++writable;
        }
        return SubsystemInfo{
            .id = snap.id,
            .display_name = snap.display_name,
            .category = snap.category,
            .description = snap.description,
            .active = snap.active,
            .initialized = snap.initialized,
            .property_count = static_cast<u32>(snap.properties.size()),
            .writable_count = writable,
        };
    };

    struct AdapterBase : ISubsystemAdapter {
        static SubsystemInfo make_info(const SubsystemSnapshot& snap) {
            u32 writable = 0;
            for (const PropertyEntry& p : snap.properties) {
                if (p.writable) ++writable;
            }
            return SubsystemInfo{
                .id = snap.id,
                .display_name = snap.display_name,
                .category = snap.category,
                .description = snap.description,
                .active = snap.active,
                .initialized = snap.initialized,
                .property_count = static_cast<u32>(snap.properties.size()),
                .writable_count = writable,
            };
        }
        SubsystemInfo info() const override { return make_info(snapshot()); }
    };
    (void)summarize;

    class PhysicsAdapter final : public AdapterBase {
    public:
        explicit PhysicsAdapter(ImplRef& impl) : impl_(impl) {}
        std::string_view id() const noexcept override { return "physics"; }

    SubsystemSnapshot snapshot() const override {
        SubsystemSnapshot s{.id = "physics",
                            .display_name = "Jolt Physics",
                            .category = "Simulation",
                            .description = "Deterministic Jolt rigid bodies, constraints, gravity, and stepping"};
#ifdef YR_RUNTIME_HAS_PHASE3
        s.initialized = impl_.physics_initialized;
        s.active = impl_.physics_initialized;
        const physics::PhysicsStats st = impl_.physics_initialized ? impl_.physics_world.stats() : physics::PhysicsStats{};
        const Vec3 g = impl_.physics_initialized
                           ? impl_.physics_world.gravity()
                           : Vec3(impl_.active_settings.gravity[0], impl_.active_settings.gravity[1],
                                  impl_.active_settings.gravity[2]);
        const u64 hash = impl_.physics_initialized ? impl_.physics_world.state_hash() : 0ull;
        s.properties = {
            {.key = "initialized", .label = "Initialized", .type = "bool", .value = format_bool(s.initialized)},
            {.key = "bodies", .label = "Bodies", .type = "int", .value = std::to_string(st.bodies)},
            {.key = "dynamic_bodies", .label = "Dynamic Bodies", .type = "int", .value = std::to_string(st.dynamic_bodies)},
            {.key = "active_bodies", .label = "Active (Awake) Bodies", .type = "int", .value = std::to_string(st.active_bodies)},
            {.key = "constraints", .label = "Constraints", .type = "int", .value = std::to_string(st.constraints)},
            {.key = "max_linear_speed", .label = "Max Linear Speed", .type = "float", .value = format_f64(st.max_linear_speed, 3), .unit = "m/s"},
            {.key = "max_angular_speed", .label = "Max Angular Speed", .type = "float", .value = format_f64(st.max_angular_speed, 3), .unit = "rad/s"},
            {.key = "non_finite", .label = "Non-Finite Pose", .type = "bool", .value = format_bool(st.non_finite)},
            {.key = "step_ms", .label = "Last Step CPU", .type = "float", .value = format_f64(impl_.physics_step_ms, 4), .unit = "ms"},
            {.key = "state_hash", .label = "Deterministic State Hash", .type = "string", .value = std::to_string(hash)},
            {.key = "gravity",
             .label = "World Gravity",
             .type = "vec3",
             .value = format_vec3({g.x, g.y, g.z}, 3),
             .writable = true,
             .unit = "m/s^2",
             .description = "Live Jolt world gravity vector"},
            {.key = "render_interpolation",
             .label = "Render Interpolation",
             .type = "bool",
             .value = format_bool(impl_.render_interpolation),
             .writable = true,
             .description = "Interpolate dynamic body renders between fixed physics steps"},
        };
#else
        s.notes.push_back("Phase 3 physics subsystem disabled at compile time.");
#endif
        return s;
    }

    Result<PropertyChange> set_property(std::string_view key, std::string_view value) override {
#ifdef YR_RUNTIME_HAS_PHASE3
        if (key == "gravity") {
            auto g = parse_vec3(value);
            if (!g) return std::unexpected(g.error());
            const Vec3 old_g = impl_.physics_initialized
                                   ? impl_.physics_world.gravity()
                                   : Vec3(impl_.active_settings.gravity[0], impl_.active_settings.gravity[1],
                                          impl_.active_settings.gravity[2]);
            if (impl_.physics_initialized) {
                if (auto r = impl_.physics_world.set_gravity(Vec3((*g)[0], (*g)[1], (*g)[2])); !r) {
                    return std::unexpected(r.error());
                }
            }
            impl_.active_settings.gravity = *g;
            return PropertyChange{.ok = true,
                                  .subsystem = "physics",
                                  .key = "gravity",
                                  .old_value = format_vec3({old_g.x, old_g.y, old_g.z}, 3),
                                  .new_value = format_vec3(*g, 3)};
        }
        if (key == "render_interpolation") {
            auto b = parse_bool(value);
            if (!b) return std::unexpected(b.error());
            const bool old = impl_.render_interpolation;
            impl_.render_interpolation = *b;
            return PropertyChange{.ok = true,
                                  .subsystem = "physics",
                                  .key = "render_interpolation",
                                  .old_value = format_bool(old),
                                  .new_value = format_bool(*b)};
        }
#endif
        return make_error(ErrorCode::NotFound, "physics: unknown writable property.", std::string(key));
    }

    private:
        ImplRef& impl_;
    };

    class AudioAdapter final : public AdapterBase {
    public:
        explicit AudioAdapter(ImplRef& impl) : impl_(impl) {}
        std::string_view id() const noexcept override { return "audio"; }

    SubsystemSnapshot snapshot() const override {
        SubsystemSnapshot s{.id = "audio",
                            .display_name = "Audio & Acoustics",
                            .category = "Audio",
                            .description = "miniaudio 3D spatial voices, ray-traced acoustics, and HRTF options"};
#ifdef YR_RUNTIME_HAS_PHASE3
        s.initialized = impl_.audio_initialized;
        s.active = impl_.audio_initialized;
        const audio::AudioStats st = impl_.audio_initialized ? impl_.audio_engine.stats() : audio::AudioStats{};
        const audio::AudioOptions opt = impl_.audio_engine.options();
        s.properties = {
            {.key = "initialized", .label = "Initialized", .type = "bool", .value = format_bool(s.initialized)},
            {.key = "active_voices", .label = "Active Voices", .type = "int", .value = std::to_string(st.active_voices)},
            {.key = "virtual_sources", .label = "Virtual Sources", .type = "int", .value = std::to_string(st.virtual_sources)},
            {.key = "oneshots_played", .label = "One-Shots Played", .type = "int", .value = std::to_string(st.oneshots_played)},
            {.key = "async_active", .label = "Async Pipeline Active", .type = "bool", .value = format_bool(st.async_active)},
            {.key = "acoustic_triangles", .label = "Acoustic Triangles", .type = "int", .value = std::to_string(st.acoustic_triangles)},
            {.key = "acoustic_rt60_s", .label = "Estimated RT60", .type = "float", .value = format_f64(st.acoustic_rt60_s, 3), .unit = "s"},
            {.key = "acoustic_enclosure", .label = "Acoustic Enclosure", .type = "float", .value = format_f64(st.acoustic_enclosure, 3)},
            {.key = "occluded_voices", .label = "Occluded Voices", .type = "int", .value = std::to_string(st.occluded_voices)},
            {.key = "main_thread_ms", .label = "Update CPU", .type = "float", .value = format_f64(st.main_thread_ms, 4), .unit = "ms"},
            {.key = "master_volume",
             .label = "Master Volume",
             .type = "float",
             .value = format_f64(impl_.audio_engine.master_volume(), 3),
             .writable = true,
             .min_value = 0.0,
             .max_value = 1.0},
            {.key = "acoustics",
             .label = "Ray-Traced Acoustics",
             .type = "bool",
             .value = format_bool(opt.acoustics),
             .writable = true},
            {.key = "binaural",
             .label = "HRTF Binaural",
             .type = "bool",
             .value = format_bool(opt.binaural),
             .writable = true},
            {.key = "acoustic_rays",
             .label = "Acoustic Rays/Update",
             .type = "int",
             .value = std::to_string(opt.acoustic_rays),
             .writable = true,
             .min_value = 4.0,
             .max_value = 64.0},
            {.key = "mixer", .label = "Bus Mixer", .type = "bool", .value = format_bool(impl_.audio_engine.mixer() != nullptr), .writable = true},
            {.key = "device_dropouts", .label = "Late Device Callbacks", .type = "int", .value = std::to_string(impl_.audio_engine.backend_stats().dropouts)},
        };
        if (const audio::Mixer* mixer = impl_.audio_engine.mixer()) {
            const audio::MixerStats ms = mixer->stats();
            s.properties.push_back({.key = "mix_snapshot", .label = "Mix Snapshot", .type = "string", .value = ms.snapshot});
            s.properties.push_back({.key = "cue_voices", .label = "SoundCue Voices", .type = "int", .value = std::to_string(ms.active_voices)});
            s.properties.push_back({.key = "cue_virtual", .label = "Virtual Voices", .type = "int", .value = std::to_string(ms.virtual_voices)});
            s.properties.push_back({.key = "limiter_db", .label = "Limiter Reduction", .type = "float", .value = format_f64(ms.limiter_gain_db, 2), .unit = "dB"});
            s.properties.push_back({.key = "bgm_duck_db", .label = "BGM Ducking", .type = "float", .value = format_f64(ms.duck_db[1], 2), .unit = "dB"});
        }
#else
        s.notes.push_back("Phase 3 audio subsystem disabled at compile time.");
#endif
        return s;
    }

    Result<PropertyChange> set_property(std::string_view key, std::string_view value) override {
#ifdef YR_RUNTIME_HAS_PHASE3
        if (key == "master_volume") {
            auto v = parse_f64(value);
            if (!v) return std::unexpected(v.error());
            const f32 old = impl_.audio_engine.master_volume();
            impl_.audio_engine.set_master_volume(static_cast<f32>(*v));
            return PropertyChange{.ok = true,
                                  .subsystem = "audio",
                                  .key = "master_volume",
                                  .old_value = format_f64(old, 3),
                                  .new_value = format_f64(impl_.audio_engine.master_volume(), 3)};
        }
        audio::AudioOptions opt = impl_.audio_engine.options();
        if (key == "acoustics") {
            auto b = parse_bool(value);
            if (!b) return std::unexpected(b.error());
            const bool old = opt.acoustics;
            opt.acoustics = *b;
            impl_.audio_engine.set_options(opt);
            return PropertyChange{.ok = true, .subsystem = "audio", .key = "acoustics", .old_value = format_bool(old), .new_value = format_bool(*b)};
        }
        if (key == "binaural") {
            auto b = parse_bool(value);
            if (!b) return std::unexpected(b.error());
            const bool old = opt.binaural;
            opt.binaural = *b;
            impl_.audio_engine.set_options(opt);
            return PropertyChange{.ok = true, .subsystem = "audio", .key = "binaural", .old_value = format_bool(old), .new_value = format_bool(*b)};
        }
        if (key == "mixer") {
            auto b = parse_bool(value);
            if (!b) return std::unexpected(b.error());
            const bool old = impl_.audio_engine.mixer() != nullptr;
            if (!*b && old) return make_error(ErrorCode::UnsupportedFeature, "audio.mixer stays on until the audio engine restarts.");
            if (*b) {
                if (auto r = impl_.audio_engine.enable_mixer(); !r) return std::unexpected(r.error());
            }
            return PropertyChange{.ok = true, .subsystem = "audio", .key = "mixer", .old_value = format_bool(old), .new_value = format_bool(*b)};
        }
        if (key == "acoustic_rays") {
            auto n = parse_i64(value);
            if (!n) return std::unexpected(n.error());
            const u32 old = opt.acoustic_rays;
            opt.acoustic_rays = static_cast<u32>(std::clamp<i64>(*n, 4, 64));
            impl_.audio_engine.set_options(opt);
            return PropertyChange{.ok = true,
                                  .subsystem = "audio",
                                  .key = "acoustic_rays",
                                  .old_value = std::to_string(old),
                                  .new_value = std::to_string(opt.acoustic_rays)};
        }
#endif
        return make_error(ErrorCode::NotFound, "audio: unknown writable property.", std::string(key));
    }

    private:
        ImplRef& impl_;
    };

    class AiAdapter final : public AdapterBase {
    public:
        explicit AiAdapter(ImplRef& impl) : impl_(impl) {}
        std::string_view id() const noexcept override { return "ai"; }

    SubsystemSnapshot snapshot() const override {
        SubsystemSnapshot s{.id = "ai",
                            .display_name = "AI Director & NavMesh",
                            .category = "AI",
                            .description = "Recast/Detour NavMesh, AI director pacing, stalker perception, and crowd"};
#ifdef YR_RUNTIME_HAS_PHASE3
        const ai::AiStats& st = impl_.ai.stats();
        s.initialized = impl_.ai_in_scene;
        s.active = impl_.ai_in_scene && st.active;
        std::string phase = "dormant";
        f32 tension = 0.0f;
        bool has_director = false;
        impl_.world.raw().each([&](const ecs::AiDirector& d) {
            if (!has_director && d.enabled) {
                has_director = true;
                phase = d.phase;
                tension = d.tension;
            }
        });
        s.properties = {
            {.key = "active", .label = "Active", .type = "bool", .value = format_bool(s.active)},
            {.key = "failed", .label = "Failed", .type = "bool", .value = format_bool(impl_.ai_failed)},
            {.key = "stalkers", .label = "Stalkers", .type = "int", .value = std::to_string(st.stalkers)},
            {.key = "nav_tiles", .label = "NavMesh Tiles", .type = "int", .value = std::to_string(st.nav_tiles)},
            {.key = "nav_polys", .label = "NavMesh Polys", .type = "int", .value = std::to_string(st.nav_polys)},
            {.key = "obstacles", .label = "Dynamic Obstacles", .type = "int", .value = std::to_string(st.obstacles)},
            {.key = "nav_build_ms", .label = "NavMesh Build CPU", .type = "float", .value = format_f64(st.nav_build_ms, 3), .unit = "ms"},
            {.key = "heard_total", .label = "Noises Heard", .type = "int", .value = std::to_string(st.heard_total)},
            {.key = "step_ms", .label = "Last Step CPU", .type = "float", .value = format_f64(st.step_ms, 4), .unit = "ms"},
            {.key = "director_phase",
             .label = "Director Phase",
             .type = "string",
             .value = phase,
             .writable = true,
             .enum_values = {"dormant", "build_up", "peak", "relax"}},
            {.key = "tension",
             .label = "Director Tension",
             .type = "float",
             .value = format_f64(tension, 3),
             .writable = true,
             .min_value = 0.0,
             .max_value = 1.0},
            {.key = "hearing_direct_only",
             .label = "Direct-Only Hearing",
             .type = "bool",
             .value = format_bool(direct_only_),
             .writable = true},
        };
#else
        s.notes.push_back("Phase 3 AI subsystem disabled at compile time.");
#endif
        return s;
    }

    Result<PropertyChange> set_property(std::string_view key, std::string_view value) override {
#ifdef YR_RUNTIME_HAS_PHASE3
        if (key == "hearing_direct_only") {
            auto b = parse_bool(value);
            if (!b) return std::unexpected(b.error());
            const bool old = direct_only_;
            direct_only_ = *b;
            impl_.ai.set_hearing_direct_only(*b);
            return PropertyChange{.ok = true, .subsystem = "ai", .key = "hearing_direct_only", .old_value = format_bool(old), .new_value = format_bool(*b)};
        }
        flecs::entity dir_ent;
        impl_.world.raw().each([&](flecs::entity e, const ecs::AiDirector& d) {
            if (!dir_ent.is_valid() && d.enabled) dir_ent = e;
        });
        if (!dir_ent.is_valid()) {
            return make_error(ErrorCode::NotFound, "ai: scene has no enabled AiDirector entity.");
        }
        ecs::AiDirector d = dir_ent.get<ecs::AiDirector>();
        if (key == "tension") {
            auto v = parse_f64(value);
            if (!v) return std::unexpected(v.error());
            const f32 old = d.tension;
            d.tension = static_cast<f32>(*v);
            dir_ent.set<ecs::AiDirector>(d);
            return PropertyChange{.ok = true, .subsystem = "ai", .key = "tension", .old_value = format_f64(old, 3), .new_value = format_f64(d.tension, 3)};
        }
        if (key == "director_phase") {
            const std::string old = d.phase;
            d.phase = std::string(value);
            dir_ent.set<ecs::AiDirector>(d);
            return PropertyChange{.ok = true, .subsystem = "ai", .key = "director_phase", .old_value = old, .new_value = d.phase};
        }
#endif
        return make_error(ErrorCode::NotFound, "ai: unknown writable property.", std::string(key));
    }

    private:
        ImplRef& impl_;
        bool direct_only_ = false;
    };

    class WeatherAdapter final : public AdapterBase {
    public:
        explicit WeatherAdapter(ImplRef& impl) : impl_(impl) {}
        std::string_view id() const noexcept override { return "weather"; }

    SubsystemSnapshot snapshot() const override {
        SubsystemSnapshot s{.id = "weather",
                            .display_name = "Dynamic Weather",
                            .category = "Environment",
                            .description = "Live weather state, transitions, wind/fog multipliers, and GPU particles"};
        bool exists = false;
        ecs::Weather w{};
        impl_.world.raw().each([&](const ecs::Weather& cw) {
            if (!exists) {
                exists = true;
                w = cw;
            }
        });
        s.initialized = true;
        s.active = exists && w.enabled;
        u32 rain_p = 0, mote_p = 0, leaf_p = 0;
#ifdef YR_RUNTIME_HAS_PHASE3
        const render::WeatherParticleStats ps = impl_.weather_particles.stats();
        rain_p = ps.rain;
        mote_p = ps.motes;
        leaf_p = ps.leaves;
#endif
        s.properties = {
            {.key = "exists", .label = "Weather Entity Exists", .type = "bool", .value = format_bool(exists)},
            {.key = "enabled", .label = "Enabled", .type = "bool", .value = format_bool(w.enabled), .writable = true},
            {.key = "state",
             .label = "Weather State",
             .type = "string",
             .value = w.state,
             .writable = true,
             .enum_values = {"clear", "fog", "rain", "wind", "storm"}},
            {.key = "intensity",
             .label = "Intensity",
             .type = "float",
             .value = format_f64(w.intensity, 3),
             .writable = true,
             .min_value = 0.0,
             .max_value = 1.0},
            {.key = "transition_s",
             .label = "Transition Duration",
             .type = "float",
             .value = format_f64(w.transition_s, 2),
             .writable = true,
             .unit = "s",
             .min_value = 0.0,
             .max_value = 3600.0},
            {.key = "particles", .label = "Weather Particles", .type = "bool", .value = format_bool(w.particles), .writable = true},
            {.key = "particle_density",
             .label = "Particle Density",
             .type = "float",
             .value = format_f64(w.particle_density, 3),
             .writable = true,
             .min_value = 0.0,
             .max_value = 1.0},
            {.key = "fog_density", .label = "Applied Fog Density", .type = "float", .value = format_f64(impl_.weather_frame_info.fog_density, 4)},
            {.key = "wind_strength", .label = "Applied Wind Strength", .type = "float", .value = format_f64(impl_.weather_frame_info.wind_strength, 3)},
            {.key = "sun_scale", .label = "Applied Sun Scale", .type = "float", .value = format_f64(impl_.weather_frame_info.sun_scale, 3)},
            {.key = "rain_particles", .label = "Rain Particles", .type = "int", .value = std::to_string(rain_p)},
            {.key = "mote_particles", .label = "Mote Particles", .type = "int", .value = std::to_string(mote_p)},
            {.key = "leaf_particles", .label = "Leaf Particles", .type = "int", .value = std::to_string(leaf_p)},
        };
        return s;
    }

    Result<PropertyChange> set_property(std::string_view key, std::string_view value) override {
        flecs::world& rw = impl_.world.raw();
        flecs::entity target;
        rw.each([&](flecs::entity e, const ecs::Weather&) {
            if (!target.is_valid()) target = e;
        });
        if (!target.is_valid()) target = rw.entity("Weather");
        ecs::Weather w = target.has<ecs::Weather>() ? target.get<ecs::Weather>() : ecs::Weather{};
        std::string old_v, new_v;
        if (key == "enabled") {
            auto b = parse_bool(value);
            if (!b) return std::unexpected(b.error());
            old_v = format_bool(w.enabled);
            w.enabled = *b;
            new_v = format_bool(w.enabled);
        } else if (key == "state") {
            old_v = w.state;
            w.state = std::string(value);
            if (!(w.transition_s > 0.0f)) ecs::settle_weather(w);
            new_v = w.state;
        } else if (key == "intensity") {
            auto v = parse_f64(value);
            if (!v) return std::unexpected(v.error());
            old_v = format_f64(w.intensity, 3);
            w.intensity = static_cast<f32>(*v);
            if (!(w.transition_s > 0.0f)) ecs::settle_weather(w);
            new_v = format_f64(w.intensity, 3);
        } else if (key == "transition_s") {
            auto v = parse_f64(value);
            if (!v) return std::unexpected(v.error());
            old_v = format_f64(w.transition_s, 2);
            w.transition_s = static_cast<f32>(*v);
            new_v = format_f64(w.transition_s, 2);
        } else if (key == "particles") {
            auto b = parse_bool(value);
            if (!b) return std::unexpected(b.error());
            old_v = format_bool(w.particles);
            w.particles = *b;
            new_v = format_bool(w.particles);
        } else if (key == "particle_density") {
            auto v = parse_f64(value);
            if (!v) return std::unexpected(v.error());
            old_v = format_f64(w.particle_density, 3);
            w.particle_density = static_cast<f32>(*v);
            new_v = format_f64(w.particle_density, 3);
        } else {
            return make_error(ErrorCode::NotFound, "weather: unknown writable property.", std::string(key));
        }
        target.set<ecs::Weather>(w);
        impl_.weather_frame_pending = true;
#ifdef YR_RUNTIME_HAS_PHASE3
        if (w.enabled && w.particles) (void)impl_.ensure_weather_particles();
#endif
        return PropertyChange{.ok = true, .subsystem = "weather", .key = std::string(key), .old_value = old_v, .new_value = new_v};
    }

    private:
        ImplRef& impl_;
    };

    class NarrativeAdapter final : public AdapterBase {
    public:
        explicit NarrativeAdapter(ImplRef& impl) : impl_(impl) {}
        std::string_view id() const noexcept override { return "narrative"; }

    SubsystemSnapshot snapshot() const override {
        SubsystemSnapshot s{.id = "narrative",
                            .display_name = "Narrative & Camera Director",
                            .category = "Gameplay",
                            .description = "Petri-net narrative graph, hint blackboard, camera director, telemetry"};
        const auto* nr = impl_.narrative.get();
        s.initialized = nr != nullptr;
        s.active = nr != nullptr && (nr->graph.has_value() || !nr->cameras.empty() || nr->telemetry_ready);
        const usize nodes = (nr && nr->graph) ? nr->graph->nodes.size() : 0;
        const usize fired = nr ? nr->state.fired.size() : 0;
        const u32 hint_lvl = nr ? nr->last_hint_level : 0;
        const f32 hint_idle = nr ? nr->hints.idle_s : 0.0f;
        const usize cams = nr ? nr->cameras.size() : 0;
        const f64 cpu_ms = nr ? nr->cpu_ms_last : 0.0;
        const f32 idle_l1 = nr ? nr->hint_cfg.thresholds_s[0] : 45.0f;
        s.properties = {
            {.key = "active", .label = "Active", .type = "bool", .value = format_bool(s.active)},
            {.key = "graph_loaded", .label = "Graph Loaded", .type = "bool", .value = format_bool(nr && nr->graph.has_value())},
            {.key = "nodes_total", .label = "Graph Nodes", .type = "int", .value = std::to_string(nodes)},
            {.key = "fired_count", .label = "Fired Nodes", .type = "int", .value = std::to_string(fired)},
            {.key = "hint_level", .label = "Current Hint Level", .type = "int", .value = std::to_string(hint_lvl)},
            {.key = "hint_idle_s", .label = "Hint Idle Timer", .type = "float", .value = format_f64(hint_idle, 2), .unit = "s"},
            {.key = "cameras", .label = "Camera Directors", .type = "int", .value = std::to_string(cams)},
            {.key = "telemetry_ready", .label = "Telemetry Ready", .type = "bool", .value = format_bool(nr && nr->telemetry_ready)},
            {.key = "cpu_ms_last", .label = "Last Update CPU", .type = "float", .value = format_f64(cpu_ms, 4), .unit = "ms"},
            {.key = "hint_idle_threshold_s",
             .label = "Hint Level-1 Threshold",
             .type = "float",
             .value = format_f64(idle_l1, 2),
             .writable = true,
             .unit = "s",
             .min_value = 0.1,
             .max_value = 600.0},
            {.key = "fire_node",
             .label = "Fire Graph Node Index",
             .type = "int",
             .value = "-1",
             .writable = true,
             .min_value = 0.0,
             .max_value = 1024.0},
        };
        return s;
    }

    Result<PropertyChange> set_property(std::string_view key, std::string_view value) override {
        if (!impl_.narrative) {
            impl_.update_narrative();
        }
        if (!impl_.narrative) {
            return make_error(ErrorCode::NotFound, "narrative: subsystem is inactive in the current scene.");
        }
        if (key == "hint_idle_threshold_s") {
            auto v = parse_f64(value);
            if (!v) return std::unexpected(v.error());
            const f32 old = impl_.narrative->hint_cfg.thresholds_s[0];
            impl_.narrative->hint_cfg.thresholds_s[0] = static_cast<f32>(*v);
            return PropertyChange{.ok = true,
                                  .subsystem = "narrative",
                                  .key = "hint_idle_threshold_s",
                                  .old_value = format_f64(old, 2),
                                  .new_value = format_f64(impl_.narrative->hint_cfg.thresholds_s[0], 2)};
        }
        if (key == "fire_node") {
            auto idx = parse_i64(value);
            if (!idx) return std::unexpected(idx.error());
            const bool fired = impl_.narrative_fire_node(static_cast<u32>(*idx));
            if (!fired) {
                return make_error(ErrorCode::InvalidArgument, "narrative: node is not enabled or graph not loaded.");
            }
            return PropertyChange{.ok = true,
                                  .subsystem = "narrative",
                                  .key = "fire_node",
                                  .old_value = "-1",
                                  .new_value = std::to_string(*idx)};
        }
        return make_error(ErrorCode::NotFound, "narrative: unknown writable property.", std::string(key));
    }

    private:
        ImplRef& impl_;
    };

    class CoroAdapter final : public AdapterBase {
    public:
        explicit CoroAdapter(ImplRef& impl) : impl_(impl) {}
        std::string_view id() const noexcept override { return "coro"; }

    SubsystemSnapshot snapshot() const override {
        SubsystemSnapshot s{.id = "coro",
                            .display_name = "Coroutine Scheduler",
                            .category = "Scripting",
                            .description = "C++23 game-thread coroutine scheduler, latent waits, and cancellation"};
        u64 frame = 0, spawned = 0, finished = 0, cancelled = 0;
        f64 time_s = 0.0, last_ms = 0.0, max_ms = 0.0;
        f32 scale = 1.0f;
        u32 live = 0, resumes_last = 0;
        const bool active = impl_.coro_inspector_snapshot(frame, time_s, scale, live, spawned, finished, cancelled,
                                                          resumes_last, last_ms, max_ms);
        s.initialized = active;
        s.active = active;
        s.properties = {
            {.key = "active", .label = "Active", .type = "bool", .value = format_bool(active)},
            {.key = "frame", .label = "Scheduler Frame", .type = "int", .value = std::to_string(frame)},
            {.key = "time_s", .label = "Game Time", .type = "float", .value = format_f64(time_s, 3), .unit = "s"},
            {.key = "live_processes", .label = "Live Processes", .type = "int", .value = std::to_string(live)},
            {.key = "spawned", .label = "Total Spawned", .type = "int", .value = std::to_string(spawned)},
            {.key = "finished", .label = "Total Finished", .type = "int", .value = std::to_string(finished)},
            {.key = "cancelled", .label = "Total Cancelled", .type = "int", .value = std::to_string(cancelled)},
            {.key = "resumes_last_tick", .label = "Resumes Last Tick", .type = "int", .value = std::to_string(resumes_last)},
            {.key = "last_tick_ms", .label = "Last Tick CPU", .type = "float", .value = format_f64(last_ms, 4), .unit = "ms"},
            {.key = "max_tick_ms", .label = "Max Tick CPU", .type = "float", .value = format_f64(max_ms, 4), .unit = "ms"},
            {.key = "time_scale",
             .label = "Coroutine Time Scale",
             .type = "float",
             .value = format_f64(scale, 3),
             .writable = true,
             .min_value = 0.0,
             .max_value = 10.0},
            {.key = "cancel_all",
             .label = "Cancel All Coroutines",
             .type = "bool",
             .value = "false",
             .writable = true,
             .description = "Set true to cancel all active coroutines immediately"},
        };
        return s;
    }

    Result<PropertyChange> set_property(std::string_view key, std::string_view value) override {
        if (key == "time_scale") {
            auto v = parse_f64(value);
            if (!v) return std::unexpected(v.error());
            auto old = impl_.coro_inspector_set_time_scale(static_cast<f32>(*v));
            if (!old) return std::unexpected(old.error());
            return PropertyChange{.ok = true,
                                  .subsystem = "coro",
                                  .key = "time_scale",
                                  .old_value = format_f64(*old, 3),
                                  .new_value = format_f64(*v, 3)};
        }
        if (key == "cancel_all") {
            auto b = parse_bool(value);
            if (!b) return std::unexpected(b.error());
            if (*b) impl_.coro_inspector_cancel_all();
            return PropertyChange{.ok = true, .subsystem = "coro", .key = "cancel_all", .old_value = "false", .new_value = format_bool(*b)};
        }
        return make_error(ErrorCode::NotFound, "coro: unknown writable property.", std::string(key));
    }

    private:
        ImplRef& impl_;
    };

    class RendererAdapter final : public AdapterBase {
    public:
        explicit RendererAdapter(ImplRef& impl) : impl_(impl) {}
        std::string_view id() const noexcept override { return "renderer"; }

    SubsystemSnapshot snapshot() const override {
        SubsystemSnapshot s{.id = "renderer",
                            .display_name = "Renderer & PostFX",
                            .category = "Rendering",
                            .description = "RHI frame metrics and live PostProcessVolume exposure/bloom/fog controls"};
        s.initialized = impl_.pbr_initialized;
        s.active = impl_.pbr_initialized;
        ecs::PostProcessVolume pp{};
        bool has_pp = false;
        impl_.world.raw().each([&](const ecs::PostProcessVolume& v) {
            if (!has_pp) {
                has_pp = true;
                pp = v;
            }
        });
        const auto& st = impl_.last_stats;
        s.properties = {
            {.key = "width", .label = "Viewport Width", .type = "int", .value = std::to_string(impl_.config.width)},
            {.key = "height", .label = "Viewport Height", .type = "int", .value = std::to_string(impl_.config.height)},
            {.key = "frame_index", .label = "Frame Index", .type = "int", .value = std::to_string(impl_.frame_index)},
            {.key = "cpu_ms", .label = "Last Frame CPU", .type = "float", .value = format_f64(st.cpu_ms, 3), .unit = "ms"},
            {.key = "gpu_ms", .label = "Last Frame GPU", .type = "float", .value = format_f64(st.gpu_ms, 3), .unit = "ms"},
            {.key = "scene_draws", .label = "Scene Draws", .type = "int", .value = std::to_string(st.scene_draws)},
            {.key = "validation_errors", .label = "Vulkan Validation Errors", .type = "int", .value = std::to_string(st.validation_errors)},
            {.key = "exposure_ev", .label = "Exposure EV", .type = "float", .value = format_f64(pp.exposure_ev, 2), .writable = true, .unit = "EV", .min_value = -8.0, .max_value = 8.0},
            {.key = "bloom_enabled", .label = "Bloom Enabled", .type = "bool", .value = format_bool(pp.bloom_enabled), .writable = true},
            {.key = "fog_density", .label = "Fog Density", .type = "float", .value = format_f64(pp.fog_density, 4), .writable = true, .min_value = 0.0, .max_value = 1.0},
            {.key = "taa_enabled", .label = "TAA Enabled", .type = "bool", .value = format_bool(pp.taa_enabled), .writable = true},
            {.key = "debug_view", .label = "Debug View Mode", .type = "int", .value = std::to_string(pp.debug_view), .writable = true, .min_value = 0.0, .max_value = 3.0},
        };
        return s;
    }

    Result<PropertyChange> set_property(std::string_view key, std::string_view value) override {
        flecs::world& rw = impl_.world.raw();
        flecs::entity target;
        rw.each([&](flecs::entity e, const ecs::PostProcessVolume&) {
            if (!target.is_valid()) target = e;
        });
        if (!target.is_valid()) target = rw.entity("PostProcess");
        ecs::PostProcessVolume pp = target.has<ecs::PostProcessVolume>() ? target.get<ecs::PostProcessVolume>() : ecs::PostProcessVolume{};
        std::string old_v, new_v;
        if (key == "exposure_ev") {
            auto v = parse_f64(value);
            if (!v) return std::unexpected(v.error());
            old_v = format_f64(pp.exposure_ev, 2);
            pp.exposure_ev = static_cast<f32>(*v);
            new_v = format_f64(pp.exposure_ev, 2);
        } else if (key == "bloom_enabled") {
            auto b = parse_bool(value);
            if (!b) return std::unexpected(b.error());
            old_v = format_bool(pp.bloom_enabled);
            pp.bloom_enabled = *b;
            new_v = format_bool(pp.bloom_enabled);
        } else if (key == "fog_density") {
            auto v = parse_f64(value);
            if (!v) return std::unexpected(v.error());
            old_v = format_f64(pp.fog_density, 4);
            pp.fog_density = static_cast<f32>(*v);
            new_v = format_f64(pp.fog_density, 4);
        } else if (key == "taa_enabled") {
            auto b = parse_bool(value);
            if (!b) return std::unexpected(b.error());
            old_v = format_bool(pp.taa_enabled);
            pp.taa_enabled = *b;
            new_v = format_bool(pp.taa_enabled);
        } else if (key == "debug_view") {
            auto n = parse_i64(value);
            if (!n) return std::unexpected(n.error());
            old_v = std::to_string(pp.debug_view);
            pp.debug_view = static_cast<u32>(*n);
            new_v = std::to_string(pp.debug_view);
        } else {
            return make_error(ErrorCode::NotFound, "renderer: unknown writable property.", std::string(key));
        }
        target.set<ecs::PostProcessVolume>(pp);
        return PropertyChange{.ok = true, .subsystem = "renderer", .key = std::string(key), .old_value = old_v, .new_value = new_v};
    }

    private:
        ImplRef& impl_;
    };

    class SceneAdapter final : public AdapterBase {
    public:
        explicit SceneAdapter(ImplRef& impl) : impl_(impl) {}
        std::string_view id() const noexcept override { return "scene"; }

    SubsystemSnapshot snapshot() const override {
        u32 entity_count = 0;
        impl_.world.raw().each([&](const ecs::Transform&) { ++entity_count; });
        SubsystemSnapshot s{.id = "scene",
                            .display_name = "ECS World & Simulation",
                            .category = "World",
                            .description = "Active scene path, entity count, simulation clock, and fixed_dt",
                            .active = impl_.initialized,
                            .initialized = impl_.initialized};
        s.properties = {
            {.key = "scene_path", .label = "Active Scene Path", .type = "string", .value = detail::path_to_utf8(impl_.active_scene_path)},
            {.key = "entity_count", .label = "Transform Entities", .type = "int", .value = std::to_string(entity_count)},
            {.key = "sim_time_s", .label = "Simulation Time", .type = "float", .value = format_f64(impl_.sim_time_seconds, 3), .unit = "s"},
            {.key = "total_sim_steps", .label = "Total Fixed Steps", .type = "int", .value = std::to_string(impl_.total_sim_steps)},
            {.key = "seed", .label = "Active Seed", .type = "int", .value = std::to_string(impl_.applied_seed.value_or(impl_.active_settings.seed))},
            {.key = "fixed_dt",
             .label = "Fixed Step dt",
             .type = "float",
             .value = format_f64(impl_.active_settings.fixed_dt, 5),
             .writable = true,
             .unit = "s",
             .min_value = 0.001,
             .max_value = 0.1},
        };
        return s;
    }

    Result<PropertyChange> set_property(std::string_view key, std::string_view value) override {
        if (key == "fixed_dt") {
            auto v = parse_f64(value);
            if (!v) return std::unexpected(v.error());
            const f32 old = impl_.active_settings.fixed_dt;
            impl_.active_settings.fixed_dt = static_cast<f32>(*v);
            impl_.config.fixed_dt = impl_.active_settings.fixed_dt;
            return PropertyChange{.ok = true, .subsystem = "scene", .key = "fixed_dt", .old_value = format_f64(old, 5), .new_value = format_f64(impl_.active_settings.fixed_dt, 5)};
        }
        return make_error(ErrorCode::NotFound, "scene: unknown writable property.", std::string(key));
    }

    private:
        ImplRef& impl_;
    };

    auto& reg = inspector_rt->registry;
    reg.register_adapter(std::make_unique<PhysicsAdapter>(*this));
    reg.register_adapter(std::make_unique<AudioAdapter>(*this));
    reg.register_adapter(std::make_unique<AiAdapter>(*this));
    reg.register_adapter(std::make_unique<WeatherAdapter>(*this));
    reg.register_adapter(std::make_unique<NarrativeAdapter>(*this));
    reg.register_adapter(std::make_unique<CoroAdapter>(*this));
    reg.register_adapter(std::make_unique<RendererAdapter>(*this));
    reg.register_adapter(std::make_unique<SceneAdapter>(*this));
}

} // namespace yr::runtime
