// Item 196 (Phase C3): AI world step - director, stalker brains, crowd motion, ECS write-back.

#include "yunreal/ai/ai_world.hpp"

#include "yunreal/ecs/transform_math.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ranges>

namespace yr::ai {

flecs::entity find_entity(const flecs::world& w, std::string_view id);
u64 stable_key(flecs::entity e);

namespace {

[[nodiscard]] f64 ms_since(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

[[nodiscard]] bool idle_state(const std::string& s) { return s == "patrol" || s == "return"; }

} // namespace

bool AiWorld::scene_uses(const ecs::World& world) {
    const flecs::world& w = world.raw();
    return w.count<ecs::AiStalker>() > 0 || w.count<ecs::AiDirector>() > 0 || w.count<ecs::AiNavigation>() > 0;
}

void AiWorld::reset() {
    nav_.clear();
    crowd_.init(nullptr, {});
    acoustic_ = {};
    nav_signature_.clear();
    static_hash_ = acoustic_hash_ = 0;
    acoustic_age_ = step_count_ = 0;
    built_ = false;
    boxes_.clear();
    stalkers_.clear();
    door_states_.clear();
    closed_leaves_.clear();
    obstacle_keys_.clear();
    noises_.clear();
    pending_.clear();
    events_.clear();
    have_last_player_ = false;
    stride_m_ = 0.0f;
    stats_ = {};
    history_count_ = history_head_ = 0;
}

void AiWorld::push_noise(const Noise& noise) {
    if (pending_.size() < 64) pending_.push_back(noise);
}

std::vector<std::pair<u64, Vec3>> AiWorld::stalker_positions() const {
    std::vector<std::pair<u64, Vec3>> out;
    for (const auto& [id, s] : stalkers_) out.emplace_back(id, crowd_.position(s.agent));
    std::ranges::sort(out, [](const auto& a, const auto& b) { return a.first < b.first; });
    return out;
}

AiCostSummary AiWorld::cost_summary() const {
    AiCostSummary out;
    out.samples = history_count_;
    if (history_count_ == 0) return out;
    std::vector<f32> v(history_.begin(), history_.begin() + history_count_);
    std::ranges::sort(v);
    const auto pct = [&](f64 p) { return static_cast<f64>(v[static_cast<usize>(p * static_cast<f64>(v.size() - 1) + 0.5)]); };
    out.p50_ms = pct(0.50);
    out.p95_ms = pct(0.95);
    out.p99_ms = pct(0.99);
    out.max_ms = v.back();
    out.nav_update_max_ms = *std::max_element(nav_history_.begin(), nav_history_.begin() + history_count_);
    return out;
}

Result<void> AiWorld::step(ecs::World& world, f32 dt) {
    const auto t0 = std::chrono::steady_clock::now();
    flecs::world& w = world.raw();
    ++step_count_;
    if (auto r = sync_scene(world); !r) return r;
    stats_.scene_ms = ms_since(t0) - stats_.nav_update_ms;

    // Player: the director's entity, else the first Interactor / CharacterController.
    ecs::AiDirector* dir = nullptr;
    flecs::entity dir_e;
    w.each([&](flecs::entity e, ecs::AiDirector& d) {
        if (dir == nullptr && d.enabled) {
            dir = &d;
            dir_e = e;
        }
    });
    flecs::entity player = dir != nullptr ? find_entity(w, dir->player) : flecs::entity{};
    if (!player.is_valid()) {
        w.each([&](flecs::entity e, const ecs::Interactor&) {
            if (!player.is_valid()) player = e;
        });
    }
    if (!player.is_valid()) {
        w.each([&](flecs::entity e, const ecs::CharacterController&) {
            if (!player.is_valid()) player = e;
        });
    }
    const bool player_valid = player.is_valid() && player.has<ecs::Transform>();
    const Vec3 player_eye = player_valid ? Vec3(ecs::world_matrix(player)[3]) : Vec3(0.0f);
    Vec3 player_feet = player_eye;
    if (player_valid) {
        // Feet below the eye (the character's eye height), snapped onto the mesh close by: a nearest
        // query from the eye alone could pick a roof top over a floor eroded next to a wall.
        const ecs::CharacterController* cc = player.try_get<ecs::CharacterController>();
        const Vec3 below = player_eye - Vec3(0.0f, cc != nullptr ? cc->eye_height : 1.6f, 0.0f);
        player_feet = nav_.nearest(below, Vec3(1.0f, 0.6f, 1.0f)).value_or(below);
    }
    gather_noises(world, player_feet, player_valid, dt);
    stats_.player_feet = player_feet;
    stats_.noises = static_cast<u32>(noises_.size());

    // Stalkers in entity order (deterministic agent creation and stepping).
    std::vector<flecs::entity> ents;
    w.each([&](flecs::entity e, const ecs::AiStalker& s) {
        if (s.enabled && e.has<ecs::Transform>()) ents.push_back(e);
    });
    std::ranges::sort(ents, [](flecs::entity a, flecs::entity b) { return stable_key(a) < stable_key(b); });
    std::vector<StalkerView> views;
    views.reserve(ents.size());
    for (const flecs::entity e : ents) {
        const ecs::AiStalker& s = e.get<ecs::AiStalker>();
        auto [it, fresh] = stalkers_.try_emplace(stable_key(e));
        StalkerEntry& se = it->second;
        if (fresh) {
            const Vec3 at(ecs::world_matrix(e)[3]);
            se.agent = crowd_.add_agent(at, {.radius_m = s.radius_m, .max_speed_mps = (std::max)(s.run_speed_mps, s.walk_speed_mps)});
            const f32 yaw = glm::radians(e.get<ecs::Transform>().rotation_euler_deg[1]);
            se.forward = Vec3(-std::sin(yaw), 0.0f, -std::cos(yaw));
        } else if (const Vec3 at(ecs::world_matrix(e)[3]); se.written_set && glm::length(at - se.written) > 0.05f) {
            // Moved by someone else (scene.patch, a script): follow it instead of overwriting it.
            crowd_.teleport(se.agent, nav_.nearest(at, Vec3(1.0f, 2.5f, 1.0f)).value_or(at));
            const f32 yaw = glm::radians(e.get<ecs::Transform>().rotation_euler_deg[1]);
            se.forward = Vec3(-std::sin(yaw), 0.0f, -std::cos(yaw));
        }
        std::string key;
        for (const std::string& p : s.patrol) key += p + "|";
        if (fresh || key != se.patrol_key) {
            se.patrol.clear();
            for (const std::string& p : s.patrol) {
                if (const flecs::entity wp = find_entity(w, p); wp.is_valid()) {
                    const Vec3 at(ecs::world_matrix(wp)[3]);
                    se.patrol.push_back(nav_.nearest(at, Vec3(1.0f, 2.5f, 1.0f)).value_or(at));
                }
            }
            se.patrol_key = key;
            se.body = find_entity(w, s.body).id();
            se.body_rest_set = false;
        } else if (se.body != 0 && !flecs::entity(w, se.body).is_alive()) {
            se.body = find_entity(w, s.body).id(); // scene rebuilt: same child, new id
        }
        views.push_back({.position = crowd_.position(se.agent), .chasing = s.state == "chase", .idle = idle_state(s.state)});
    }
    stats_.stalkers = static_cast<u32>(ents.size());

    // Director.
    const auto td = std::chrono::steady_clock::now();
    DirectorResult dr;
    if (dir != nullptr) {
        bool wake = dir->wake_door.empty();
        if (!wake) {
            const flecs::entity door = find_entity(w, dir->wake_door);
            const ecs::PressureDoor* pd = door.is_valid() ? door.try_get<ecs::PressureDoor>() : nullptr;
            wake = pd == nullptr || pd->state != "locked";
        }
        dr = step_director(*dir, player_feet, wake, views, nav_, dt, events_);
        dir_e.modified<ecs::AiDirector>();
    }
    stats_.director_ms = ms_since(td);

    // Brains.
    const auto tb = std::chrono::steady_clock::now();
    stats_.hearing_queries = 0;
    stats_.hearing_ms = stats_.sight_ms = 0.0;
    for (usize i = 0; i < ents.size(); ++i) {
        const flecs::entity e = ents[i];
        StalkerEntry& se = stalkers_.at(stable_key(e));
        ecs::AiStalker& s = e.get_mut<ecs::AiStalker>();
        Directive directive = dr.directive;
        if (dr.hint_stalker != static_cast<i32>(i)) directive.hint.reset();
        StalkerStepStats st;
        const StalkerContext ctx{.nav = &nav_, .crowd = &crowd_, .agent = se.agent, .acoustic = &acoustic_,
                                 .hearing_direct_only = hearing_direct_only_, .patrol = se.patrol, .entity = e.id()};
        step_stalker(s, crowd_.position(se.agent), se.forward, ctx, directive,
                     {.player_eye = player_eye, .player_feet = player_feet, .player_valid = player_valid, .noises = noises_},
                     dt, events_, st);
        stats_.hearing_queries += st.hearing_queries;
        stats_.heard_total += st.heard;
        stats_.suppressed_total += st.suppressed;
        stats_.hearing_ms += st.hearing_ms;
        stats_.sight_ms += st.sight_ms;
    }
    stats_.brain_ms = ms_since(tb);

    // Motion, then write back (feet + yaw; gait bob on the body child).
    const auto tc = std::chrono::steady_clock::now();
    crowd_.step(dt);
    stats_.crowd_ms = ms_since(tc);
    for (const flecs::entity e : ents) {
        StalkerEntry& se = stalkers_.at(stable_key(e));
        ecs::AiStalker& s = e.get_mut<ecs::AiStalker>();
        const Vec3 p = crowd_.position(se.agent);
        const Vec3 v = crowd_.velocity(se.agent);
        const f32 speed = glm::length(Vec2(v.x, v.z));
        if (speed > 0.05f) se.forward = glm::normalize(Vec3(v.x, 0.0f, v.z));
        ecs::Transform t = e.get<ecs::Transform>();
        t.position = {p.x, p.y, p.z};
        t.rotation_euler_deg[1] = glm::degrees(std::atan2(-se.forward.x, -se.forward.z));
        e.set<ecs::Transform>(t);
        se.written = Vec3(ecs::world_matrix(e)[3]);
        se.written_set = true;
        s.gait_phase = std::fmod(s.gait_phase + speed * dt * 2.4f, 6.2831853f);
        if (se.body != 0) {
            const flecs::entity b(w, se.body);
            if (b.is_alive() && b.has<ecs::Transform>()) {
                ecs::Transform bt = b.get<ecs::Transform>();
                if (!se.body_rest_set) {
                    se.body_rest = bt.position;
                    se.body_rest_set = true;
                }
                const f32 amp = std::clamp(speed * 0.02f, 0.0f, 0.06f);
                bt.position = se.body_rest;
                bt.position[1] += std::abs(std::sin(s.gait_phase)) * amp;
                bt.rotation_euler_deg[2] = std::sin(s.gait_phase) * amp * 60.0f;
                b.set<ecs::Transform>(bt);
            }
        }
        e.modified<ecs::AiStalker>();
    }

    const nav::NavStats& ns = nav_.stats();
    stats_.active = true;
    stats_.obstacles = ns.obstacles;
    stats_.nav_tiles = ns.tiles_x * ns.tiles_z;
    stats_.nav_polys = ns.polys;
    stats_.nav_disabled_polys = ns.disabled_polys;
    stats_.nav_build_ms = ns.build_ms;
    stats_.nav_rebuilt_tiles = ns.total_rebuilt_tiles;
    stats_.step_ms = ms_since(t0);
    history_[history_head_] = static_cast<f32>(stats_.step_ms);
    nav_history_[history_head_] = static_cast<f32>(stats_.nav_update_ms);
    history_head_ = (history_head_ + 1) % static_cast<u32>(history_.size());
    history_count_ = (std::min)(history_count_ + 1, static_cast<u32>(history_.size()));
    if (events_.size() > 256) events_.erase(events_.begin(), events_.begin() + static_cast<std::ptrdiff_t>(events_.size() - 256));
    return {};
}

} // namespace yr::ai
