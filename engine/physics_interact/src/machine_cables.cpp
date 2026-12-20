// Item 195 (Phase C2): MachineWorld XPBD cables (see machine_world.hpp): anchors clamped to the
// post-step entity poses, one broad-phase query per cable per step, narrow-phase rays per substep.
#include "yunreal/physics_interact/machine_world.hpp"

#include "machine_world_detail.hpp"

#include <algorithm>
#include <iterator>

namespace yr::physics_interact {

using machine_detail::put_sig;
using machine_detail::v3;
using machine_detail::world_point;

void MachineWorld::step_cables(ecs::World& world, physics::PhysicsWorld& physics, f32 dt) {
    flecs::world& w = world.raw();
    for (auto it = cables_.begin(); it != cables_.end();) {
        const flecs::entity e(w, it->first);
        it = (e.is_alive() && e.has<ecs::Cable>()) ? std::next(it) : cables_.erase(it);
    }
    w.each([&](flecs::entity e, const ecs::Cable& c) {
        CableEntry& ce = cables_[e.id()];
        if (const std::string ids = c.start + '\n' + c.end;
            ids != ce.ids || !flecs::entity(w, ce.start).is_alive() || !flecs::entity(w, ce.end).is_alive()) {
            const flecs::entity se = c.start.empty() ? e : find_scene_entity(w, c.start);
            const flecs::entity ee = find_scene_entity(w, c.end);
            ce.start = se.is_valid() ? se.id() : 0;
            ce.end = ee.is_valid() ? ee.id() : 0;
            ce.ids = ids;
        }
        if (ce.start == 0 || ce.end == 0) return;
        const flecs::entity s(w, ce.start);
        const flecs::entity en(w, ce.end);
        const Vec3 a = world_point(s, v3(c.start_offset));
        const Vec3 b = world_point(en, v3(c.end_offset));
        std::string sig;
        put_sig(sig, c.length_m, c.segments, c.radius_m, c.stretch_compliance, c.bend_compliance, c.damping, c.substeps,
                c.friction);
        if (!ce.sim.initialized() || ce.signature != sig) {
            ce.sim.reset({.segments = c.segments, .length_m = c.length_m, .radius_m = c.radius_m,
                          .stretch_compliance = c.stretch_compliance, .bend_compliance = c.bend_compliance,
                          .damping = c.damping, .substeps = c.substeps, .friction = c.friction},
                         a, b);
            ce.signature = std::move(sig);
            ce.fresh = true;
        }
        ce.radius = c.radius_m;
        const u64 ignore_a = s.id();
        const u64 ignore_b = en.id();
        CableCollider collider;
        if (c.collide && !ce.sim.sleeping()) {
            const bool cached = cable_bp_once_;
            if (cached) {
                // Broad phase once per step: particles + anchors, padded by the reach of one step.
                Vec3 lo = glm::min(a, b);
                Vec3 hi = glm::max(a, b);
                for (const Vec3& p : ce.sim.positions()) {
                    lo = glm::min(lo, p);
                    hi = glm::max(hi, p);
                }
                const Vec3 pad(c.radius_m + 0.5f);
                candidates_ = physics.bodies_in_aabb(lo - pad, hi + pad, {.ignore_user_data = ignore_a});
                std::erase_if(candidates_, [&physics, ignore_b](physics::BodyHandle h) {
                    return physics.body_user_data(h) == ignore_b;
                });
                stats_.cable_candidates += static_cast<u32>(candidates_.size());
            }
            collider = [this, cached, &physics, ignore_a, ignore_b](const Vec3& from, const Vec3& to, f32 r, Vec3& out_p,
                                                                    Vec3& out_n) {
                const Vec3 d = to - from;
                const f32 len = glm::length(d);
                // Sweep the motion plus the radius; a resting particle probes along gravity.
                const Vec3 dir = len > 1e-6f ? d / len : Vec3(0.0f, -1.0f, 0.0f);
                const auto hit = cached ? physics.raycast_bodies(candidates_, from, dir, len + r)
                                        : physics.raycast(from, dir, len + r, {.ignore_user_data = ignore_a});
                if (!hit || hit->user_data == ignore_b) return false;
                // Started inside a solid (fraction 0): no meaningful push-out direction.
                if (hit->distance > len + r || hit->distance <= 1e-6f) return false;
                out_n = hit->normal;
                // Stop one radius short along the sweep, never behind its start: an offset along the
                // hit normal teleports particles at box edges (the neighbouring face's normal) and a
                // back-off past the start pushes grazing particles along the surface (energy gain).
                out_p = from + dir * (std::max)(hit->distance - r, 0.0f);
                return true;
            };
        }
        if (ce.fresh && collider) {
            (void)ce.sim.drape(collider);
            ce.fresh = false;
        }
        const XpbdCableStats st = ce.sim.step(dt, a, b, collider);
        stats_.cable_particles += static_cast<u32>(ce.sim.positions().size());
        stats_.cable_contacts += st.contacts;
        stats_.cable_max_stretch = (std::max)(stats_.cable_max_stretch, st.max_stretch);
        stats_.cable_non_finite |= st.non_finite;
        stats_.cables_sleeping += st.sleeping ? 1u : 0u;
        stats_.cable_rms_speed = (std::max)(stats_.cable_rms_speed, st.rms_speed);
        ++stats_.cables;
    });
}

} // namespace yr::physics_interact
