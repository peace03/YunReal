// Ability activation, cancel, cooldown / cost and the startup-active-recovery timeline.
#include "yunreal/combat/world.hpp"

#include "world_math.hpp"

namespace yr::combat {

u32 CombatWorld::cooldown_left(ActorHandle h, u16 ability) const noexcept {
    const Actor* a = actor(h);
    if (a == nullptr) return 0;
    const auto& owned = tables_->actors[a->def].abilities;
    for (u32 i = 0; i < owned.count; ++i) {
        if (owned.items[i] == ability) return a->abilities[i].cooldown;
    }
    return 0;
}

ActivateResult CombatWorld::activate(ActorHandle h, u16 ability) noexcept {
    Actor* a = get(h);
    if (a == nullptr) return ActivateResult::BadActor;
    const auto& owned = tables_->actors[a->def].abilities;
    u16 slot = kNone;
    for (u32 i = 0; i < owned.count; ++i) {
        if (owned.items[i] == ability) slot = static_cast<u16>(i);
    }
    if (slot == kNone) return ActivateResult::NotOwned;
    const AbilityDef& def = tables_->abilities[ability];
    if (tagged(*a, tables_->tag_dead)) return ActivateResult::Dead;
    if (a->hitstop > 0) return ActivateResult::Frozen;
    if (a->abilities[slot].cooldown > 0) return ActivateResult::Cooldown;
    if (def.cost_attribute != kNone && current(*a, def.cost_attribute) < def.cost) return ActivateResult::Cost;
    for (const TagId tag : def.required) {
        if (!tagged(*a, tag)) return ActivateResult::MissingTag;
    }
    for (const TagId tag : def.blocked) {
        if (tagged(*a, tag)) return ActivateResult::Blocked;
    }
    if (a->active_slot != kNone) {
        const AbilityDef& running = tables_->abilities[owned.items[a->active_slot]];
        bool matches = false;
        for (const TagId wanted : def.cancels) {
            for (TagId tag : running.tags) {
                for (; tag != kNoTag; tag = tables_->tag_parent[tag]) {
                    matches = matches || tag == wanted;
                }
            }
        }
        if (!matches || a->active_elapsed < running.cancel_after_ticks) return ActivateResult::Busy;
        end_ability(*a, h.index, EventType::Cancelled);
    }
    if (def.cost_attribute != kNone) a->base[def.cost_attribute] -= def.cost;
    a->abilities[slot].cooldown = def.cooldown_ticks;
    a->active_slot = slot;
    a->active_elapsed = 0;
    a->hit_mask = a->evaded_mask = 0;
    for (const TagId tag : def.grants) add_tag(*a, tag, 1);
    for (const u16 effect : def.self_effects) apply(*a, effect);
    if (def.dash_speed > 0.0f) a->velocity = detail::facing(a->yaw_deg) * def.dash_speed;
    push_event({.type = EventType::Activated, .source = h.index, .target = h.index, .ability = ability,
                .position = a->position});
    return ActivateResult::Activated;
}

void CombatWorld::end_ability(Actor& a, u32 index, EventType why) noexcept {
    if (a.active_slot == kNone) return;
    const u16 id = tables_->actors[a.def].abilities.items[a.active_slot];
    for (const TagId tag : tables_->abilities[id].grants) add_tag(a, tag, -1);
    a.active_slot = kNone;
    a.active_elapsed = 0;
    push_event({.type = why, .source = index, .target = index, .ability = id, .position = a.position});
}

void CombatWorld::cancel_ability(ActorHandle h) noexcept {
    if (Actor* a = get(h)) end_ability(*a, h.index, EventType::Cancelled);
}

void CombatWorld::tick_ability(Actor& a, u32 index) noexcept {
    for (AbilityState& s : a.abilities) {
        if (s.cooldown > 0) --s.cooldown;
    }
    if (a.active_slot == kNone) return;
    const u16 id = tables_->actors[a.def].abilities.items[a.active_slot];
    const AbilityDef& def = tables_->abilities[id];
    for (const TagId tag : def.blocked) {
        // A tag the ability itself grants does not cancel it.
        bool own = false;
        for (const TagId granted : def.grants) own = own || granted == tag;
        if (!own && tagged(a, tag)) {
            end_ability(a, index, EventType::Cancelled);
            return;
        }
    }
    ++a.active_elapsed;
    if (def.projectile != kNone && a.active_elapsed == def.startup_ticks + 1) {
        const Vec3 forward = detail::facing(a.yaw_deg);
        const ActorDef& owner = tables_->actors[a.def];
        const Vec3 chest = a.position + Vec3(0.0f, owner.capsule_height * 0.65f, 0.0f);
        Vec3 muzzle = chest + forward * (owner.capsule_radius + tables_->projectiles[def.projectile].radius + 0.05f);
        // Pressed against a thin wall the muzzle would be on the far side: start at the chest instead.
        if (walled(chest, muzzle)) muzzle = chest;
        spawn_projectile(def.projectile, muzzle, forward, {index, a.generation});
    }
    if (a.active_elapsed > def.startup_ticks + def.active_ticks + def.recovery_ticks) {
        end_ability(a, index, EventType::Finished);
    }
}

} // namespace yr::combat
