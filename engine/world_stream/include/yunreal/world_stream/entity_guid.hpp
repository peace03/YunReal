#pragma once
// Item 236: identity that survives level swaps. ECS entity ids die with their level, so data that
// outlives a level (persistent world, cross-level references) stores an EntityGuid and resolves it
// through LevelRegistry to a generational LevelEntityHandle; a handle of an unloaded level resolves
// to nothing instead of to whatever entity reuses the slot.

#include "yunreal/core/handle.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <compare>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace yr::world_stream {

/// 128-bit id. Derived from (level id, entity scene id), so it is identical in every run, build and
/// save file without anything stored in the scene. Renaming a level file or entity changes it.
struct EntityGuid {
    u64 hi = 0;
    u64 lo = 0;
    [[nodiscard]] constexpr bool is_valid() const noexcept { return (hi | lo) != 0; }
    [[nodiscard]] constexpr auto operator<=>(const EntityGuid&) const noexcept = default;
};

[[nodiscard]] EntityGuid make_entity_guid(std::string_view level_id, std::string_view entity_id) noexcept;
/// 32 lower-case hex digits.
[[nodiscard]] std::string to_string(const EntityGuid& guid);
[[nodiscard]] Result<EntityGuid> parse_entity_guid(std::string_view text);

struct EntityGuidHash {
    [[nodiscard]] usize operator()(const EntityGuid& g) const noexcept { return static_cast<usize>(g.hi ^ (g.lo * 3)); }
};

struct LevelEntityTag;
using LevelEntityHandle = Handle<LevelEntityTag>; ///< generation = the level's epoch

/// GUID table of the live level.
class LevelRegistry {
public:
    /// Replaces the table with a new level: `entities` = (scene id, ECS entity). Every handle given
    /// out before becomes stale. Fails (keeping the old table) on duplicate ids or a GUID collision.
    [[nodiscard]] Result<void> reset(std::string level_id, std::span<const std::pair<std::string, u64>> entities);
    void clear() noexcept;

    [[nodiscard]] const std::string& level_id() const noexcept { return level_id_; }
    [[nodiscard]] u32 epoch() const noexcept { return epoch_; }
    [[nodiscard]] usize size() const noexcept { return slots_.size(); }
    /// Invalid handle when the entity does not belong to the live level.
    [[nodiscard]] LevelEntityHandle find(const EntityGuid& guid) const noexcept;
    /// ECS entity id; nullopt for a stale or invalid handle.
    [[nodiscard]] std::optional<u64> resolve(LevelEntityHandle handle) const noexcept;
    [[nodiscard]] const std::string* entity_id(LevelEntityHandle handle) const noexcept;

private:
    struct Slot {
        std::string id;
        u64 entity = 0;
    };
    std::string level_id_;
    std::vector<Slot> slots_;
    std::unordered_map<EntityGuid, u32, EntityGuidHash> index_;
    u32 epoch_ = 0;
};

} // namespace yr::world_stream
