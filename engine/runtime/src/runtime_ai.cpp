// Item 196 (Phase C3): runtime glue of the AI layer (ai::AiWorld) - one AI step after physics and
// machines in every fixed step, physics impacts as AI noises, the MCP tools ai.status / ai.noise /
// nav.path, and the optional debug draw of the stalkers' targets. Scenes without AiNavigation /
// AiDirector / AiStalker never reach any of it.

#include "runtime_internal.hpp"

#include "yunreal/core/profile.hpp"

#include <glaze/glaze.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace yr::runtime {

namespace ai_json {

constexpr glz::opts kLenient{.error_on_unknown_keys = false};

struct StatusParams {
    bool take_events = true;
};

struct NoiseParams {
    std::array<f32, 3> position{0.0f, 0.0f, 0.0f};
    f32 level_db = 70.0f;
    std::string kind = "inject";
    u32 steps = 0;
    f32 fixed_dt = 1.0f / 60.0f;
    std::optional<bool> direct_only;
};

struct PathParams {
    std::array<f32, 3> from{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> to{0.0f, 0.0f, 0.0f};
};

struct StalkerInfo {
    std::string entity;
    std::string state;
    std::array<f32, 3> position{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> target{0.0f, 0.0f, 0.0f};
    f32 last_heard_db = 0.0f;
    f32 awareness = 0.0f;
    u32 heard = 0;
    u32 catches = 0;
};

struct EventInfo {
    std::string kind;
    std::string detail;
    std::string entity;
    std::array<f32, 3> position{0.0f, 0.0f, 0.0f};
    f32 value = 0.0f;
};

struct Status {
    bool active = false;
    bool failed = false;
    std::string director_phase;
    f32 tension = 0.0f;
    std::array<f32, 3> player{0.0f, 0.0f, 0.0f}; ///< player feet the AI used last step
    u32 hints = 0;
    std::vector<StalkerInfo> stalkers;
    u32 nav_tiles = 0;
    u32 nav_polys = 0;
    u32 nav_disabled_polys = 0;
    u32 obstacles = 0;
    f64 nav_build_ms = 0.0;
    u64 nav_rebuilt_tiles = 0;
    u32 acoustic_boxes = 0;
    u32 acoustic_rebuilds = 0;
    u32 noises_last_step = 0;
    u32 hearing_queries_last_step = 0;
    u64 heard_total = 0;
    u64 suppressed_total = 0;
    f64 step_ms = 0.0;
    f64 scene_ms = 0.0;
    f64 nav_update_ms = 0.0;
    f64 director_ms = 0.0;
    f64 brain_ms = 0.0;
    f64 hearing_ms = 0.0;
    f64 sight_ms = 0.0;
    f64 crowd_ms = 0.0;
    u32 cost_samples = 0;
    f64 cost_p50_ms = 0.0;
    f64 cost_p95_ms = 0.0;
    f64 cost_p99_ms = 0.0;
    f64 cost_max_ms = 0.0;
    f64 nav_update_max_ms = 0.0;
    std::vector<EventInfo> events;
};

struct PathResult {
    bool active = false;
    bool found = false;
    bool complete = false;
    f32 length_m = 0.0f;
    std::vector<std::array<f32, 3>> corners;
};

[[nodiscard]] std::string label(const flecs::world& w, u64 id) {
    if (id == 0) return {};
    const flecs::entity e(w, id);
    if (!e.is_alive()) return {};
    const char* n = e.name().c_str();
    return (n != nullptr && n[0] != '\0') ? std::string(n) : "#" + std::to_string(id);
}

} // namespace ai_json

#ifdef YR_RUNTIME_HAS_PHASE3

void EngineRuntime::Impl::ai_begin_call() {
    const bool had = ai_in_scene;
    ai_in_scene = physics_initialized && ai::AiWorld::scene_uses(world);
    if (had && !ai_in_scene) {
        ai.reset();
        ai_failed = false;
    }
}

void EngineRuntime::Impl::ai_post_physics(f32 dt) {
    if (!ai_in_scene || ai_failed) return;
    YR_PROFILE_SCOPE("ai_step");
    // Physics impacts (thrown props, dropped crates) are noises: the three strongest of the step.
    const ecs::AiDirector* dir = nullptr;
    world.raw().each([&](const ecs::AiDirector& d) {
        if (dir == nullptr && d.enabled) dir = &d;
    });
    const f32 db_min = dir != nullptr ? dir->impact_db_min : 45.0f;
    const f32 db_max = dir != nullptr ? dir->impact_db_max : 80.0f;
    u32 pushed = 0;
    for (const physics::ContactImpact& im : physics_world.impacts()) {
        if (pushed >= 3 || !(im.impulse >= 2.0f)) break;
        const f32 s = std::clamp(std::log10(im.impulse / 2.0f) / 2.0f, 0.0f, 1.0f); // 2 .. 200 N*s
        ai.push_noise({.position = im.point, .level_db = db_min + (db_max - db_min) * s, .kind = "impact"});
        ++pushed;
    }
    if (auto r = ai.step(world, dt); !r) {
        ai_failed = true; // report once through ai.status; the scene keeps running without AI
        spdlog::warn("AI layer disabled for this scene: {}", describe(r.error()));
    }
}

#endif

Result<std::string> EngineRuntime::Impl::ai_status_json(std::string_view params) {
    ai_json::StatusParams p;
    if (!params.empty() && glz::read<ai_json::kLenient>(p, params)) {
        return make_error(ErrorCode::ParseError, "Failed to parse ai.status parameters.");
    }
    ai_json::Status st;
#ifdef YR_RUNTIME_HAS_PHASE3
    const flecs::world& w = world.raw();
    const ai::AiStats& s = ai.stats();
    st.active = ai_in_scene && s.active;
    st.failed = ai_failed;
    w.each([&](const ecs::AiDirector& d) {
        if (st.director_phase.empty() && d.enabled) {
            st.director_phase = d.phase;
            st.tension = d.tension;
            st.hints = d.hints;
        }
    });
    w.each([&](flecs::entity e, const ecs::AiStalker& sk, const ecs::Transform& t) {
        st.stalkers.push_back({.entity = ai_json::label(w, e.id()), .state = sk.state, .position = t.position,
                               .target = sk.target, .last_heard_db = sk.last_heard_db, .awareness = sk.awareness,
                               .heard = sk.heard, .catches = sk.catches});
    });
    st.player = {s.player_feet.x, s.player_feet.y, s.player_feet.z};
    st.nav_tiles = s.nav_tiles;
    st.nav_polys = s.nav_polys;
    st.nav_disabled_polys = s.nav_disabled_polys;
    st.obstacles = s.obstacles;
    st.nav_build_ms = s.nav_build_ms;
    st.nav_rebuilt_tiles = s.nav_rebuilt_tiles;
    st.acoustic_boxes = s.acoustic_boxes;
    st.acoustic_rebuilds = s.acoustic_rebuilds;
    st.noises_last_step = s.noises;
    st.hearing_queries_last_step = s.hearing_queries;
    st.heard_total = s.heard_total;
    st.suppressed_total = s.suppressed_total;
    st.step_ms = s.step_ms;
    st.scene_ms = s.scene_ms;
    st.nav_update_ms = s.nav_update_ms;
    st.director_ms = s.director_ms;
    st.brain_ms = s.brain_ms;
    st.hearing_ms = s.hearing_ms;
    st.sight_ms = s.sight_ms;
    st.crowd_ms = s.crowd_ms;
    const ai::AiCostSummary c = ai.cost_summary();
    st.cost_samples = c.samples;
    st.cost_p50_ms = c.p50_ms;
    st.cost_p95_ms = c.p95_ms;
    st.cost_p99_ms = c.p99_ms;
    st.cost_max_ms = c.max_ms;
    st.nav_update_max_ms = c.nav_update_max_ms;
    for (const ai::AiEvent& ev : ai.events()) {
        st.events.push_back({.kind = ev.kind, .detail = ev.detail, .entity = ai_json::label(w, ev.entity),
                             .position = {ev.position.x, ev.position.y, ev.position.z}, .value = ev.value});
    }
    if (p.take_events) ai.clear_events();
#endif
    std::string out;
    if (glz::write_json(st, out)) return make_error(ErrorCode::ParseError, "Failed to serialize ai.status.");
    return out;
}

Result<std::string> EngineRuntime::Impl::ai_noise_json(EngineRuntime& runtime, std::string_view params) {
    ai_json::NoiseParams p;
    if (!params.empty() && glz::read<ai_json::kLenient>(p, params)) {
        return make_error(ErrorCode::ParseError, "Failed to parse ai.noise parameters.");
    }
#ifdef YR_RUNTIME_HAS_PHASE3
    if (p.direct_only) ai.set_hearing_direct_only(*p.direct_only);
    ai.push_noise({.position = Vec3(p.position[0], p.position[1], p.position[2]), .level_db = p.level_db, .kind = p.kind});
#endif
    if (p.steps > 0) {
        if (auto r = runtime.step_simulation(p.steps, p.fixed_dt, applied_seed.value_or(42)); !r) {
            return std::unexpected(r.error());
        }
    }
    return ai_status_json(R"({"take_events":false})");
}

Result<std::string> EngineRuntime::Impl::nav_path_json(std::string_view params) {
    ai_json::PathParams p;
    if (params.empty() || glz::read<ai_json::kLenient>(p, params)) {
        return make_error(ErrorCode::ParseError, "Failed to parse nav.path parameters.");
    }
    ai_json::PathResult r;
#ifdef YR_RUNTIME_HAS_PHASE3
    r.active = ai_in_scene && ai.navmesh().valid();
    if (r.active) {
        const nav::NavPath path =
            ai.path(Vec3(p.from[0], p.from[1], p.from[2]), Vec3(p.to[0], p.to[1], p.to[2]));
        r.found = path.found;
        r.complete = path.complete;
        r.length_m = path.length_m;
        for (const Vec3& c : path.corners) r.corners.push_back({c.x, c.y, c.z});
    }
#endif
    std::string out;
    if (glz::write_json(r, out)) return make_error(ErrorCode::ParseError, "Failed to serialize nav.path.");
    return out;
}

void EngineRuntime::Impl::bind_ai_hooks(ai_bridge::McpEngineHooks& hooks, EngineRuntime& runtime) {
    hooks.ai_status = [this](std::string_view params) { return ai_status_json(params); };
    hooks.ai_noise = [this, &runtime](std::string_view params) { return ai_noise_json(runtime, params); };
    hooks.nav_path = [this](std::string_view params) { return nav_path_json(params); };
}

} // namespace yr::runtime
