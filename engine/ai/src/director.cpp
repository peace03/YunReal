// Item 196 (Phase C3): AI director - tension pacing and approach permission (see brain.hpp).

#include "yunreal/ai/brain.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace yr::ai {

u64 seed_state(u32 seed, u64 salt) noexcept {
    u64 s = (static_cast<u64>(seed) << 32) ^ (salt * 0x9E3779B97F4A7C15ull) ^ 0xD1B54A32D192ED03ull;
    (void)nav::next_random(s);
    return s == 0 ? 0x196ull : s;
}

namespace {

void enter(ecs::AiDirector& d, const char* phase, std::vector<AiEvent>& events, const Vec3& player) {
    d.phase = phase;
    d.phase_time_s = 0.0f;
    events.push_back({.kind = "phase", .detail = phase, .position = player, .value = d.tension});
}

} // namespace

DirectorResult step_director(ecs::AiDirector& d, const Vec3& player, bool wake, std::span<const StalkerView> stalkers,
                             const nav::NavMesh& nav, f32 dt, std::vector<AiEvent>& events) {
    DirectorResult out;
    out.directive.player = player;
    if (d.rng == 0) d.rng = seed_state(d.seed, 0xD12Eull);
    d.phase_time_s += dt;

    // Tension: proximity of the closest stalker (1 at contact, 0 beyond proximity_radius) and any
    // pursuit push it up; calm time lets it decay.
    f32 proximity = 0.0f;
    bool chasing = false;
    for (const StalkerView& s : stalkers) {
        const f32 dist = glm::length(Vec2(s.position.x - player.x, s.position.z - player.z));
        if (d.proximity_radius_m > 0.0f) proximity = (std::max)(proximity, 1.0f - dist / d.proximity_radius_m);
        chasing = chasing || s.chasing;
    }
    proximity = std::clamp(proximity, 0.0f, 1.0f);
    const f32 drive = chasing ? 1.0f : proximity;
    if (d.phase != "dormant") {
        d.tension += (d.tension_rise_per_s * drive - d.tension_decay_per_s * (1.0f - drive)) * dt;
        d.tension = std::clamp(d.tension, 0.0f, 1.0f);
    }

    if (d.phase == "dormant") {
        if (!wake) {
            out.directive.dormant = true;
            return out;
        }
        enter(d, "build_up", events, player); // the waking noise is heard this very step
    }
    if (d.phase == "build_up") {
        if (d.tension >= d.peak_threshold) {
            enter(d, "peak", events, player);
        } else {
            d.hint_timer_s += dt;
            const bool all_idle = std::ranges::all_of(stalkers, [](const StalkerView& s) { return s.idle; });
            if (d.hint_interval_s > 0.0f && d.hint_timer_s >= d.hint_interval_s && all_idle && !stalkers.empty()) {
                d.hint_timer_s = 0.0f;
                if (const auto p = nav.random_point_around(player, d.hint_radius_m, d.rng)) {
                    // The closest stalker (ties: lowest index) gets the hint.
                    f32 best = std::numeric_limits<f32>::max();
                    for (usize i = 0; i < stalkers.size(); ++i) {
                        const f32 dist = glm::length(stalkers[i].position - *p);
                        if (dist < best) {
                            best = dist;
                            out.hint_stalker = static_cast<i32>(i);
                        }
                    }
                    out.directive.hint = *p;
                    d.hints += 1;
                    events.push_back({.kind = "hint", .detail = "director", .position = *p, .value = d.tension});
                }
            }
        }
    } else if (d.phase == "peak") {
        // Free hunt for peak_hold_s once tension saturates, then the director pulls the stalkers back.
        if (d.tension < d.peak_threshold * 0.5f) {
            enter(d, "build_up", events, player);
        } else if (d.phase_time_s >= d.peak_hold_s) {
            enter(d, "relax", events, player);
        }
    } else if (d.phase == "relax") {
        out.directive.retreat = true;
        out.directive.deny_radius_m = d.relax_distance_m;
        if (d.phase_time_s >= d.relax_s) {
            d.tension = (std::min)(d.tension, d.peak_threshold * 0.4f);
            d.hint_timer_s = 0.0f;
            enter(d, "build_up", events, player);
            out.directive.retreat = false;
            out.directive.deny_radius_m = 0.0f;
        }
    } else {
        enter(d, "build_up", events, player); // unknown authored phase
    }
    return out;
}

} // namespace yr::ai
