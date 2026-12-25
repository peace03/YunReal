#pragma once

// Phase I-2: balancing data. JSON (combat tables) -> validated, index-resolved, fixed-tick tables.
// Loading allocates; nothing here is touched by CombatWorld::step except as read-only lookups.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace yr::combat {

inline constexpr u32 kMaxTags = 128;
inline constexpr u32 kMaxAttributes = 16;
inline constexpr u32 kMaxHurtboxes = 8;
inline constexpr u32 kMaxActorAbilities = 8;
inline constexpr u32 kMaxRefs = 4; ///< tags / effects / modifiers per definition

using TagId = u16;
inline constexpr TagId kNoTag = 0xFFFF;
inline constexpr u16 kNone = 0xFFFF;

/// Fixed-capacity list inside a compiled definition.
template <typename T, u32 N = kMaxRefs>
struct SmallList {
    std::array<T, N> items{};
    u32 count = 0;
    [[nodiscard]] const T* begin() const noexcept { return items.data(); }
    [[nodiscard]] const T* end() const noexcept { return items.data() + count; }
};

enum class EffectType : u8 { Instant, Duration, Periodic };
enum class ModOp : u8 { Add, Multiply, Override };

struct Modifier {
    u16 attribute = 0;
    ModOp op = ModOp::Add;
    f32 value = 0.0f;
};

struct EffectDef {
    std::string name;
    EffectType type = EffectType::Instant;
    u32 duration_ticks = 0; ///< 0 on Duration / Periodic = infinite
    u32 period_ticks = 0;
    bool stacks = false;    ///< false: re-application refreshes the duration
    SmallList<Modifier> modifiers; ///< Instant / Periodic: applied to base values; Duration: layered
    SmallList<TagId> grants;
    SmallList<TagId> blocked_by;
};

/// What a landed melee swing or projectile does.
struct HitDef {
    f32 damage = 0.0f;
    f32 knockback = 0.0f;    ///< m/s, horizontal
    f32 knockback_up = 0.0f; ///< m/s
    u32 hitstop_ticks = 0;
    SmallList<u16> effects;  ///< applied to the target (stun, i-frames, damage over time)
};

/// Weapon arc around the actor: a blade segment [near, far] from the pivot, yaw sweeping
/// from -> to (degrees, 0 = facing) over the active phase.
struct MeleeDef {
    Vec3 pivot{0.0f, 1.1f, 0.0f};
    f32 reach_near = 0.3f;
    f32 reach_far = 1.5f;
    f32 radius = 0.08f;
    f32 yaw_from_deg = -90.0f;
    f32 yaw_to_deg = 90.0f;
    u32 layer_mask = 0xFFFFFFFFu;
    HitDef hit;
};

struct ProjectileDef {
    std::string name;
    f32 radius = 0.1f;
    f32 speed = 20.0f;
    f32 gravity = 0.0f;
    u32 lifetime_ticks = 120;
    u32 pierce = 0; ///< extra targets after the first
    u32 layer_mask = 0xFFFFFFFFu;
    HitDef hit;
};

struct AbilityDef {
    std::string name;
    SmallList<TagId> tags;     ///< identity (Ability.Attack.Light)
    SmallList<TagId> required; ///< owner must have all
    SmallList<TagId> blocked;  ///< owner must have none; gaining one while active cancels it
    SmallList<TagId> cancels;  ///< may interrupt an active ability matching one of these
    SmallList<TagId> grants;   ///< held while active
    SmallList<u16> self_effects;
    u16 cost_attribute = kNone;
    f32 cost = 0.0f;
    u32 cooldown_ticks = 0;
    u32 startup_ticks = 0;
    u32 active_ticks = 1;
    u32 recovery_ticks = 0;
    u32 cancel_after_ticks = 0; ///< earliest tick at which another ability may interrupt this one
    f32 dash_speed = 0.0f;       ///< forward velocity set on activation (dodge, lunge)
    bool has_melee = false;
    MeleeDef melee;
    u16 projectile = kNone; ///< fired on the first active tick
};

struct HurtboxDef {
    std::string name;
    Vec3 a{0.0f};
    Vec3 b{0.0f};
    f32 radius = 0.2f;
    f32 multiplier = 1.0f;
    u32 layer = 1;
};

struct ActorDef {
    std::string name;
    u8 team = 0;
    f32 capsule_radius = 0.35f; ///< movement capsule, independent of the hurtboxes
    f32 capsule_height = 1.8f;
    std::array<f32, kMaxAttributes> base{};
    SmallList<HurtboxDef, kMaxHurtboxes> hurtboxes;
    SmallList<u16, kMaxActorAbilities> abilities;
};

/// Compiled tables. Attributes 0..2 are always Health, MaxHealth, Stamina; 3 AttackPower (default 1),
/// 4 Defense, 5 MoveSpeed. Tags "State.Dead", "State.Stunned" and "State.Invulnerable" are built in.
struct Tables {
    u32 tick_rate = 60;
    f32 gravity = 20.0f;
    f32 knockback_drag = 6.0f; ///< 1/s on the ground
    std::vector<std::string> tag_names;
    std::vector<TagId> tag_parent;
    std::vector<std::string> attributes;
    std::vector<EffectDef> effects;
    std::vector<ProjectileDef> projectiles;
    std::vector<AbilityDef> abilities;
    std::vector<ActorDef> actors;
    TagId tag_dead = kNoTag;
    TagId tag_stunned = kNoTag;
    TagId tag_invulnerable = kNoTag;

    [[nodiscard]] f32 dt() const noexcept { return 1.0f / static_cast<f32>(tick_rate); }
    [[nodiscard]] TagId tag(std::string_view name) const noexcept;
    [[nodiscard]] u16 attribute(std::string_view name) const noexcept;
    [[nodiscard]] u16 effect(std::string_view name) const noexcept;
    [[nodiscard]] u16 ability(std::string_view name) const noexcept;
    [[nodiscard]] u16 projectile(std::string_view name) const noexcept;
    [[nodiscard]] u16 actor(std::string_view name) const noexcept;
};

enum : u16 { kHealth = 0, kMaxHealth = 1, kStamina = 2, kAttackPower = 3, kDefense = 4, kMoveSpeed = 5 };

[[nodiscard]] Result<Tables> parse_tables(std::string_view json);
[[nodiscard]] Result<Tables> load_tables(const std::filesystem::path& path);

} // namespace yr::combat
