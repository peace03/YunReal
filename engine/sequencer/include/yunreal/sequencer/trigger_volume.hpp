#pragma once
// Item 239 (Phase G2-c): spatial trigger volumes (pure logic, no ECS / physics).
//
// Every update() builds the set of (volume, actor) overlaps of this step and compares it with the
// set of the previous step: new pair = Enter, kept pair = Stay, lost pair = Exit. Rules:
//  - Enter and Exit are always balanced: whatever removes the pair (walking out, filter change,
//    teleport, a destroyed / disabled volume or actor, clear()) sends exactly one Exit, with the reason.
//  - A teleport first closes every pair of the actor (Exit, reason Teleport), then the destination
//    is tested as a fresh position (Enter, also when it is the same volume). A teleport is an explicit
//    flag or a jump longer than TriggerActorDesc::teleport_distance_m in one update.
//  - one_shot: the first Enter spends the volume; that pair still gets its Stay / Exit.
//  - cooldown_s: after an Enter, other overlaps that begin before the time is over are ignored
//    (no Enter / Stay / Exit) until they end; the next edge counts.
// Events are ordered by volume id, then actor id (Exits of a volume before its Enters), so the
// result does not depend on the order of the input spans.
#include "yunreal/core/types.hpp"

#include <map>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace yr::sequencer {

enum class TriggerShape : u8 { Box, Sphere };
enum class TriggerEventKind : u8 { Enter, Stay, Exit };
enum class ExitReason : u8 { None, Left, Filter, Teleport, ActorDestroyed, VolumeDestroyed, VolumeDisabled, Cleared };

struct TriggerVolumeDesc {
    u64 id = 0;
    bool enabled = true;
    TriggerShape shape = TriggerShape::Box;
    Vec3 center{0.0f};
    Quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    Vec3 half_extents{1.0f};
    f32 radius = 1.0f;
    u32 mask = 0xFFFFFFFFu;                  ///< passes when mask & actor.layer != 0
    std::vector<std::string> require_tags;   ///< actor needs one of them (empty = any actor)
    std::vector<std::string> exclude_tags;   ///< actor must have none of them
    bool one_shot = false;
    f32 cooldown_s = 0.0f;
    bool spent = false;                      ///< saved state: a one-shot that already fired
};

/// Upright capsule from `feet` to feet + height.
struct TriggerActorDesc {
    u64 id = 0;
    Vec3 feet{0.0f};
    f32 radius = 0.3f;
    f32 height = 1.8f;
    u32 layer = 1u;
    std::vector<std::string> tags;
    bool teleported = false;                 ///< explicit teleport since the last update
    f32 teleport_distance_m = 2.0f;          ///< a longer jump in one update is a teleport (<= 0 = never)
};

struct TriggerEvent {
    TriggerEventKind kind = TriggerEventKind::Enter;
    ExitReason reason = ExitReason::None;    ///< Exit only
    u64 volume = 0;
    u64 actor = 0;
    f64 time_s = 0.0;                        ///< TriggerWorld clock
    f32 inside_s = 0.0f;                     ///< Stay / Exit: time since the Enter
};

struct TriggerStats {
    u32 volumes = 0;
    u32 actors = 0;
    u32 pairs_tested = 0;
    u32 pairs_inside = 0;
    u64 enters = 0;
    u64 exits = 0;
    u64 suppressed = 0;                      ///< overlaps ignored by one_shot / cooldown
};

[[nodiscard]] const char* trigger_event_name(TriggerEventKind k) noexcept;
[[nodiscard]] const char* exit_reason_name(ExitReason r) noexcept;

/// Exact capsule against oriented box / sphere. Non-finite input never overlaps.
[[nodiscard]] bool overlaps(const TriggerVolumeDesc& v, const TriggerActorDesc& a) noexcept;
[[nodiscard]] bool passes_filter(const TriggerVolumeDesc& v, const TriggerActorDesc& a) noexcept;

class TriggerWorld {
public:
    /// One simulation step. The returned span is valid until the next call.
    std::span<const TriggerEvent> update(std::span<const TriggerVolumeDesc> volumes,
                                         std::span<const TriggerActorDesc> actors, f32 dt);
    /// Closes every pair (Exit, reason Cleared) and forgets cooldowns and spent volumes.
    std::span<const TriggerEvent> clear();

    [[nodiscard]] bool inside(u64 volume, u64 actor) const noexcept;
    [[nodiscard]] bool spent(u64 volume) const noexcept;
    [[nodiscard]] const TriggerStats& stats() const noexcept { return stats_; }

private:
    struct Pair {
        f64 since_s = 0.0;
        bool active = false;                 ///< false = overlap ignored by one_shot / cooldown
    };
    struct VolumeState {
        f64 ready_s = 0.0;                   ///< clock time the cooldown is over
        bool spent = false;
    };
    using Key = std::pair<u64, u64>;         ///< volume, actor
    void close(const Key& key, const Pair& pair, ExitReason reason);

    std::map<Key, Pair> pairs_;              ///< overlaps of the previous update
    std::map<u64, VolumeState> volumes_;
    std::map<u64, Vec3> last_feet_;
    std::vector<TriggerEvent> events_;
    TriggerStats stats_{};
    f64 clock_ = 0.0;
};

} // namespace yr::sequencer
