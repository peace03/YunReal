#pragma once

// Item 235 (Phase G1-b): Delta save slot manager built directly on existing
// yr::ecs::make_scene_delta / apply_scene_delta and yr::platform::UserStore (CRC-32 + atomic write).

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/ecs/scene_delta.hpp"
#include "yunreal/platform/user_store.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace yr::flow {

inline constexpr u32 kDeltaSaveDataVersion = 1u;
inline constexpr u32 kDefaultSaveSlotCount = 3u;

struct SaveSlotInfo {
    std::string slot_id; ///< e.g. "slot_1"
    bool occupied = false;
    std::string scene_label;
    std::string timestamp_utc;
    f64 play_time_s = 0.0;
    u32 changed_entities = 0;
    u32 added_entities = 0;
    u32 removed_entities = 0;
    u64 delta_bytes = 0;
};

struct LoadedDeltaSlot {
    SaveSlotInfo info;
    std::string merged_scene_json;
    std::string delta_json;
    std::string play_state_json; ///< gameplay script state saved with the scene ("" = none)
};

/// Reads and writes delta save slots into yr::platform::UserStore (or in-memory fallback for tests).
class DeltaSaveSlotManager {
public:
    explicit DeltaSaveSlotManager(platform::UserStore* store = nullptr,
                                  u32 slot_count = kDefaultSaveSlotCount);

    void set_store(platform::UserStore* store) noexcept { store_ = store; }
    [[nodiscard]] u32 slot_count() const noexcept { return slot_count_; }
    [[nodiscard]] static std::string slot_id_for(u32 index);

    /// Computes ECS delta (baseline_json -> current_json) via yr::ecs::make_scene_delta
    /// and writes the envelope atomically to `slot_id`.
    [[nodiscard]] Result<SaveSlotInfo> save_slot(std::string_view slot_id,
                                                 std::string_view baseline_json,
                                                 std::string_view current_json,
                                                 std::string_view scene_label,
                                                 f64 play_time_s = 0.0,
                                                 std::string_view play_state_json = {});

    /// Loads `slot_id` and applies its delta onto `baseline_json` via yr::ecs::apply_scene_delta.
    [[nodiscard]] Result<LoadedDeltaSlot> load_slot(std::string_view slot_id,
                                                    std::string_view baseline_json) const;

    /// Returns metadata for every slot (1..slot_count).
    [[nodiscard]] std::vector<SaveSlotInfo> list_slots() const;
    [[nodiscard]] SaveSlotInfo inspect_slot(std::string_view slot_id) const;

private:
    platform::UserStore* store_ = nullptr;
    u32 slot_count_ = kDefaultSaveSlotCount;
    // In-memory store when no disk UserStore is attached (deterministic headless tests).
    std::map<std::string, std::string, std::less<>> memory_slots_;
};

} // namespace yr::flow
