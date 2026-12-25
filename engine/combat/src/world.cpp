// Actors, tags, attributes and effects.
#include "yunreal/combat/world.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <glm/glm.hpp>

namespace yr::combat {

ActorHandle CombatWorld::add_actor(u16 actor_def, Vec3 position, f32 yaw_deg) noexcept {
    if (actor_def >= tables_->actors.size()) return {};
    for (u32 i = 0; i < kMaxActors; ++i) {
        Actor& a = actors_[i];
        if (a.alive) continue;
        const u32 generation = a.generation;
        a = Actor{};
        a.alive = true;
        a.generation = generation;
        a.def = actor_def;
        a.team = tables_->actors[actor_def].team;
        a.base = tables_->actors[actor_def].base;
        a.position = a.previous = position;
        a.yaw_deg = a.previous_yaw_deg = yaw_deg;
        return {i, generation};
    }
    return {};
}

bool CombatWorld::add_wall(const Aabb& box) noexcept {
    if (wall_count_ >= kMaxWalls) return false;
    walls_[wall_count_++] = box;
    return true;
}

Actor* CombatWorld::get(ActorHandle h) noexcept {
    return h.index < kMaxActors && actors_[h.index].alive && actors_[h.index].generation == h.generation
               ? &actors_[h.index]
               : nullptr;
}

const Actor* CombatWorld::actor(ActorHandle h) const noexcept {
    return const_cast<CombatWorld*>(this)->get(h);
}

void CombatWorld::set_move(ActorHandle h, Vec3 direction) noexcept {
    if (Actor* a = get(h)) {
        const Vec3 flat(direction.x, 0.0f, direction.z);
        const f32 len = glm::length(flat);
        a->move = len > 1.0f ? flat / len : flat;
    }
}

void CombatWorld::set_yaw(ActorHandle h, f32 yaw_deg) noexcept {
    if (Actor* a = get(h)) a->yaw_deg = yaw_deg;
}

void CombatWorld::add_tag(Actor& a, TagId tag, i32 delta) noexcept {
    for (TagId t = tag; t != kNoTag; t = tables_->tag_parent[t]) {
        a.tag_count[t] = static_cast<u16>(a.tag_count[t] + delta);
    }
}

bool CombatWorld::tagged(const Actor& a, TagId tag) const noexcept {
    return tag < kMaxTags && a.tag_count[tag] > 0;
}

bool CombatWorld::has_tag(ActorHandle h, TagId tag) const noexcept {
    const Actor* a = actor(h);
    return a != nullptr && tagged(*a, tag);
}

f32 CombatWorld::current(const Actor& a, u16 attribute) const noexcept {
    if (attribute >= kMaxAttributes) return 0.0f;
    f32 add = 0.0f;
    f32 mul = 1.0f;
    f32 over = 0.0f;
    u32 over_sequence = 0;
    for (const EffectInstance& slot : a.effects) {
        if (slot.def == kNone) continue;
        const EffectDef& def = tables_->effects[slot.def];
        if (def.type != EffectType::Duration) continue;
        for (const Modifier& m : def.modifiers) {
            if (m.attribute != attribute) continue;
            if (m.op == ModOp::Add) add += m.value;
            else if (m.op == ModOp::Multiply) mul *= m.value;
            else if (slot.sequence >= over_sequence) {
                over = m.value;
                over_sequence = slot.sequence;
            }
        }
    }
    return over_sequence > 0 ? over : (a.base[attribute] + add) * mul;
}

f32 CombatWorld::attribute(ActorHandle h, u16 attribute) const noexcept {
    const Actor* a = actor(h);
    return a != nullptr ? current(*a, attribute) : 0.0f;
}

f32 CombatWorld::base_attribute(ActorHandle h, u16 attribute) const noexcept {
    const Actor* a = actor(h);
    return a != nullptr && attribute < kMaxAttributes ? a->base[attribute] : 0.0f;
}

void CombatWorld::clamp_health(Actor& a) noexcept {
    a.base[kHealth] = std::clamp(a.base[kHealth], 0.0f, (std::max)(0.0f, current(a, kMaxHealth)));
}

void CombatWorld::apply_to_base(Actor& a, const Modifier& m) noexcept {
    f32& v = a.base[m.attribute];
    if (m.op == ModOp::Add) v += m.value;
    else if (m.op == ModOp::Multiply) v *= m.value;
    else v = m.value;
    clamp_health(a);
}

bool CombatWorld::apply(Actor& a, u16 effect) noexcept {
    if (effect >= tables_->effects.size() || tagged(a, tables_->tag_dead)) return false;
    const EffectDef& def = tables_->effects[effect];
    for (const TagId tag : def.blocked_by) {
        if (tagged(a, tag)) return false;
    }
    if (def.type == EffectType::Instant) {
        for (const Modifier& m : def.modifiers) apply_to_base(a, m);
        return true;
    }
    EffectInstance* slot = nullptr;
    for (EffectInstance& e : a.effects) {
        if (!def.stacks && e.def == effect) {
            e.remaining = def.duration_ticks;
            return true;
        }
        if (slot == nullptr && e.def == kNone) slot = &e;
    }
    if (slot == nullptr) {
        ++dropped_effects_;
        return false;
    }
    *slot = {.def = effect, .remaining = def.duration_ticks, .period_left = def.period_ticks,
             .sequence = ++effect_sequence_};
    for (const TagId tag : def.grants) add_tag(a, tag, 1);
    clamp_health(a);
    return true;
}

bool CombatWorld::apply_effect(ActorHandle h, u16 effect) noexcept {
    Actor* a = get(h);
    if (a == nullptr) return false;
    const bool ok = apply(*a, effect);
    kill_if_dead(h.index);
    return ok;
}

void CombatWorld::expire(Actor& a, EffectInstance& slot) noexcept {
    for (const TagId tag : tables_->effects[slot.def].grants) add_tag(a, tag, -1);
    slot = {};
    clamp_health(a);
}

void CombatWorld::remove_effect(ActorHandle h, u16 effect) noexcept {
    if (Actor* a = get(h)) {
        for (EffectInstance& e : a->effects) {
            if (e.def == effect && e.def != kNone) expire(*a, e);
        }
    }
}

void CombatWorld::tick_effects(Actor& a, u32 index) noexcept {
    for (EffectInstance& e : a.effects) {
        if (e.def == kNone) continue;
        const EffectDef& def = tables_->effects[e.def];
        if (def.type == EffectType::Periodic && --e.period_left == 0) {
            e.period_left = def.period_ticks;
            for (const Modifier& m : def.modifiers) apply_to_base(a, m);
        }
        if (def.duration_ticks > 0 && --e.remaining == 0) expire(a, e);
    }
    kill_if_dead(index);
}

void CombatWorld::kill_if_dead(u32 index) noexcept {
    Actor& a = actors_[index];
    if (tagged(a, tables_->tag_dead) || a.base[kHealth] > 0.0f || current(a, kMaxHealth) <= 0.0f) return;
    end_ability(a, index, EventType::Cancelled);
    for (EffectInstance& e : a.effects) {
        if (e.def != kNone) expire(a, e);
    }
    add_tag(a, tables_->tag_dead, 1);
    a.move = Vec3(0.0f);
    push_event({.type = EventType::Died, .source = index, .target = index, .position = a.position});
}

void CombatWorld::push_event(Event e) noexcept {
    e.tick = tick_;
    events_[event_count_ % kEventCapacity] = e;
    ++event_count_;
}

void CombatWorld::spawn_fx(FxKind kind, Vec3 position, Vec3 normal) noexcept {
    const f32 rate = static_cast<f32>(tables_->tick_rate);
    if (kind == FxKind::Blood || kind == FxKind::Scorch) {
        decals_.spawn({.kind = kind, .position = position, .normal = normal, .ttl = static_cast<u32>(rate * 10.0f)},
                      true);
    } else {
        vfx_.spawn({.kind = kind, .position = position, .normal = normal, .ttl = static_cast<u32>(rate * 0.3f)}, true);
    }
}

u64 CombatWorld::state_hash() const noexcept {
    u64 h = 1469598103934665603ull;
    const auto mix = [&h](u64 v) { h = (h ^ v) * 1099511628211ull; };
    const auto mixf = [&mix](f32 v) { mix(std::bit_cast<u32>(v)); };
    for (const Actor& a : actors_) {
        if (!a.alive) continue;
        mixf(a.position.x);
        mixf(a.position.y);
        mixf(a.position.z);
        mixf(a.base[kHealth]);
        mixf(a.base[kStamina]);
        mix(a.hitstop);
        mix(a.active_slot);
        mix(a.active_elapsed);
    }
    projectiles_.for_each([&](u32 i, const Projectile& p) {
        mix(i);
        mixf(p.position.x);
        mixf(p.position.z);
    });
    mix(event_count_);
    return h;
}

} // namespace yr::combat
