// Resolves names to indices and seconds to ticks; rejects anything out of range so the fixed-size
// runtime arrays can never overflow.
#include "tables_compile.hpp"

#include <algorithm>
#include <cmath>

namespace yr::combat {

namespace {

struct Compiler {
    Tables t;
    std::string error;

    bool fail(const std::string& what) {
        if (error.empty()) error = what;
        return false;
    }

    f32 finite(f32 v, f32 lo, f32 hi, const std::string& what) {
        if (!std::isfinite(v) || v < lo || v > hi) fail(what + " is out of range");
        return v;
    }

    u32 ticks(f32 seconds, const std::string& what) {
        finite(seconds, 0.0f, 3600.0f, what);
        return error.empty() ? static_cast<u32>(std::lround(seconds * static_cast<f32>(t.tick_rate))) : 0u;
    }

    /// Registers "A.B.C" and every parent.
    TagId intern(const std::string& name) {
        if (const TagId found = t.tag(name); found != kNoTag) return found;
        if (name.empty() || name.front() == '.' || name.back() == '.' || name.find("..") != std::string::npos) {
            fail("bad tag name '" + name + "'");
            return kNoTag;
        }
        TagId parent = kNoTag;
        if (const auto dot = name.rfind('.'); dot != std::string::npos) parent = intern(name.substr(0, dot));
        if (t.tag_names.size() >= kMaxTags) {
            fail("too many tags");
            return kNoTag;
        }
        t.tag_names.push_back(name);
        t.tag_parent.push_back(parent);
        return static_cast<TagId>(t.tag_names.size() - 1);
    }

    /// Tags used by definitions must be declared (typos fail instead of creating a new tag).
    TagId declared(const std::string& name) {
        const TagId id = t.tag(name);
        if (id == kNoTag) fail("unknown tag '" + name + "'");
        return id;
    }

    u16 attribute(const std::string& name) {
        const u16 id = t.attribute(name);
        if (id == kNone) fail("unknown attribute '" + name + "'");
        return id;
    }

    u16 effect(const std::string& name) {
        const u16 id = t.effect(name);
        if (id == kNone) fail("unknown effect '" + name + "'");
        return id;
    }

    template <typename T, u32 N, typename Src, typename Fn>
    void fill(SmallList<T, N>& out, const Src& in, const std::string& what, Fn&& convert) {
        if (in.size() > N) {
            fail(what + ": more than " + std::to_string(N) + " entries");
            return;
        }
        for (const auto& item : in) out.items[out.count++] = convert(item);
    }

    void tags(SmallList<TagId>& out, const std::vector<std::string>& in, const std::string& what) {
        fill(out, in, what, [this](const std::string& s) { return declared(s); });
    }

    HitDef hit(const json::Hit& in, const std::string& what) {
        HitDef out{.damage = finite(in.damage, 0.0f, 1e6f, what + ".damage"),
                   .knockback = finite(in.knockback, 0.0f, 200.0f, what + ".knockback"),
                   .knockback_up = finite(in.knockback_up, 0.0f, 100.0f, what + ".knockback_up"),
                   .hitstop_ticks = ticks(in.hitstop_s, what + ".hitstop_s")};
        fill(out.effects, in.effects, what + ".effects", [this](const std::string& s) { return effect(s); });
        return out;
    }

    void effects(const std::vector<json::Effect>& in) {
        for (const json::Effect& e : in) {
            const std::string what = "effect '" + e.name + "'";
            if (e.name.empty() || t.effect(e.name) != kNone) fail(what + ": empty or duplicate name");
            EffectDef out{.name = e.name, .stacks = e.stacks};
            if (e.type == "instant") out.type = EffectType::Instant;
            else if (e.type == "duration") out.type = EffectType::Duration;
            else if (e.type == "periodic") out.type = EffectType::Periodic;
            else fail(what + ": type must be instant, duration or periodic");
            out.duration_ticks = ticks(e.duration_s, what + ".duration_s");
            out.period_ticks = ticks(e.period_s, what + ".period_s");
            if (out.type == EffectType::Periodic && out.period_ticks == 0) fail(what + ": period_s must be at least one tick");
            fill(out.modifiers, e.modifiers, what + ".modifiers", [&](const json::Modifier& m) {
                ModOp op = ModOp::Add;
                if (m.op == "multiply") op = ModOp::Multiply;
                else if (m.op == "override") op = ModOp::Override;
                else if (m.op != "add") fail(what + ": op must be add, multiply or override");
                return Modifier{attribute(m.attribute), op, finite(m.value, -1e6f, 1e6f, what + ".value")};
            });
            tags(out.grants, e.grants, what + ".grants");
            tags(out.blocked_by, e.blocked_by, what + ".blocked_by");
            t.effects.push_back(std::move(out));
        }
    }

    void projectiles(const std::vector<json::Projectile>& in) {
        for (const json::Projectile& p : in) {
            const std::string what = "projectile '" + p.name + "'";
            if (p.name.empty() || t.projectile(p.name) != kNone) fail(what + ": empty or duplicate name");
            t.projectiles.push_back({.name = p.name,
                                     .radius = finite(p.radius, 0.001f, 10.0f, what + ".radius"),
                                     .speed = finite(p.speed, 0.1f, 2000.0f, what + ".speed"),
                                     .gravity = finite(p.gravity, 0.0f, 200.0f, what + ".gravity"),
                                     .lifetime_ticks = (std::max)(1u, ticks(p.lifetime_s, what + ".lifetime_s")),
                                     .pierce = p.pierce,
                                     .layer_mask = p.layer_mask,
                                     .hit = hit(p.hit, what + ".hit")});
        }
    }

    void abilities(const std::vector<json::Ability>& in) {
        for (const json::Ability& a : in) {
            const std::string what = "ability '" + a.name + "'";
            if (a.name.empty() || t.ability(a.name) != kNone) fail(what + ": empty or duplicate name");
            AbilityDef out{.name = a.name};
            tags(out.tags, a.tags, what + ".tags");
            tags(out.required, a.required, what + ".required");
            tags(out.blocked, a.blocked, what + ".blocked");
            tags(out.cancels, a.cancels, what + ".cancels");
            tags(out.grants, a.grants, what + ".grants");
            fill(out.self_effects, a.self_effects, what + ".self_effects",
                 [this](const std::string& s) { return effect(s); });
            if (!a.cost_attribute.empty()) out.cost_attribute = attribute(a.cost_attribute);
            out.cost = finite(a.cost, 0.0f, 1e6f, what + ".cost");
            out.cooldown_ticks = ticks(a.cooldown_s, what + ".cooldown_s");
            out.startup_ticks = ticks(a.startup_s, what + ".startup_s");
            out.active_ticks = (std::max)(1u, ticks(a.active_s, what + ".active_s"));
            out.recovery_ticks = ticks(a.recovery_s, what + ".recovery_s");
            out.cancel_after_ticks = a.cancel_after_s < 0.0f
                                         ? out.startup_ticks + out.active_ticks + out.recovery_ticks
                                         : ticks(a.cancel_after_s, what + ".cancel_after_s");
            out.dash_speed = finite(a.dash_speed, 0.0f, 100.0f, what + ".dash_speed");
            if (a.melee) {
                const json::Melee& m = *a.melee;
                out.has_melee = true;
                out.melee = {.pivot = Vec3(m.pivot[0], m.pivot[1], m.pivot[2]),
                             .reach_near = finite(m.reach_near, 0.0f, 50.0f, what + ".reach_near"),
                             .reach_far = finite(m.reach_far, 0.0f, 50.0f, what + ".reach_far"),
                             .radius = finite(m.radius, 0.001f, 10.0f, what + ".melee.radius"),
                             .yaw_from_deg = finite(m.yaw_from_deg, -1440.0f, 1440.0f, what + ".yaw_from_deg"),
                             .yaw_to_deg = finite(m.yaw_to_deg, -1440.0f, 1440.0f, what + ".yaw_to_deg"),
                             .layer_mask = m.layer_mask,
                             .hit = hit(m.hit, what + ".melee.hit")};
            }
            if (!a.projectile.empty()) {
                out.projectile = t.projectile(a.projectile);
                if (out.projectile == kNone) fail(what + ": unknown projectile '" + a.projectile + "'");
            }
            t.abilities.push_back(std::move(out));
        }
    }

    void actors(const std::vector<json::Actor>& in) {
        for (const json::Actor& a : in) {
            const std::string what = "actor '" + a.name + "'";
            if (a.name.empty() || t.actor(a.name) != kNone) fail(what + ": empty or duplicate name");
            ActorDef out{.name = a.name,
                         .team = static_cast<u8>((std::min)(a.team, 255u)),
                         .capsule_radius = finite(a.capsule_radius, 0.05f, 10.0f, what + ".capsule_radius"),
                         .capsule_height = finite(a.capsule_height, 0.1f, 20.0f, what + ".capsule_height")};
            out.base[kAttackPower] = 1.0f;
            for (const auto& [name, value] : a.attributes) {
                if (const u16 id = attribute(name); id != kNone) {
                    out.base[id] = finite(value, -1e6f, 1e6f, what + "." + name);
                }
            }
            if (!a.attributes.contains("MaxHealth")) out.base[kMaxHealth] = out.base[kHealth];
            fill(out.hurtboxes, a.hurtboxes, what + ".hurtboxes", [&](const json::Hurtbox& h) {
                return HurtboxDef{.name = h.name,
                                  .a = Vec3(h.a[0], h.a[1], h.a[2]),
                                  .b = Vec3(h.b[0], h.b[1], h.b[2]),
                                  .radius = finite(h.radius, 0.01f, 10.0f, what + ".hurtbox.radius"),
                                  .multiplier = finite(h.multiplier, 0.0f, 100.0f, what + ".hurtbox.multiplier"),
                                  .layer = h.layer};
            });
            fill(out.abilities, a.abilities, what + ".abilities", [&](const std::string& s) {
                const u16 id = t.ability(s);
                if (id == kNone) fail(what + ": unknown ability '" + s + "'");
                return id;
            });
            t.actors.push_back(std::move(out));
        }
    }
};

} // namespace

Result<Tables> compile_tables(const json::Root& root) {
    Compiler c;
    if (root.tick_rate < 1 || root.tick_rate > 1000) {
        return make_error(ErrorCode::InvalidArgument, "Combat tables: tick_rate must be 1..1000.");
    }
    c.t.tick_rate = root.tick_rate;
    c.t.gravity = c.finite(root.gravity, 0.0f, 200.0f, "gravity");
    c.t.knockback_drag = c.finite(root.knockback_drag, 0.0f, 100.0f, "knockback_drag");
    c.t.tag_dead = c.intern("State.Dead");
    c.t.tag_stunned = c.intern("State.Stunned");
    c.t.tag_invulnerable = c.intern("State.Invulnerable");
    for (const std::string& tag : root.tags) c.intern(tag);
    c.t.attributes = {"Health", "MaxHealth", "Stamina", "AttackPower", "Defense", "MoveSpeed"};
    for (const std::string& name : root.attributes) {
        if (c.t.attribute(name) != kNone || c.t.attributes.size() >= kMaxAttributes) {
            c.fail("attribute '" + name + "' is a duplicate or exceeds the limit");
        } else {
            c.t.attributes.push_back(name);
        }
    }
    c.effects(root.effects);
    c.projectiles(root.projectiles);
    c.abilities(root.abilities);
    c.actors(root.actors);
    if (!c.error.empty()) return make_error(ErrorCode::SchemaValidationError, "Combat tables: " + c.error);
    return std::move(c.t);
}

} // namespace yr::combat
