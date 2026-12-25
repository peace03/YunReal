// Hitbox / hurtbox layer: swept melee arcs, swept projectiles and the damage pipeline
// (i-frames -> damage -> effects -> knockback -> hitstop -> VFX).
#include "yunreal/combat/world.hpp"

#include "world_math.hpp"

#include <algorithm>
#include <cmath>

namespace yr::combat {

namespace {

/// Largest arc angle swept as one linear segment (sagitta of a 2 m blade tip: 5 mm).
constexpr f32 kMaxArcStepDeg = 8.0f;

Capsule blade(const MeleeDef& m, Vec3 origin, f32 actor_yaw, f32 swing_yaw) noexcept {
    const Vec3 pivot = detail::to_world(m.pivot, origin, actor_yaw);
    const Vec3 dir = detail::facing(actor_yaw + swing_yaw);
    return {pivot + dir * m.reach_near, pivot + dir * m.reach_far, m.radius};
}

} // namespace

Capsule CombatWorld::hurtbox(const Actor& a, u32 index) const noexcept {
    const HurtboxDef& h = tables_->actors[a.def].hurtboxes.items[index];
    return {detail::to_world(h.a, a.position, a.yaw_deg), detail::to_world(h.b, a.position, a.yaw_deg), h.radius};
}

bool CombatWorld::walled(Vec3 from, Vec3 to) const noexcept {
    for (u32 w = 0; w < wall_count_; ++w) {
        if (sweep_sphere_aabb(from, to, 0.0f, walls_[w])) return true;
    }
    return false;
}

std::optional<Capsule> CombatWorld::weapon(ActorHandle h) const noexcept {
    const Actor* a = actor(h);
    if (a == nullptr || a->active_slot == kNone) return std::nullopt;
    const AbilityDef& def = tables_->abilities[tables_->actors[a->def].abilities.items[a->active_slot]];
    if (!def.has_melee || a->active_elapsed <= def.startup_ticks ||
        a->active_elapsed > def.startup_ticks + def.active_ticks) {
        return std::nullopt;
    }
    const f32 u = static_cast<f32>(a->active_elapsed - def.startup_ticks) / static_cast<f32>(def.active_ticks);
    return blade(def.melee, a->position, a->yaw_deg, std::lerp(def.melee.yaw_from_deg, def.melee.yaw_to_deg, u));
}

void CombatWorld::sweep_melee(Actor& a, u32 index) noexcept {
    if (a.active_slot == kNone) return;
    const u16 id = tables_->actors[a.def].abilities.items[a.active_slot];
    const AbilityDef& def = tables_->abilities[id];
    if (!def.has_melee || a.active_elapsed <= def.startup_ticks ||
        a.active_elapsed > def.startup_ticks + def.active_ticks) {
        return;
    }
    const MeleeDef& m = def.melee;
    const f32 active = static_cast<f32>(def.active_ticks);
    const f32 u0 = static_cast<f32>(a.active_elapsed - def.startup_ticks - 1) / active;
    const f32 u1 = static_cast<f32>(a.active_elapsed - def.startup_ticks) / active;
    const f32 swing0 = std::lerp(m.yaw_from_deg, m.yaw_to_deg, u0);
    const f32 swing1 = std::lerp(m.yaw_from_deg, m.yaw_to_deg, u1);
    // Shortest turn of the actor during this tick.
    const f32 turn = std::remainder(a.yaw_deg - a.previous_yaw_deg, 360.0f);
    const u32 steps = (std::max)(1u, static_cast<u32>(std::ceil(std::abs(swing1 - swing0 + turn) / kMaxArcStepDeg)));

    for (u32 t = 0; t < kMaxActors; ++t) {
        const Actor& target = actors_[t];
        if (t == index || !target.alive || target.team == a.team || (a.hit_mask >> t & 1u) != 0 ||
            tagged(target, tables_->tag_dead)) {
            continue;
        }
        const ActorDef& target_def = tables_->actors[target.def];
        f32 best_t = 2.0f;
        u16 best_box = kNone;
        Vec3 best_point{0.0f};
        for (u32 s = 0; s < steps && best_box == kNone; ++s) {
            const f32 f0 = static_cast<f32>(s) / static_cast<f32>(steps);
            const f32 f1 = static_cast<f32>(s + 1) / static_cast<f32>(steps);
            const Capsule w0 = blade(m, glm::mix(a.previous, a.position, f0), a.previous_yaw_deg + turn * f0,
                                     std::lerp(swing0, swing1, f0));
            const Capsule w1 = blade(m, glm::mix(a.previous, a.position, f1), a.previous_yaw_deg + turn * f1,
                                     std::lerp(swing0, swing1, f1));
            for (u32 b = 0; b < target_def.hurtboxes.count; ++b) {
                if ((target_def.hurtboxes.items[b].layer & m.layer_mask) == 0) continue;
                const Capsule end = hurtbox(target, b);
                const Vec3 moved = target.position - target.previous;
                const Capsule h0{end.a - moved * (1.0f - f0), end.b - moved * (1.0f - f0), end.radius};
                const Capsule h1{end.a - moved * (1.0f - f1), end.b - moved * (1.0f - f1), end.radius};
                const auto hit = sweep_capsules(w0, w1, h0, h1);
                // Earliest contact; on a tie the more valuable box (head over torso).
                if (hit && (hit->t < best_t || (hit->t == best_t && target_def.hurtboxes.items[b].multiplier >
                                                                        target_def.hurtboxes.items[best_box].multiplier))) {
                    best_t = hit->t;
                    best_box = static_cast<u16>(b);
                    best_point = hit->point;
                }
            }
        }
        // A swing does not reach through a wall: the line from the pivot to the contact must be clear.
        if (best_box == kNone || walled(detail::to_world(m.pivot, a.position, a.yaw_deg), best_point)) continue;
        if (tagged(target, tables_->tag_invulnerable)) {
            // Not added to hit_mask: a swing that is still out when the i-frames end can connect.
            if ((a.evaded_mask >> t & 1u) == 0) {
                a.evaded_mask |= u64{1} << t;
                push_event({.type = EventType::Evaded, .source = index, .target = t, .ability = id,
                            .position = best_point});
                spawn_fx(FxKind::Evade, best_point, {0.0f, 1.0f, 0.0f});
            }
            continue;
        }
        a.hit_mask |= u64{1} << t;
        deal_hit(index, t, m.hit, current(a, kAttackPower), id, best_box, best_point, a.position, true);
    }
}

bool CombatWorld::spawn_projectile(u16 def, Vec3 position, Vec3 direction, ActorHandle owner) noexcept {
    const Actor* a = actor(owner);
    if (def >= tables_->projectiles.size() || a == nullptr || glm::length(direction) < 1e-6f) return false;
    const ProjectileDef& p = tables_->projectiles[def];
    const auto handle = projectiles_.spawn({.def = def,
                                            .team = a->team,
                                            .owner = owner.index,
                                            .life = p.lifetime_ticks,
                                            .pierce = p.pierce,
                                            .attack_power = current(*a, kAttackPower),
                                            .position = position,
                                            .velocity = glm::normalize(direction) * p.speed});
    if (handle) {
        push_event({.type = EventType::ProjectileSpawned, .source = owner.index, .target = owner.index,
                    .position = position});
    }
    return handle.is_valid();
}

void CombatWorld::tick_projectiles() noexcept {
    const f32 dt = tables_->dt();
    projectiles_.for_each([&](u32 slot, Projectile& p) {
        const ProjectileDef& def = tables_->projectiles[p.def];
        const Vec3 from = p.position;
        p.velocity.y -= def.gravity * dt;
        const Vec3 to = from + p.velocity * dt;
        // Walls first: nothing behind the first wall contact can be hit.
        f32 wall_t = 2.0f;
        Vec3 wall_point{0.0f};
        for (u32 w = 0; w < wall_count_; ++w) {
            if (const auto hit = sweep_sphere_aabb(from, to, def.radius, walls_[w]); hit && hit->t < wall_t) {
                wall_t = hit->t;
                wall_point = hit->point;
            }
        }
        if (from.y > def.radius && to.y <= def.radius) {
            const f32 ground_t = (from.y - def.radius) / (from.y - to.y);
            if (ground_t < wall_t) {
                wall_t = ground_t;
                wall_point = glm::mix(from, to, ground_t) - Vec3(0.0f, def.radius, 0.0f);
            }
        }
        // Targets in order of contact (piercing shots can take several in one tick).
        for (;;) {
            f32 best_t = (std::min)(wall_t, 1.0f);
            u32 target = kMaxActors;
            u16 box = kNone;
            Vec3 point{0.0f};
            for (u32 t = 0; t < kMaxActors; ++t) {
                const Actor& a = actors_[t];
                if (!a.alive || a.team == p.team || (p.hit_mask >> t & 1u) != 0 || tagged(a, tables_->tag_dead)) {
                    continue;
                }
                const ActorDef& ad = tables_->actors[a.def];
                for (u32 b = 0; b < ad.hurtboxes.count; ++b) {
                    if ((ad.hurtboxes.items[b].layer & def.layer_mask) == 0) continue;
                    const Capsule end = hurtbox(a, b);
                    const Vec3 moved = a.position - a.previous;
                    const auto hit = sweep_capsules({from, from, def.radius}, {to, to, def.radius},
                                                    {end.a - moved, end.b - moved, end.radius}, end);
                    if (hit && hit->t <= best_t) {
                        best_t = hit->t;
                        target = t;
                        box = static_cast<u16>(b);
                        point = hit->point;
                    }
                }
            }
            if (target == kMaxActors) break;
            p.hit_mask |= u64{1} << target;
            if (tagged(actors_[target], tables_->tag_invulnerable)) {
                // Passes through a target in i-frames (and never re-tests it).
                push_event({.type = EventType::Evaded, .source = p.owner, .target = target, .position = point});
                spawn_fx(FxKind::Evade, point, {0.0f, 1.0f, 0.0f});
                continue;
            }
            deal_hit(p.owner, target, def.hit, p.attack_power, kNone, box, point, point - p.velocity * dt, false);
            if (p.pierce == 0) {
                projectiles_.release(slot);
                return;
            }
            --p.pierce;
        }
        if (wall_t <= 1.0f) {
            const Vec3 normal = -glm::normalize(p.velocity);
            push_event({.type = EventType::WallImpact, .source = p.owner, .position = wall_point});
            spawn_fx(FxKind::WallImpact, wall_point, normal);
            spawn_fx(FxKind::Scorch, wall_point, normal);
            projectiles_.release(slot);
            return;
        }
        p.position = to;
        if (--p.life == 0) projectiles_.release(slot);
    });
}

void CombatWorld::deal_hit(u32 source, u32 target, const HitDef& hit, f32 attack_power, u16 ability, u16 hurtbox_index,
                           Vec3 point, Vec3 push_from, bool melee) noexcept {
    Actor& t = actors_[target];
    const f32 multiplier = tables_->actors[t.def].hurtboxes.items[hurtbox_index].multiplier;
    const f32 defense = (std::max)(0.0f, current(t, kDefense));
    const f32 damage = hit.damage * (std::max)(0.0f, attack_power) * multiplier * 100.0f / (100.0f + defense);
    t.base[kHealth] = (std::max)(0.0f, t.base[kHealth] - damage);

    Vec3 away = t.position - push_from;
    away.y = 0.0f;
    const f32 len = glm::length(away);
    away = len > 1e-5f ? away / len : detail::facing(actors_[source].yaw_deg);
    t.velocity = away * hit.knockback + Vec3(0.0f, hit.knockback_up, 0.0f);

    t.hitstop = (std::max)(t.hitstop, hit.hitstop_ticks);
    if (melee) actors_[source].hitstop = (std::max)(actors_[source].hitstop, hit.hitstop_ticks);

    push_event({.type = EventType::Hit, .source = source, .target = target, .ability = ability,
                .hurtbox = hurtbox_index, .value = damage, .position = point});
    spawn_fx(FxKind::HitSpark, point, -away);
    spawn_fx(FxKind::Blood, {t.position.x + away.x * 0.4f, 0.0f, t.position.z + away.z * 0.4f}, {0.0f, 1.0f, 0.0f});
    for (const u16 effect : hit.effects) apply(t, effect);
    // A stun (or any other blocking tag) interrupts on the next tick via AbilityDef::blocked.
    kill_if_dead(target);
}

} // namespace yr::combat
