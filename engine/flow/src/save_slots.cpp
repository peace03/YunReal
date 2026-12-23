#include "yunreal/flow/save_slots.hpp"

#include <chrono>
#include <ctime>
#include <glaze/glaze.hpp>
#include <iomanip>
#include <sstream>

namespace yr::flow {

namespace save_detail {

struct DeltaSlotEnvelope {
    std::string scene_label;
    std::string timestamp_utc;
    f64 play_time_s = 0.0;
    u32 changed_entities = 0;
    u32 added_entities = 0;
    u32 removed_entities = 0;
    u64 delta_bytes = 0;
    std::string delta_json;
    std::string play_state_json; // Phase G1.5; absent in older slots
};

} // namespace save_detail

namespace {

[[nodiscard]] std::string utc_now_iso() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm utc{};
#ifdef _WIN32
    gmtime_s(&utc, &tt);
#else
    gmtime_r(&tt, &utc);
#endif
    std::ostringstream ss;
    ss << std::put_time(&utc, "%Y-%m-%d %H:%M UTC");
    return ss.str();
}

} // namespace

DeltaSaveSlotManager::DeltaSaveSlotManager(platform::UserStore* store, u32 slot_count)
    : store_(store), slot_count_(slot_count == 0u ? kDefaultSaveSlotCount : slot_count) {}

std::string DeltaSaveSlotManager::slot_id_for(u32 index) {
    return "slot_" + std::to_string(index + 1u);
}

Result<SaveSlotInfo> DeltaSaveSlotManager::save_slot(std::string_view slot_id,
                                                     std::string_view baseline_json,
                                                     std::string_view current_json,
                                                     std::string_view scene_label,
                                                     f64 play_time_s,
                                                     std::string_view play_state_json) {
    if (!platform::is_safe_user_name(slot_id)) {
        return make_error(ErrorCode::InvalidArgument, "Invalid save slot id: " + std::string(slot_id));
    }

    ecs::SceneDeltaStats stats{};
    auto delta = ecs::make_scene_delta(baseline_json, current_json, scene_label, &stats);
    if (!delta) return std::unexpected(delta.error());

    save_detail::DeltaSlotEnvelope env{
        .scene_label = std::string(scene_label),
        .timestamp_utc = utc_now_iso(),
        .play_time_s = play_time_s,
        .changed_entities = stats.changed,
        .added_entities = stats.added,
        .removed_entities = stats.removed,
        .delta_bytes = static_cast<u64>(delta->size()),
        .delta_json = std::move(*delta),
        .play_state_json = std::string(play_state_json),
    };

    std::string payload;
    if (glz::write_json(env, payload)) {
        return make_error(ErrorCode::ParseError, "Failed to serialize delta save slot envelope.");
    }

    if (store_) {
        if (auto w = store_->write_save(slot_id, kDeltaSaveDataVersion, payload); !w) {
            return std::unexpected(w.error());
        }
    } else {
        memory_slots_[std::string(slot_id)] = std::move(payload);
    }

    return SaveSlotInfo{
        .slot_id = std::string(slot_id),
        .occupied = true,
        .scene_label = env.scene_label,
        .timestamp_utc = env.timestamp_utc,
        .play_time_s = env.play_time_s,
        .changed_entities = env.changed_entities,
        .added_entities = env.added_entities,
        .removed_entities = env.removed_entities,
        .delta_bytes = env.delta_bytes,
    };
}

Result<LoadedDeltaSlot> DeltaSaveSlotManager::load_slot(std::string_view slot_id,
                                                        std::string_view baseline_json) const {
    if (!platform::is_safe_user_name(slot_id)) {
        return make_error(ErrorCode::InvalidArgument, "Invalid save slot id: " + std::string(slot_id));
    }

    std::string raw_payload;
    if (store_) {
        auto saved = store_->read_save(slot_id, kDeltaSaveDataVersion);
        if (!saved) return std::unexpected(saved.error());
        raw_payload = std::move(saved->payload);
    } else {
        const auto it = memory_slots_.find(slot_id);
        if (it == memory_slots_.end()) {
            return make_error(ErrorCode::NotFound, "Save slot is empty: " + std::string(slot_id));
        }
        raw_payload = it->second;
    }

    save_detail::DeltaSlotEnvelope env{};
    if (auto ec = glz::read<glz::opts{.error_on_unknown_keys = false}>(env, raw_payload); ec) {
        return make_error(ErrorCode::ParseError, "Corrupt save slot payload: " + std::string(slot_id));
    }

    ecs::SceneDeltaStats stats{};
    auto merged = ecs::apply_scene_delta(baseline_json, env.delta_json, &stats);
    if (!merged) return std::unexpected(merged.error());

    return LoadedDeltaSlot{
        .info = {
            .slot_id = std::string(slot_id),
            .occupied = true,
            .scene_label = env.scene_label,
            .timestamp_utc = env.timestamp_utc,
            .play_time_s = env.play_time_s,
            .changed_entities = env.changed_entities,
            .added_entities = env.added_entities,
            .removed_entities = env.removed_entities,
            .delta_bytes = env.delta_bytes,
        },
        .merged_scene_json = std::move(*merged),
        .delta_json = std::move(env.delta_json),
        .play_state_json = std::move(env.play_state_json),
    };
}

SaveSlotInfo DeltaSaveSlotManager::inspect_slot(std::string_view slot_id) const {
    SaveSlotInfo info{.slot_id = std::string(slot_id), .occupied = false};
    std::string raw_payload;
    if (store_) {
        auto saved = store_->read_save(slot_id, kDeltaSaveDataVersion);
        if (!saved) return info;
        raw_payload = std::move(saved->payload);
    } else {
        const auto it = memory_slots_.find(slot_id);
        if (it == memory_slots_.end()) return info;
        raw_payload = it->second;
    }
    save_detail::DeltaSlotEnvelope env{};
    if (glz::read<glz::opts{.error_on_unknown_keys = false}>(env, raw_payload)) {
        return info;
    }
    info.occupied = true;
    info.scene_label = env.scene_label;
    info.timestamp_utc = env.timestamp_utc;
    info.play_time_s = env.play_time_s;
    info.changed_entities = env.changed_entities;
    info.added_entities = env.added_entities;
    info.removed_entities = env.removed_entities;
    info.delta_bytes = env.delta_bytes;
    return info;
}

std::vector<SaveSlotInfo> DeltaSaveSlotManager::list_slots() const {
    std::vector<SaveSlotInfo> out;
    out.reserve(slot_count_);
    for (u32 i = 0; i < slot_count_; ++i) {
        out.push_back(inspect_slot(slot_id_for(i)));
    }
    return out;
}

} // namespace yr::flow
