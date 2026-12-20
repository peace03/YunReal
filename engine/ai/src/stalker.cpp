// Item 196 (Phase C3): stalker perception (hearing over the acoustic BVH, sight cone + clear line)
// and state machine: patrol -> investigate -> search -> return, chase on sight, retreat on the
// director's order. See brain.hpp.

#include "yunreal/ai/brain.hpp"
#include "yunreal/audio/hearing.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>

namespace yr::ai {

namespace {

constexpr f32 kArriveM = 0.45f;
constexpr f32 kLoudRunMarginDb = 15.0f;   ///< investigate at run speed above threshold + this
constexpr f32 kRetreatOverrideDb = 30.0f; ///< a retreating stalker still turns to very loud noises
constexpr f32 kCloseSenseM = 1.6f;        ///< sensed regardless of the view cone
constexpr f32 kRecoverS = 6.0f;           ///< after a catch: back off, blind and deaf, this long

[[nodiscard]] Vec3 to_vec(const std::array<f32, 3>& a) { return Vec3(a[0], a[1], a[2]); }
[[nodiscard]] std::array<f32, 3> to_arr(const Vec3& v) { return {v.x, v.y, v.z}; }
[[nodiscard]] f32 xz_dist(const Vec3& a, const Vec3& b) { return glm::length(Vec2(a.x - b.x, a.z - b.z)); }
[[nodiscard]] f64 ms_since(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

struct Machine {
    ecs::AiStalker& s;
    const StalkerContext& ctx;
    std::vector<AiEvent>& events;
    Vec3 pos;

    void set_state(const char* st) {
        if (s.state == st) return;
        s.state = st;
        s.state_time_s = 0.0f;
        events.push_back({.kind = "state", .detail = st, .entity = ctx.entity, .position = pos});
    }
    /// Moves toward target at speed; true when there (or stuck / unreachable for a while).
    bool go(const Vec3& target, f32 speed) {
        s.target = to_arr(target);
        if (xz_dist(pos, target) < kArriveM) {
            ctx.crowd->stop(ctx.agent);
            return true;
        }
        ctx.crowd->set_target(ctx.agent, target, speed);
        if (!ctx.crowd->has_path(ctx.agent) && s.state_time_s > 0.5f) return true;
        if (ctx.crowd->stalled(ctx.agent, 1.2f)) return true;
        return ctx.crowd->arrived(ctx.agent) && s.state_time_s > 1.0f;
    }
    [[nodiscard]] Vec3 random_near(const Vec3& c, f32 r) {
        return ctx.nav->random_point_around(c, r, s.rng).value_or(c);
    }
    [[nodiscard]] u32 nearest_waypoint() const {
        u32 best = 0;
        f32 bd = std::numeric_limits<f32>::max();
        for (u32 i = 0; i < ctx.patrol.size(); ++i) {
            const f32 d = xz_dist(pos, ctx.patrol[i]);
            if (d < bd) {
                bd = d;
                best = i;
            }
        }
        return best;
    }
};

} // namespace

void step_stalker(ecs::AiStalker& s, const Vec3& position, const Vec3& forward, const StalkerContext& ctx,
                  const Directive& directive, const StalkerPerception& perception, f32 dt,
                  std::vector<AiEvent>& events, StalkerStepStats& stats) {
    if (s.rng == 0) s.rng = seed_state(s.seed, 0x57A1ull);
    Machine m{s, ctx, events, position};
    s.state_time_s += dt;
    if (directive.dormant) {
        m.set_state("dormant");
        ctx.crowd->stop(ctx.agent);
        return;
    }
    if (s.state == "dormant") m.set_state("patrol");

    // ---- Sight: range, view cone (or very close), clear line through the acoustic BVH.
    const auto ts = std::chrono::steady_clock::now();
    const Vec3 eye = position + Vec3(0.0f, s.eye_height_m, 0.0f);
    bool sees = false;
    f32 sight_dist = std::numeric_limits<f32>::max();
    if (perception.player_valid) {
        const Vec3 to = perception.player_eye - eye;
        sight_dist = glm::length(to);
        if (sight_dist <= s.sight_range_m) {
            const Vec2 f2(forward.x, forward.z);
            const Vec2 t2(to.x, to.z);
            const f32 cos_half = std::cos(glm::radians(s.sight_fov_deg * 0.5f));
            const bool in_cone = glm::length(f2) > 1e-4f && glm::length(t2) > 1e-4f &&
                                 glm::dot(glm::normalize(f2), glm::normalize(t2)) >= cos_half;
            if ((in_cone || sight_dist < kCloseSenseM) && ctx.acoustic != nullptr) {
                sees = ctx.acoustic->empty() || !ctx.acoustic->occluded(eye, perception.player_eye);
            }
        }
    }
    // Awareness builds faster when close; a glimpse at the edge of range takes ~1 s.
    const f32 closeness = perception.player_valid ? std::clamp(1.0f - sight_dist / (std::max)(s.sight_range_m, 0.1f), 0.0f, 1.0f) : 0.0f;
    s.awareness = std::clamp(s.awareness + (sees ? (0.6f + 2.4f * closeness) : -0.4f) * dt, 0.0f, 1.0f);
    const bool spotted = sees && (s.awareness >= 0.5f || sight_dist < kCloseSenseM * 1.5f);
    stats.sees_player = sees;
    stats.sight_ms += ms_since(ts);

    // ---- Hearing: loudest noise over the threshold after walls, doors and edges.
    const auto th = std::chrono::steady_clock::now();
    f32 best_margin = -1.0f;
    audio::SoundAttenuation best{};
    const Noise* best_noise = nullptr;
    static const audio::AcousticGeometry kNoGeometry;
    for (const Noise& n : perception.noises) {
        const audio::SoundAttenuation q = audio::query_sound_attenuation(
            ctx.acoustic != nullptr ? *ctx.acoustic : kNoGeometry, n.position, eye, n.level_db, ctx.hearing_direct_only);
        stats.hearing_queries += 1;
        const f32 margin = q.level_db - s.hearing_threshold_db;
        if (margin >= 0.0f && margin > best_margin) {
            best_margin = margin;
            best = q;
            best_noise = &n;
        }
    }
    stats.hearing_ms += ms_since(th);
    if (best_noise != nullptr) {
        s.last_heard_db = best.level_db;
        s.heard += 1;
        stats.heard += 1;
        events.push_back({.kind = "heard", .detail = best_noise->kind, .entity = ctx.entity,
                          .position = best_noise->position, .value = best.level_db});
    }

    const bool retreat = directive.retreat;
    const bool recovering = s.state == "recover";
    const Vec3 player = directive.player;
    auto deny = [&](const Vec3& p) {
        return directive.deny_radius_m > 0.0f && perception.player_valid && xz_dist(p, player) < directive.deny_radius_m;
    };

    // ---- Transitions from perception.
    if (spotted && !retreat && !recovering) { // a retreat order overrides even a chase (the director's pull-back)
        if (s.state != "chase") {
            events.push_back({.kind = "seen", .entity = ctx.entity, .position = perception.player_feet, .value = sight_dist});
            m.set_state("chase");
        }
        s.last_known = to_arr(perception.player_feet);
        s.state_time_s = 0.0f; // chase: time since last seen
    } else if (best_noise != nullptr && s.state != "chase" && !recovering &&
               (!retreat || best_margin >= kRetreatOverrideDb)) {
        // Where it seemed to come from (the diffracting edge for sounds around a corner), off by an
        // error that shrinks with loudness, snapped onto the mesh.
        const f32 err = s.position_error_m * std::clamp(1.0f - best_margin / 30.0f, 0.15f, 1.0f);
        const f32 ang = nav::random_unit(s.rng) * 6.2831853f;
        const f32 rad = std::sqrt(nav::random_unit(s.rng)) * err;
        Vec3 est = best.apparent_position + Vec3(std::cos(ang) * rad, 0.0f, std::sin(ang) * rad);
        est = ctx.nav->nearest(est, Vec3(2.0f, 3.0f, 2.0f)).value_or(best.apparent_position);
        if (deny(est)) {
            stats.suppressed += 1;
            events.push_back({.kind = "suppressed", .detail = best_noise->kind, .entity = ctx.entity, .position = est});
        } else {
            s.last_known = to_arr(est);
            s.last_heard_db = best.level_db;
            m.set_state("investigate");
            s.state_time_s = 0.0f;
            s.target = to_arr(est); // speed follows last_heard_db (run when loud)
        }
    } else if (directive.hint && (s.state == "patrol" || s.state == "return")) {
        s.last_known = to_arr(*directive.hint);
        s.last_heard_db = s.hearing_threshold_db; // walk, not run
        m.set_state("investigate");
    }
    if (retreat && s.state != "retreat" && !recovering && !(s.state == "investigate" && !deny(to_vec(s.last_known)))) {
        m.set_state("retreat");
    }
    if (!retreat && s.state == "retreat") m.set_state("return");

    // ---- State behaviour.
    const Vec3 last_known = to_vec(s.last_known);
    if (s.state == "chase") {
        if (perception.player_valid && sees && xz_dist(position, perception.player_feet) < s.catch_radius_m) {
            s.catches += 1;
            events.push_back({.kind = "caught", .entity = ctx.entity, .position = perception.player_feet});
            m.set_state("recover"); // the game's fail beat; the stalker backs off instead of re-catching
        } else if (s.state_time_s > s.lose_s) {
            m.set_state("search");
        } else {
            (void)m.go(last_known, s.run_speed_mps);
        }
        return;
    }
    if (s.state == "investigate") {
        const bool loud = s.last_heard_db - s.hearing_threshold_db >= kLoudRunMarginDb;
        if (m.go(last_known, loud ? s.run_speed_mps : s.walk_speed_mps)) m.set_state("search");
        return;
    }
    if (s.state == "search") {
        if (s.state_time_s >= s.search_s) {
            m.set_state("return");
            return;
        }
        const Vec3 tgt = to_vec(s.target);
        if (s.state_time_s <= dt || m.go(tgt, s.walk_speed_mps * 0.8f)) {
            Vec3 p = m.random_near(last_known, s.search_radius_m);
            if (deny(p)) p = position;
            s.target = to_arr(p);
        }
        return;
    }
    if (s.state == "recover" && s.state_time_s >= kRecoverS) m.set_state("return");
    if (ctx.patrol.empty()) {
        ctx.crowd->stop(ctx.agent);
        if (s.state != "retreat" && s.state != "recover") m.set_state("patrol");
        return;
    }
    if (s.state == "retreat" || s.state == "recover") {
        // The waypoint farthest from the player (ties: lowest index).
        u32 far = 0;
        f32 fd = -1.0f;
        for (u32 i = 0; i < ctx.patrol.size(); ++i) {
            const f32 d = xz_dist(ctx.patrol[i], player);
            if (d > fd + 1e-3f) {
                fd = d;
                far = i;
            }
        }
        (void)m.go(ctx.patrol[far], s.walk_speed_mps);
        return;
    }
    if (s.state == "return") {
        const u32 w = m.nearest_waypoint();
        if (m.go(ctx.patrol[w], s.walk_speed_mps)) {
            s.patrol_index = w;
            m.set_state("patrol");
        }
        return;
    }
    // patrol
    m.set_state("patrol");
    s.patrol_index %= static_cast<u32>(ctx.patrol.size());
    Vec3 wp = ctx.patrol[s.patrol_index];
    if (deny(wp)) { // the director keeps the route away from the player
        s.patrol_index = (s.patrol_index + 1) % static_cast<u32>(ctx.patrol.size());
        wp = ctx.patrol[s.patrol_index];
    }
    const bool there = m.go(wp, s.walk_speed_mps);
    const bool blocked = !ctx.crowd->has_path(ctx.agent) ||
                         (ctx.crowd->arrived(ctx.agent) && !ctx.crowd->path_complete(ctx.agent));
    if (!there && blocked) { // unreachable waypoint (e.g. behind a closed door): skip it
        s.patrol_index = (s.patrol_index + 1) % static_cast<u32>(ctx.patrol.size());
        s.state_time_s = 0.0f;
    } else if (!there) {
        s.state_time_s = 0.0f; // walking: the pause counts from arrival
    } else if (s.state_time_s >= s.patrol_pause_s) {
        s.patrol_index = (s.patrol_index + 1) % static_cast<u32>(ctx.patrol.size());
        s.state_time_s = 0.0f;
    }
}

} // namespace yr::ai
