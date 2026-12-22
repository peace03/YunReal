#pragma once
// Item 236: data that outlives a level. Everything else (ECS entities, lightmaps, terrain, NavMesh,
// physics bodies, GPU caches) is level-scoped and is dropped by the swap. The persistent world never
// stores an ECS entity id or a level-scoped handle: references are EntityGuids.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/world_stream/entity_guid.hpp"

#include <map>
#include <string>
#include <string_view>

namespace yr::world_stream {

/// Where a persistent reference points (a quest target, the door a key opens).
struct EntityRef {
    std::string level;  ///< level id (LevelRegistry::level_id)
    std::string entity; ///< scene id, for humans and logs
    std::string guid;   ///< to_string(EntityGuid); the part that is resolved
};

/// Save-file shape (Glaze aggregate). std::map keeps the JSON order stable.
struct PersistentState {
    u32 version = 1;
    std::map<std::string, f64> progress;     ///< flags (0 / 1) and counters
    std::map<std::string, u32> inventory;    ///< item id -> count (> 0)
    std::map<std::string, f32> mixer;        ///< volume 0..1; "master" drives AudioEngine
    std::map<std::string, std::string> settings;
    std::map<std::string, EntityRef> refs;
};

class PersistentWorld {
public:
    [[nodiscard]] const PersistentState& state() const noexcept { return state_; }

    [[nodiscard]] Result<void> set_progress(std::string key, f64 value);
    [[nodiscard]] f64 progress(std::string_view key, f64 fallback = 0.0) const;
    /// Adds `delta` (may be negative); fails without changing anything when the count would leave 0..u32 max.
    [[nodiscard]] Result<u32> add_item(std::string item, i64 delta);
    [[nodiscard]] u32 item_count(std::string_view item) const;
    [[nodiscard]] Result<void> set_volume(std::string bus, f32 volume); ///< clamped to 0..1
    [[nodiscard]] Result<void> set_setting(std::string key, std::string value);
    /// Remembers an entity of `level` by GUID; it need not be loaded.
    [[nodiscard]] Result<EntityGuid> set_ref(std::string key, std::string level, std::string entity);
    [[nodiscard]] Result<EntityGuid> ref(std::string_view key) const;

    [[nodiscard]] Result<std::string> to_json() const;
    /// Replaces the state; a malformed or invalid document changes nothing.
    [[nodiscard]] Result<void> from_json(std::string_view json);
    void clear() { state_ = {}; ++revision_; }
    /// Bumps on every change (cheap dirty check for autosave / mixer sync).
    [[nodiscard]] u64 revision() const noexcept { return revision_; }

private:
    PersistentState state_;
    u64 revision_ = 0;
};

} // namespace yr::world_stream
