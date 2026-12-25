#pragma once

// JSON shape of the combat tables (Glaze aggregates; seconds, not ticks; names, not indices).

#include "yunreal/core/types.hpp"

#include <array>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace yr::combat::json {

struct Modifier {
    std::string attribute;
    std::string op = "add";
    f32 value = 0.0f;
};

struct Effect {
    std::string name;
    std::string type = "instant";
    f32 duration_s = 0.0f;
    f32 period_s = 0.0f;
    bool stacks = false;
    std::vector<Modifier> modifiers;
    std::vector<std::string> grants;
    std::vector<std::string> blocked_by;
};

struct Hit {
    f32 damage = 0.0f;
    f32 knockback = 0.0f;
    f32 knockback_up = 0.0f;
    f32 hitstop_s = 0.0f;
    std::vector<std::string> effects;
};

struct Melee {
    std::array<f32, 3> pivot{0.0f, 1.1f, 0.0f};
    f32 reach_near = 0.3f;
    f32 reach_far = 1.5f;
    f32 radius = 0.08f;
    f32 yaw_from_deg = -90.0f;
    f32 yaw_to_deg = 90.0f;
    u32 layer_mask = 0xFFFFFFFFu;
    Hit hit;
};

struct Projectile {
    std::string name;
    f32 radius = 0.1f;
    f32 speed = 20.0f;
    f32 gravity = 0.0f;
    f32 lifetime_s = 2.0f;
    u32 pierce = 0;
    u32 layer_mask = 0xFFFFFFFFu;
    Hit hit;
};

struct Ability {
    std::string name;
    std::vector<std::string> tags, required, blocked, cancels, grants, self_effects;
    std::string cost_attribute;
    f32 cost = 0.0f;
    f32 cooldown_s = 0.0f;
    f32 startup_s = 0.0f;
    f32 active_s = 0.0f;
    f32 recovery_s = 0.0f;
    f32 cancel_after_s = -1.0f; ///< < 0: not before the ability ends
    f32 dash_speed = 0.0f;
    std::optional<Melee> melee;
    std::string projectile;
};

struct Hurtbox {
    std::string name;
    std::array<f32, 3> a{};
    std::array<f32, 3> b{};
    f32 radius = 0.2f;
    f32 multiplier = 1.0f;
    u32 layer = 1;
};

struct Actor {
    std::string name;
    u32 team = 0;
    f32 capsule_radius = 0.35f;
    f32 capsule_height = 1.8f;
    std::map<std::string, f32> attributes;
    std::vector<Hurtbox> hurtboxes;
    std::vector<std::string> abilities;
};

struct Root {
    u32 tick_rate = 60;
    f32 gravity = 20.0f;
    f32 knockback_drag = 6.0f;
    std::vector<std::string> tags;
    std::vector<std::string> attributes; ///< extra attributes beyond the built-in six
    std::vector<Effect> effects;
    std::vector<Projectile> projectiles;
    std::vector<Ability> abilities;
    std::vector<Actor> actors;
};

} // namespace yr::combat::json
