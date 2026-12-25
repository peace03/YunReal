#pragma once

// Phase I-2: deterministic fixed-tick combat simulation. Actors have a movement capsule (collides
// with walls and other actors) and, separately, hurtboxes (receive hits) and ability hitboxes
// (deal them). All state lives in fixed arrays inside CombatWorld: no heap allocation after
// construction. The object is large (~100 KB): create it on the heap.

#include "yunreal/combat/geometry.hpp"
#include "yunreal/combat/pool.hpp"
#include "yunreal/combat/tables.hpp"

#include <array>
#include <optional>

namespace yr::combat {

inline constexpr u32 kMaxActors = 64; ///< hit sets are 64-bit masks
inline constexpr u32 kMaxEffects = 16;
inline constexpr u32 kMaxWalls = 32;
inline constexpr u32 kMaxProjectiles = 256;
inline constexpr u32 kMaxVfx = 256;
inline constexpr u32 kMaxDecals = 128;
inline constexpr u32 kEventCapacity = 512;
static_assert(kMaxActors <= 64);

struct ActorTagT;
using ActorHandle = Handle<ActorTagT>;

struct EffectInstance {
    u16 def = kNone; ///< kNone = free slot
    u32 remaining = 0;
    u32 period_left = 0;
    u32 sequence = 0; ///< application order (the latest Override wins)
};

struct AbilityState {
    u32 cooldown = 0;
};

struct Actor {
    bool alive = false; ///< slot in use (a killed actor keeps it, with State.Dead)
    u32 generation = 0;
    u16 def = 0;
    u8 team = 0;
    Vec3 position{0.0f}; ///< feet
    Vec3 previous{0.0f};
    f32 yaw_deg = 0.0f;  ///< 0 = +Z, 90 = +X
    f32 previous_yaw_deg = 0.0f;
    Vec3 velocity{0.0f}; ///< knockback / ballistic
    Vec3 move{0.0f};     ///< wished horizontal direction (length <= 1)
    u32 hitstop = 0;
    std::array<f32, kMaxAttributes> base{};
    std::array<u16, kMaxTags> tag_count{};
    std::array<EffectInstance, kMaxEffects> effects{};
    std::array<AbilityState, kMaxActorAbilities> abilities{};
    u16 active_slot = kNone; ///< index into ActorDef::abilities
    u32 active_elapsed = 0;  ///< ticks since activation
    u64 hit_mask = 0;        ///< actors already hit by the active ability
    u64 evaded_mask = 0;
};

struct Projectile {
    u16 def = 0;
    u8 team = 0;
    u32 owner = 0;
    u32 life = 0;
    u32 pierce = 0;
    u64 hit_mask = 0;
    f32 attack_power = 1.0f;
    Vec3 position{0.0f};
    Vec3 velocity{0.0f};
};

enum class FxKind : u8 { HitSpark, Blood, Evade, WallImpact, Scorch, Slash };

struct Fx {
    FxKind kind = FxKind::HitSpark;
    Vec3 position{0.0f};
    Vec3 normal{0.0f, 1.0f, 0.0f};
    u32 age = 0;
    u32 ttl = 0;
};

struct VfxTag;
struct DecalTag;

enum class EventType : u8 { Activated, Cancelled, Finished, Hit, Evaded, Died, ProjectileSpawned, WallImpact };

struct Event {
    u64 tick = 0;
    EventType type = EventType::Hit;
    u32 source = 0;
    u32 target = 0;
    u16 ability = kNone;
    u16 hurtbox = kNone;
    f32 value = 0.0f; ///< damage
    Vec3 position{0.0f};
};

enum class ActivateResult : u8 { Activated, BadActor, NotOwned, Dead, Frozen, Cooldown, Cost, MissingTag, Blocked, Busy };

class CombatWorld {
public:
    /// The tables must outlive the world.
    explicit CombatWorld(const Tables& tables) noexcept : tables_(&tables) {}

    [[nodiscard]] ActorHandle add_actor(u16 actor_def, Vec3 position, f32 yaw_deg) noexcept;
    bool add_wall(const Aabb& box) noexcept;

    void set_move(ActorHandle actor, Vec3 direction) noexcept;
    void set_yaw(ActorHandle actor, f32 yaw_deg) noexcept;
    /// `ability` is a Tables::abilities index.
    ActivateResult activate(ActorHandle actor, u16 ability) noexcept;
    void cancel_ability(ActorHandle actor) noexcept;
    /// Instant effects change base values; others occupy a slot. false = blocked or no slot.
    bool apply_effect(ActorHandle actor, u16 effect) noexcept;
    void remove_effect(ActorHandle actor, u16 effect) noexcept;
    bool spawn_projectile(u16 def, Vec3 position, Vec3 direction, ActorHandle owner) noexcept;

    /// One fixed tick (Tables::dt()).
    void step() noexcept;

    /// Base value with the modifiers of active effects layered on top; base is never baked.
    [[nodiscard]] f32 attribute(ActorHandle actor, u16 attribute) const noexcept;
    [[nodiscard]] f32 base_attribute(ActorHandle actor, u16 attribute) const noexcept;
    /// Hierarchical: having State.Stunned.Frozen also answers State.Stunned and State.
    [[nodiscard]] bool has_tag(ActorHandle actor, TagId tag) const noexcept;
    [[nodiscard]] const Actor* actor(ActorHandle handle) const noexcept;
    [[nodiscard]] u32 cooldown_left(ActorHandle actor, u16 ability) const noexcept;

    /// World-space hurtboxes (current tick) and the weapon segment of an active melee swing.
    [[nodiscard]] Capsule hurtbox(const Actor& actor, u32 index) const noexcept;
    [[nodiscard]] std::optional<Capsule> weapon(ActorHandle actor) const noexcept;
    [[nodiscard]] Capsule movement_capsule(const Actor& actor) const noexcept;

    [[nodiscard]] const auto& projectiles() const noexcept { return projectiles_; }
    [[nodiscard]] const auto& vfx() const noexcept { return vfx_; }
    [[nodiscard]] const auto& decals() const noexcept { return decals_; }
    /// Events are numbered from 0; the last kEventCapacity are kept.
    [[nodiscard]] u64 event_count() const noexcept { return event_count_; }
    [[nodiscard]] const Event& event(u64 sequence) const noexcept { return events_[sequence % kEventCapacity]; }
    [[nodiscard]] u64 tick() const noexcept { return tick_; }
    [[nodiscard]] u64 dropped_effects() const noexcept { return dropped_effects_; }
    [[nodiscard]] u64 state_hash() const noexcept;
    [[nodiscard]] const Tables& tables() const noexcept { return *tables_; }

private:
    [[nodiscard]] Actor* get(ActorHandle handle) noexcept;
    [[nodiscard]] f32 current(const Actor& a, u16 attribute) const noexcept;
    void add_tag(Actor& a, TagId tag, i32 delta) noexcept;
    [[nodiscard]] bool tagged(const Actor& a, TagId tag) const noexcept;
    bool apply(Actor& a, u16 effect) noexcept;
    void apply_to_base(Actor& a, const Modifier& m) noexcept;
    void clamp_health(Actor& a) noexcept;
    void expire(Actor& a, EffectInstance& slot) noexcept;
    void end_ability(Actor& a, u32 index, EventType why) noexcept;
    void tick_effects(Actor& a, u32 index) noexcept;
    void tick_ability(Actor& a, u32 index) noexcept;
    void move_actor(Actor& a) noexcept;
    void separate_actors() noexcept;
    void collide_walls(Actor& a) noexcept;
    void sweep_melee(Actor& a, u32 index) noexcept;
    void tick_projectiles() noexcept;
    void deal_hit(u32 source, u32 target, const HitDef& hit, f32 attack_power, u16 ability, u16 hurtbox,
                  Vec3 point, Vec3 push_from, bool melee) noexcept;
    void kill_if_dead(u32 index) noexcept;
    void push_event(Event e) noexcept;
    void spawn_fx(FxKind kind, Vec3 position, Vec3 normal) noexcept;
    /// True when a wall lies between the two points.
    [[nodiscard]] bool walled(Vec3 from, Vec3 to) const noexcept;

    const Tables* tables_;
    std::array<Actor, kMaxActors> actors_{};
    std::array<Aabb, kMaxWalls> walls_{};
    u32 wall_count_ = 0;
    Pool<Projectile, kMaxProjectiles> projectiles_;
    Pool<Fx, kMaxVfx, VfxTag> vfx_;
    Pool<Fx, kMaxDecals, DecalTag> decals_;
    std::array<Event, kEventCapacity> events_{};
    u64 event_count_ = 0;
    u64 tick_ = 0;
    u32 effect_sequence_ = 0;
    u64 dropped_effects_ = 0;
};

} // namespace yr::combat
