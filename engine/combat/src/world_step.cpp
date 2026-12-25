// Tick order and the movement layer (capsule vs walls, ground and other capsules).
#include "yunreal/combat/world.hpp"

#include <algorithm>
#include <cmath>

namespace yr::combat {

Capsule CombatWorld::movement_capsule(const Actor& a) const noexcept {
    const ActorDef& d = tables_->actors[a.def];
    const f32 top = (std::max)(d.capsule_radius, d.capsule_height - d.capsule_radius);
    return {a.position + Vec3(0.0f, d.capsule_radius, 0.0f), a.position + Vec3(0.0f, top, 0.0f), d.capsule_radius};
}

void CombatWorld::collide_walls(Actor& a) noexcept {
    const ActorDef& d = tables_->actors[a.def];
    for (u32 w = 0; w < wall_count_; ++w) {
        const Aabb& box = walls_[w];
        if (a.position.y >= box.max.y || a.position.y + d.capsule_height <= box.min.y) continue;
        const f32 cx = std::clamp(a.position.x, box.min.x, box.max.x);
        const f32 cz = std::clamp(a.position.z, box.min.z, box.max.z);
        f32 dx = a.position.x - cx;
        f32 dz = a.position.z - cz;
        const f32 dist = std::sqrt(dx * dx + dz * dz);
        if (dist >= d.capsule_radius) continue;
        if (dist > 1e-6f) {
            dx /= dist;
            dz /= dist;
            a.position.x = cx + dx * d.capsule_radius;
            a.position.z = cz + dz * d.capsule_radius;
        } else {
            // Center inside the box: leave through the face it came from.
            const bool along_x = std::abs(a.previous.x - (box.min.x + box.max.x) * 0.5f) / (box.max.x - box.min.x) >
                                 std::abs(a.previous.z - (box.min.z + box.max.z) * 0.5f) / (box.max.z - box.min.z);
            dx = dz = 0.0f;
            if (along_x) {
                dx = a.previous.x < (box.min.x + box.max.x) * 0.5f ? -1.0f : 1.0f;
                a.position.x = (dx < 0.0f ? box.min.x : box.max.x) + dx * d.capsule_radius;
            } else {
                dz = a.previous.z < (box.min.z + box.max.z) * 0.5f ? -1.0f : 1.0f;
                a.position.z = (dz < 0.0f ? box.min.z : box.max.z) + dz * d.capsule_radius;
            }
        }
        const f32 into = a.velocity.x * dx + a.velocity.z * dz;
        if (into < 0.0f) {
            a.velocity.x -= into * dx;
            a.velocity.z -= into * dz;
        }
    }
}

void CombatWorld::move_actor(Actor& a) noexcept {
    const f32 dt = tables_->dt();
    const bool can_walk = !tagged(a, tables_->tag_stunned) && !tagged(a, tables_->tag_dead);
    const Vec3 walk = can_walk ? a.move * current(a, kMoveSpeed) : Vec3(0.0f);
    if (a.position.y > 0.0f || a.velocity.y > 0.0f) a.velocity.y -= tables_->gravity * dt;
    const Vec3 displacement = (a.velocity + walk) * dt;
    // Substeps of at most half a radius: a fast knockback cannot pass through a wall.
    const f32 radius = tables_->actors[a.def].capsule_radius;
    const f32 flat = std::sqrt(displacement.x * displacement.x + displacement.z * displacement.z);
    const u32 steps = (std::max)(1u, static_cast<u32>(std::ceil(flat / (radius * 0.5f))));
    for (u32 s = 0; s < steps; ++s) {
        a.position.x += displacement.x / static_cast<f32>(steps);
        a.position.z += displacement.z / static_cast<f32>(steps);
        collide_walls(a);
    }
    a.position.y += displacement.y;
    if (a.position.y <= 0.0f) {
        a.position.y = 0.0f;
        a.velocity.y = 0.0f;
        const f32 keep = std::exp(-tables_->knockback_drag * dt);
        a.velocity.x *= keep;
        a.velocity.z *= keep;
    }
}

void CombatWorld::separate_actors() noexcept {
    for (u32 i = 0; i < kMaxActors; ++i) {
        for (u32 j = i + 1; j < kMaxActors; ++j) {
            Actor& a = actors_[i];
            Actor& b = actors_[j];
            if (!a.alive || !b.alive || tagged(a, tables_->tag_dead) || tagged(b, tables_->tag_dead)) continue;
            const Capsule ca = movement_capsule(a);
            const Capsule cb = movement_capsule(b);
            if (!overlaps(ca, cb)) continue;
            f32 dx = b.position.x - a.position.x;
            f32 dz = b.position.z - a.position.z;
            f32 dist = std::sqrt(dx * dx + dz * dz);
            const f32 overlap = ca.radius + cb.radius - dist;
            if (overlap <= 0.0f) continue;
            if (dist < 1e-6f) {
                dx = 1.0f;
                dz = 0.0f;
                dist = 1.0f;
            }
            dx /= dist;
            dz /= dist;
            // A frozen (hitstop) actor does not move; the other takes the whole push.
            const f32 share_a = a.hitstop > 0 ? 0.0f : (b.hitstop > 0 ? 1.0f : 0.5f);
            const f32 share_b = b.hitstop > 0 ? 0.0f : 1.0f - share_a;
            a.position.x -= dx * overlap * share_a;
            a.position.z -= dz * overlap * share_a;
            b.position.x += dx * overlap * share_b;
            b.position.z += dz * overlap * share_b;
            collide_walls(a);
            collide_walls(b);
        }
    }
}

void CombatWorld::step() noexcept {
    ++tick_;
    u64 frozen = 0;
    for (u32 i = 0; i < kMaxActors; ++i) {
        Actor& a = actors_[i];
        if (!a.alive) continue;
        a.previous = a.position;
        // Hitstop freezes the actor's whole clock: movement, abilities, effects and cooldowns.
        if (a.hitstop > 0) {
            --a.hitstop;
            frozen |= u64{1} << i;
            a.previous_yaw_deg = a.yaw_deg;
            continue;
        }
        tick_effects(a, i);
        tick_ability(a, i);
        move_actor(a);
    }
    separate_actors();
    for (u32 i = 0; i < kMaxActors; ++i) {
        Actor& a = actors_[i];
        if (!a.alive || (frozen >> i & 1u) != 0) continue;
        sweep_melee(a, i);
        a.previous_yaw_deg = a.yaw_deg;
    }
    tick_projectiles();
    const auto age = [](auto& pool) {
        pool.for_each([&pool](u32 i, Fx& fx) {
            if (++fx.age >= fx.ttl) pool.release(i);
        });
    };
    age(vfx_);
    age(decals_);
}

} // namespace yr::combat
