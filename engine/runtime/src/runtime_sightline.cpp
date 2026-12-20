// Item 194 (Phase C1): MCP JSON of the interaction layer (interact.input / interact.status),
// physics.stats and the headless level.sightline check: from a viewpoint entity, how much of a
// target is visible (physics rays to a lattice of points in its bounds), how much of the screen it
// covers (projected bounds rectangle) and where it sits in the frame (centre / rule of thirds).

#include "runtime_internal.hpp"

#include "yunreal/ecs/transform_math.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <cmath>

namespace yr::runtime {

namespace sightline_detail {

constexpr glz::opts kLenient{.error_on_unknown_keys = false};

struct InteractInputParams {
    bool grab_held = false;
    bool grab_pressed = false;
    bool throw_pressed = false;
    f32 drag_dx = 0.0f;
    f32 drag_dy = 0.0f;
    u32 steps = 0; ///< > 0: run that many fixed steps now (headless driving)
    f32 fixed_dt = 1.0f / 60.0f;
};

struct StatusParams {
    bool take_events = true;
};

struct PhysicsStatsResponse {
    bool initialized = false;
    u32 bodies = 0;
    u32 dynamic_bodies = 0;
    u32 active_bodies = 0;
    u32 constraints = 0;
    f32 max_linear_speed = 0.0f;
    f32 max_angular_speed = 0.0f;
    u32 non_finite = 0;
    u64 impacts_dropped = 0;
    u32 impacts_last_step = 0;
    f64 step_ms = 0.0;      ///< PhysicsWorld::step CPU of the last step_simulation call
    u32 steps = 0;          ///< fixed steps of that call
    f64 interact_ms = 0.0;
    f64 impact_audio_ms = 0.0;
};

struct SightlinePair {
    std::string label;
    std::string from;   ///< viewpoint entity (scene id or name): its eye and view direction
    std::string target; ///< entity whose collider / scale bounds are checked
    bool look_at = false; ///< aim the view at the target instead of the entity's own direction
    f32 min_visible = 0.5f;
    f32 min_occupancy = 0.002f;
};

struct SightlineParams {
    std::vector<SightlinePair> pairs;
    std::string from;
    std::string target;
    bool look_at = false;
    u32 width = 1920;
    u32 height = 1080;
    f32 fov_deg = 0.0f; ///< 0 = the viewpoint's Camera.fov_deg, else 60
    u32 lattice = 4;    ///< points per axis inside the target bounds (lattice^3 rays)
};

struct SightlineResult {
    std::string label;
    std::string from;
    std::string target;
    bool ok = false;
    std::string error;
    f32 distance_m = 0.0f;
    u32 rays = 0;
    u32 rays_visible = 0;
    f32 visible_fraction = 0.0f;
    std::string first_blocker;
    bool in_frustum = false;
    f32 screen_occupancy = 0.0f;          ///< projected bounds rectangle / screen area
    std::array<f32, 2> center_screen{};   ///< target centre, 0..1 (x right, y down)
    f32 center_offset = 0.0f;             ///< |ndc| of the centre (0 = middle, 1 = edge)
    f32 thirds_distance = 0.0f;           ///< to the nearest rule-of-thirds point (screen units)
    std::string framing;                  ///< centered | thirds | free | edge | off_screen
    /// Item 195: projected bounds rectangle (x0, y0, x1, y1), 0..1 (x right, y down), for image
    /// analysis of captures (gaze contrast of the target against its surround).
    std::array<f32, 4> screen_rect{};
    bool pass = false;
};

struct SightlineResponse {
    u32 width = 0;
    u32 height = 0;
    u32 passed = 0;
    u32 failed = 0;
    bool all_pass = false;
    std::vector<SightlineResult> results;
};

struct Bounds {
    Mat4 world{1.0f}; ///< box frame (unit cube scaled by half extents)
    Vec3 half{0.5f};
};

[[nodiscard]] Bounds bounds_of(flecs::entity e) {
    Bounds b;
    b.world = ecs::world_matrix(e);
    if (const auto* c = e.try_get<ecs::Collider>()) {
        if (c->shape == "box") {
            b.half = Vec3(c->half_extents[0], c->half_extents[1], c->half_extents[2]);
        } else if (c->shape == "sphere") {
            b.half = Vec3(c->radius);
        } else if (c->shape == "capsule") {
            b.half = Vec3(c->radius, c->height * 0.5f + c->radius, c->radius);
        }
    }
    return b;
}

#ifdef YR_RUNTIME_HAS_PHASE3
[[nodiscard]] SightlineResult check(ecs::World& world, physics::PhysicsWorld* physics, const SightlinePair& pair,
                                    const SightlineParams& p) {
    SightlineResult r{.label = pair.label.empty() ? pair.from + " -> " + pair.target : pair.label,
                      .from = pair.from,
                      .target = pair.target};
    const u64 from_id = detail::find_scene_entity<ecs::Transform>(world, pair.from);
    const u64 target_id = detail::find_scene_entity<ecs::Transform>(world, pair.target);
    if (from_id == 0 || target_id == 0) {
        r.error = from_id == 0 ? "from entity not found" : "target entity not found";
        return r;
    }
    if (physics == nullptr) {
        r.error = "physics is not initialized";
        return r;
    }
    const flecs::entity from(world.raw(), from_id);
    const flecs::entity target(world.raw(), target_id);
    const Mat4 vm = ecs::world_matrix(from);
    const Vec3 eye(vm[3]);
    const Bounds tb = bounds_of(target);
    const Vec3 center(tb.world[3]);
    Vec3 forward = -Vec3(vm[2]);
    if (pair.look_at || p.look_at) forward = center - eye;
    if (!(glm::length(forward) > 1e-5f)) forward = Vec3(0, 0, -1);
    forward = glm::normalize(forward);
    r.distance_m = glm::length(center - eye);

    f32 fov = p.fov_deg;
    if (!(fov > 0.0f)) {
        const auto* cam = from.try_get<ecs::Camera>();
        fov = cam != nullptr ? cam->fov_deg : 60.0f;
    }
    const f32 aspect = static_cast<f32>((std::max)(p.width, 1u)) / static_cast<f32>((std::max)(p.height, 1u));
    const Vec3 up_hint = std::abs(forward.y) > 0.99f ? Vec3(0, 0, -1) : Vec3(0, 1, 0);
    const Mat4 view = glm::lookAt(eye, eye + forward, up_hint);
    const Mat4 proj = glm::perspective(glm::radians(std::clamp(fov, 5.0f, 170.0f)), aspect, 0.05f, 1000.0f);
    const Mat4 vp = proj * view;

    // Visibility: rays to a lattice inside the bounds; the target itself (or its children) counts.
    const u64 ignore = (!from.has<ecs::RigidBody>() && !from.has<ecs::CharacterController>() && from.parent().is_valid())
                           ? from.parent().id()
                           : from.id();
    const u32 n = std::clamp(p.lattice, 2u, 8u);
    for (u32 i = 0; i < n; ++i) {
        for (u32 j = 0; j < n; ++j) {
            for (u32 k = 0; k < n; ++k) {
                const auto t = [n](u32 v) { return (static_cast<f32>(v) + 0.5f) / static_cast<f32>(n) * 2.0f - 1.0f; };
                const Vec3 local = Vec3(t(i), t(j), t(k)) * tb.half * 0.95f;
                const Vec3 pt(tb.world * glm::vec4(local, 1.0f));
                const Vec3 d = pt - eye;
                const f32 len = glm::length(d);
                if (!(len > 1e-4f)) continue;
                ++r.rays;
                const auto hit = physics->raycast(eye, d / len, len + 0.01f, physics::QueryFilter{.ignore_user_data = ignore});
                bool visible = !hit.has_value();
                if (hit) {
                    flecs::entity h(world.raw(), hit->user_data);
                    for (; h.is_valid() && !visible; h = h.parent()) visible = h.id() == target_id;
                    if (!visible && hit->distance >= len - 0.02f) visible = true;
                    if (!visible && r.first_blocker.empty()) {
                        const flecs::entity b(world.raw(), hit->user_data);
                        r.first_blocker = b.is_valid() ? std::string(b.name().c_str()) : "#" + std::to_string(hit->user_data);
                    }
                }
                if (visible) ++r.rays_visible;
            }
        }
    }
    r.visible_fraction = r.rays > 0 ? static_cast<f32>(r.rays_visible) / static_cast<f32>(r.rays) : 0.0f;

    // Screen: rectangle of the projected (in front of the eye) bounds corners, clamped to the frame.
    f32 x0 = 2.0f, y0 = 2.0f, x1 = -2.0f, y1 = -2.0f;
    bool any_front = false;
    for (int c = 0; c < 8; ++c) {
        const Vec3 local((c & 1) ? 1.0f : -1.0f, (c & 2) ? 1.0f : -1.0f, (c & 4) ? 1.0f : -1.0f);
        const glm::vec4 clip = vp * (tb.world * glm::vec4(local * tb.half, 1.0f));
        if (clip.w <= 1e-4f) continue; // behind the eye: the front corners bound the rectangle
        any_front = true;
        const f32 x = clip.x / clip.w, y = clip.y / clip.w;
        x0 = (std::min)(x0, x); x1 = (std::max)(x1, x);
        y0 = (std::min)(y0, y); y1 = (std::max)(y1, y);
    }
    const glm::vec4 cc = vp * glm::vec4(center, 1.0f);
    if (any_front && cc.w > 1e-4f) {
        const f32 cx = cc.x / cc.w, cy = cc.y / cc.w;
        r.center_screen = {cx * 0.5f + 0.5f, 0.5f - cy * 0.5f};
        r.center_offset = (std::max)(std::abs(cx), std::abs(cy));
        f32 best = 10.0f;
        for (f32 tx : {1.0f / 3.0f, 2.0f / 3.0f}) {
            for (f32 ty : {1.0f / 3.0f, 2.0f / 3.0f}) {
                best = (std::min)(best, std::hypot(r.center_screen[0] - tx, r.center_screen[1] - ty));
            }
        }
        r.thirds_distance = best;
        const f32 ax0 = std::clamp(x0, -1.0f, 1.0f), ax1 = std::clamp(x1, -1.0f, 1.0f);
        const f32 ay0 = std::clamp(y0, -1.0f, 1.0f), ay1 = std::clamp(y1, -1.0f, 1.0f);
        r.screen_occupancy = (std::max)(0.0f, ax1 - ax0) * (std::max)(0.0f, ay1 - ay0) / 4.0f;
        r.screen_rect = {ax0 * 0.5f + 0.5f, 0.5f - ay1 * 0.5f, ax1 * 0.5f + 0.5f, 0.5f - ay0 * 0.5f};
        r.in_frustum = r.screen_occupancy > 0.0f && r.center_offset <= 1.0f;
    }
    if (!r.in_frustum) {
        r.framing = "off_screen";
    } else if (r.center_offset < 0.15f) {
        r.framing = "centered";
    } else if (r.thirds_distance < 0.08f) {
        r.framing = "thirds";
    } else if (r.center_offset > 0.8f) {
        r.framing = "edge";
    } else {
        r.framing = "free";
    }
    r.ok = true;
    r.pass = r.in_frustum && r.visible_fraction >= pair.min_visible && r.screen_occupancy >= pair.min_occupancy;
    return r;
}
#endif

} // namespace sightline_detail

Result<std::string> EngineRuntime::Impl::interact_input_json(EngineRuntime& runtime, std::string_view params) {
    sightline_detail::InteractInputParams p;
    if (!params.empty() && glz::read<sightline_detail::kLenient>(p, params)) {
        return make_error(ErrorCode::ParseError, "Failed to parse interact.input parameters.");
    }
    runtime.set_interaction_input({.grab_held = p.grab_held,
                                   .grab_pressed = p.grab_pressed,
                                   .throw_pressed = p.throw_pressed,
                                   .drag_dx = p.drag_dx,
                                   .drag_dy = p.drag_dy},
                                  (std::max)(p.steps, 1u));
    if (p.steps > 0) {
        if (auto r = runtime.step_simulation(p.steps, p.fixed_dt, applied_seed.value_or(42)); !r) return std::unexpected(r.error());
    }
    return interact_status_json(runtime, {});
}

Result<std::string> EngineRuntime::Impl::interact_status_json(EngineRuntime& runtime, std::string_view params) {
    sightline_detail::StatusParams p;
    if (!params.empty() && glz::read<sightline_detail::kLenient>(p, params)) {
        return make_error(ErrorCode::ParseError, "Failed to parse interact.status parameters.");
    }
    const InteractionInfo info = runtime.interaction_info(p.take_events);
    std::string out;
    if (glz::write_json(info, out)) return make_error(ErrorCode::ParseError, "Failed to serialize interact.status.");
    return out;
}

Result<std::string> EngineRuntime::Impl::physics_stats_json() {
    sightline_detail::PhysicsStatsResponse resp;
    resp.step_ms = physics_step_ms;
    resp.steps = physics_steps_last;
    resp.interact_ms = interact_ms;
    resp.impact_audio_ms = impact_audio_ms;
#ifdef YR_RUNTIME_HAS_PHASE3
    if (physics_initialized) {
        const physics::PhysicsStats s = physics_world.stats();
        resp.initialized = true;
        resp.bodies = s.bodies;
        resp.dynamic_bodies = s.dynamic_bodies;
        resp.active_bodies = s.active_bodies;
        resp.constraints = s.constraints;
        resp.max_linear_speed = s.max_linear_speed;
        resp.max_angular_speed = s.max_angular_speed;
        resp.non_finite = s.non_finite;
        resp.impacts_dropped = s.impacts_dropped;
        resp.impacts_last_step = static_cast<u32>(physics_world.impacts().size());
    }
#endif
    std::string out;
    if (glz::write_json(resp, out)) return make_error(ErrorCode::ParseError, "Failed to serialize physics.stats.");
    return out;
}

Result<std::string> EngineRuntime::Impl::sightline_json(std::string_view params) {
    sightline_detail::SightlineParams p;
    if (!params.empty() && glz::read<sightline_detail::kLenient>(p, params)) {
        return make_error(ErrorCode::ParseError, "Failed to parse level.sightline parameters.");
    }
    if (p.pairs.empty()) {
        if (p.from.empty() || p.target.empty()) {
            return make_error(ErrorCode::InvalidArgument, "level.sightline needs from + target or pairs[].");
        }
        p.pairs.push_back({.from = p.from, .target = p.target, .look_at = p.look_at});
    }
    sightline_detail::SightlineResponse resp{.width = p.width, .height = p.height};
#ifdef YR_RUNTIME_HAS_PHASE3
    physics::PhysicsWorld* physics = nullptr;
    if (physics_initialized) {
        if (auto r = physics_world.sync_from_ecs(world); !r) return std::unexpected(r.error());
        physics = &physics_world;
    }
    for (const auto& pair : p.pairs) {
        resp.results.push_back(sightline_detail::check(world, physics, pair, p));
        (resp.results.back().pass ? resp.passed : resp.failed) += 1;
    }
#else
    return make_error(ErrorCode::UnsupportedFeature, "level.sightline needs the physics subsystem.");
#endif
    resp.all_pass = resp.failed == 0;
    std::string out;
    if (glz::write_json(resp, out)) return make_error(ErrorCode::ParseError, "Failed to serialize level.sightline.");
    return out;
}

} // namespace yr::runtime
