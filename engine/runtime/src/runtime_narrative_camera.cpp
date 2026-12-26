// Item 208 (Phase D1-d): camera directors and greybox telemetry (see runtime_narrative.cpp).
// A CameraDirector entity gets its Transform / Camera.fov_deg written every rendered frame from the
// priority stack (or the FSM comparison): base shot from CameraDirector.shot, cutscene requests
// from active CameraShot entities, MCP camera.director pushes. Collision queries go to Jolt
// (sphere cast, ray, sphere overlap; characters have no bodies, so only level geometry and props
// count). Telemetry samples the target (or camera) position and the camera forward ray.

#include "runtime_narrative_state.hpp"

#include "yunreal/ecs/transform_math.hpp"

#include <algorithm>
#include <cmath>

namespace yr::runtime {

namespace {

[[nodiscard]] Vec3 world_pos(flecs::entity e) {
    if (!e.is_valid() || !e.is_alive() || !e.has<ecs::Transform>()) return Vec3(0.0f);
    const Mat4 m = ecs::world_matrix(e, e.get<ecs::Transform>());
    return Vec3(m[3]);
}

[[nodiscard]] flecs::entity find(flecs::world& w, const std::string& id) {
    if (id.empty()) return flecs::entity{};
    return w.lookup(id.c_str());
}

[[nodiscard]] bool finite3(const Vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

} // namespace

void EngineRuntime::Impl::update_camera_directors(f32 dt) {
    NarrativeRuntime& nr = *narrative;
    flecs::world& w = world.raw();
    const auto collision_of = [this](const ecs::CameraDirector& cd) {
        narrative::CollisionQuery q;
#ifdef YR_RUNTIME_HAS_PHASE3
        if (cd.collide && physics_initialized) {
            const physics::QueryFilter filter{.layer_mask = cd.collide_mask, .ignore_thin_m = std::max(cd.ignore_thin_m, 0.0f)};
            q.cast = [this, filter](const Vec3& o, const Vec3& d, f32 r, f32 max_d) -> std::optional<f32> {
                const auto hit = r > 0.0f ? physics_world.cast_sphere(o, r, d, max_d, filter) : physics_world.raycast(o, d, max_d, filter);
                if (!hit) return std::nullopt;
                return hit->distance;
            };
            q.overlap = [this, filter](const Vec3& c, f32 r) { return !physics_world.overlap_sphere(c, r, filter).empty(); };
        }
#else
        (void)this;
        (void)cd;
#endif
        return q;
    };
    const f32 aspect = render_height > 0u ? static_cast<f32>(render_width) / static_cast<f32>(render_height) : 16.0f / 9.0f;
    // Active CameraShot entities (cutscene requests), deterministic order by entity id.
    std::vector<std::pair<u64, narrative::CameraPose>> shots;
    w.each([&](flecs::entity e, const ecs::CameraShot& cs, const ecs::Transform& tr) {
        if (!cs.active) return;
        const Vec3 p = world_pos(e);
        narrative::CameraPose pose;
        const flecs::entity look = find(w, cs.look_at);
        if (look.is_valid() && look.is_alive()) {
            // Characters (feet origin): aim at the head.
            const Vec3 at = world_pos(look) + Vec3(0.0f, look.has<ecs::SkinnedCharacter>() ? 1.45f : 0.0f, 0.0f);
            pose = narrative::look_from_to(p, at, cs.fov_deg);
        } else {
            pose = {.position = p, .yaw_deg = tr.rotation_euler_deg[1], .pitch_deg = tr.rotation_euler_deg[0],
                    .fov_deg = cs.fov_deg};
        }
        shots.emplace_back(e.id(), pose);
    });
    std::ranges::sort(shots, [](const auto& a, const auto& b) { return a.first < b.first; });

    w.each([&](flecs::entity e, const ecs::CameraDirector& cd, ecs::Transform& tr, ecs::Camera& cam) {
        if (!cd.enabled) return;
        const std::string name = e.name().c_str();
        if (!nr.cameras.contains(e.id()) && !name.empty()) {
            // scene.patch re-creates entities: carry the director (pose, stack, stats) over by name.
            for (auto it = nr.cameras.begin(); it != nr.cameras.end(); ++it) {
                if (it->second.name == name && it->second.seen != nr.frame) {
                    auto moved = std::move(it->second);
                    nr.cameras.erase(it);
                    // CameraShot entities were re-created too: their requests are re-pushed below.
                    for (const auto& [shot, req] : moved.shot_requests) (void)narrative::director_pop(moved.stack, req);
                    moved.shot_requests.clear();
                    nr.cameras.emplace(e.id(), std::move(moved));
                    break;
                }
            }
        }
        auto& c = nr.cameras[e.id()];
        c.name = name;
        c.seen = nr.frame;
        narrative::DirectorConfig cfg;
        cfg.explore_arm = std::clamp(cd.arm_length, 0.2f, 50.0f);
        cfg.pivot_height = std::clamp(cd.pivot_height, 0.0f, 5.0f);
        cfg.probe_radius = std::clamp(cd.probe_radius, 0.0f, 2.0f);
        cfg.blend_s = std::clamp(cd.blend_s, 0.0f, 10.0f);
        cfg.inertialize = cd.transition == "inertialize";
        if (camera_comfort.fov_deg > 0.0f) cfg.explore_fov = camera_comfort.fov_deg;
        const narrative::CollisionQuery cq = collision_of(cd);

        narrative::DirectorInputs in;
        in.dt = dt;
        const flecs::entity target = find(w, cd.target);
        if (target.is_valid() && target.is_alive() && target.has<ecs::Transform>()) {
            in.target_feet = world_pos(target);
            // Character facing f looks along (sin f, 0, cos f); camera yaw y looks along (-sin y, 0, -cos y).
            in.target_yaw_deg = target.get<ecs::Transform>().rotation_euler_deg[1] + 180.0f;
        } else {
            in.target_feet = Vec3(tr.position[0], tr.position[1] - cfg.pivot_height, tr.position[2]);
            in.target_yaw_deg = tr.rotation_euler_deg[1];
        }
        const flecs::entity partner = find(w, cd.partner);
        if (partner.is_valid() && partner.is_alive()) {
            in.has_partner = true;
            in.partner_head = world_pos(partner) + Vec3(0.0f, 1.6f, 0.0f);
        }
        const flecs::entity focus = find(w, cd.focus);
        if (focus.is_valid() && focus.is_alive()) {
            in.has_focus = true;
            in.focus = world_pos(focus);
        }
        if (!finite3(in.target_feet) || !std::isfinite(in.target_yaw_deg)) return;

        c.frame_target(cd, cfg, cq, cam, aspect, in);

        narrative::CameraPose pose;
        if (cd.mode == "fsm") {
            narrative::ShotKind want = narrative::parse_shot_kind(cd.shot).value_or(narrative::ShotKind::Explore);
            if (!shots.empty()) {
                want = narrative::ShotKind::Cutscene;
                c.fsm.authored = shots.back().second;
            }
            if (const auto* top = narrative::director_top(c.stack); top != nullptr && top->priority >= 0) {
                // MCP pushes in fsm mode: the latest request wins (no priorities in the FSM).
                const auto newest = std::ranges::max_element(c.stack.stack, {}, &narrative::CameraRequest::order);
                want = newest->kind;
                if (want == narrative::ShotKind::Cutscene) c.fsm.authored = newest->authored;
            }
            narrative::fsm_request(c.fsm, want, c.fsm.authored);
            pose = narrative::fsm_update(c.fsm, cfg, in, cq);
        } else {
            // Base shot request follows CameraDirector.shot.
            const std::string base = cd.shot == "scan" || cd.shot == "dialogue" ? cd.shot : "explore";
            if (base != c.base_kind) {
                if (c.base_request != 0) (void)narrative::director_pop(c.stack, c.base_request);
                c.base_request = 0;
                c.base_kind = base;
                if (base != "explore") {
                    const auto k = *narrative::parse_shot_kind(base);
                    c.base_request = narrative::director_push(c.stack, k, narrative::default_priority(k));
                }
            }
            // CameraShot requests.
            for (auto it = c.shot_requests.begin(); it != c.shot_requests.end();) {
                const bool still = std::ranges::any_of(shots, [&](const auto& s) { return s.first == it->first; });
                if (!still) {
                    (void)narrative::director_pop(c.stack, it->second);
                    it = c.shot_requests.erase(it);
                } else {
                    ++it;
                }
            }
            for (const auto& [id, shot_pose] : shots) {
                const flecs::entity se(w, id);
                const i32 prio = se.get<ecs::CameraShot>().priority;
                auto it = c.shot_requests.find(id);
                if (it == c.shot_requests.end()) {
                    c.shot_requests[id] = narrative::director_push(c.stack, narrative::ShotKind::Cutscene, prio, shot_pose);
                } else {
                    for (auto& r : c.stack.stack) {
                        if (r.id == it->second) r.authored = shot_pose;
                    }
                }
            }
            pose = narrative::director_update(c.stack, cfg, in, cq);
        }
        if (!finite3(pose.position) || !std::isfinite(pose.yaw_deg) || !std::isfinite(pose.pitch_deg)) return;
        c.pose = pose;
        c.mode = cd.mode == "fsm" ? "fsm" : "stack";
        // Written in world space: the director entity is expected to be a root (no parent).
        tr.position = {pose.position.x, pose.position.y, pose.position.z};
        tr.rotation_euler_deg = {pose.pitch_deg, pose.yaw_deg, 0.0f};
        cam.fov_deg = std::clamp(pose.fov_deg, 5.0f, 150.0f);
    });
    std::erase_if(nr.cameras, [&](const auto& kv) { return kv.second.seen != nr.frame; });
}

void EngineRuntime::Impl::sample_telemetry(f32 dt) {
    NarrativeRuntime& nr = *narrative;
    flecs::world& w = world.raw();
    flecs::entity te;
    w.each([&](flecs::entity e, const ecs::GreyboxTelemetry& t) {
        if (!te.is_valid() && t.enabled) te = e;
    });
    if (!te.is_valid()) {
        nr.telemetry_ready = false;
        return;
    }
    const ecs::GreyboxTelemetry& t = te.get<ecs::GreyboxTelemetry>();
    const std::string te_name = te.name().c_str();
    if (nr.telemetry_ready && nr.telemetry_entity != te.id() && !te_name.empty() && te_name == nr.telemetry_name) {
        nr.telemetry_entity = te.id(); // re-created by scene.patch: keep recording
    }
    if (!nr.telemetry_ready || nr.telemetry_entity != te.id()) {
        nr.telemetry_entity = te.id();
        nr.telemetry_name = te_name;
        auto r = narrative::telemetry_reset(
            nr.telemetry, {.origin = t.origin, .cell_m = t.cell_m, .cells_x = t.cells_x, .cells_z = t.cells_z});
        nr.telemetry_ready = r.has_value();
        nr.telemetry_error = r ? std::string{} : describe(r.error());
        nr.telemetry_clock = 0.0f;
        nr.telemetry_time = 0.0f;
        if (!nr.telemetry_ready) return;
    }
    if (!(t.sample_hz > 0.0f) || !std::isfinite(t.sample_hz)) return;
    const f32 period = 1.0f / std::min(t.sample_hz, 240.0f);
    nr.telemetry_clock += dt;
    nr.telemetry_time += dt;
    if (nr.telemetry_clock < period) return;
    const f32 covered = nr.telemetry_clock;
    nr.telemetry_clock = 0.0f;
    // Camera: the primary one (as the renderer picks it).
    flecs::entity cam_e;
    w.each([&](flecs::entity e, const ecs::Camera& cam, const ecs::Transform&) {
        if (!cam_e.is_valid() || cam.primary) cam_e = e;
    });
    narrative::TelemetrySample s;
    s.t = nr.telemetry_time;
    const flecs::entity target = find(w, t.target);
    const Vec3 pos = target.is_valid() && target.is_alive() ? world_pos(target) : world_pos(cam_e);
    s.pos = {pos.x, pos.y, pos.z};
    // Location: the graph location of the nearest clue entity (XZ, within 5 m): rooms without
    // authored volumes still get time-per-location.
    if (nr.graph) {
        f32 best = 25.0f;
        w.each([&](flecs::entity e, const ecs::NarrativeClue& c) {
            if (!c.enabled) return;
            const u32 n = narrative::find_node(*nr.graph, c.node);
            if (n == narrative::kNoNode || nr.graph->def.nodes[n].location.empty()) return;
            const Vec3 p = world_pos(e);
            const f32 d2 = (p.x - pos.x) * (p.x - pos.x) + (p.z - pos.z) * (p.z - pos.z);
            if (d2 < best) {
                best = d2;
                s.location = nr.graph->def.nodes[n].location;
            }
        });
    }
#ifdef YR_RUNTIME_HAS_PHASE3
    if (physics_initialized && cam_e.is_valid()) {
        const ecs::Transform& ct = cam_e.get<ecs::Transform>();
        const Mat4 rot = ecs::euler_yxz_deg_to_mat4(ct.rotation_euler_deg);
        const Vec3 fwd = Vec3(rot * Vec4(0.0f, 0.0f, -1.0f, 0.0f));
        const Vec3 origin = world_pos(cam_e);
        if (auto hit = physics_world.raycast(origin, fwd, std::clamp(t.gaze_range_m, 0.1f, 1000.0f)); hit) {
            s.gaze_hit = true;
            s.gaze = {hit->point.x, hit->point.y, hit->point.z};
            const flecs::entity he(w, hit->user_data);
            if (hit->user_data != 0 && he.is_alive()) s.gaze_entity = he.name().c_str();
        }
    }
#endif
    narrative::telemetry_add(nr.telemetry, s, covered);
}

} // namespace yr::runtime
