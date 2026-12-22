#include "yunreal/world_stream/persistent_world.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace yr::world_stream {

namespace {

[[nodiscard]] Result<void> check_key(std::string_view key) {
    if (key.empty()) return make_error(ErrorCode::InvalidArgument, "A persistent world key cannot be empty.");
    return {};
}

} // namespace

Result<void> PersistentWorld::set_progress(std::string key, f64 value) {
    if (auto r = check_key(key); !r) return r;
    if (!std::isfinite(value)) return make_error(ErrorCode::InvalidArgument, "Progress values must be finite.", key);
    state_.progress[std::move(key)] = value;
    ++revision_;
    return {};
}

f64 PersistentWorld::progress(std::string_view key, f64 fallback) const {
    const auto it = state_.progress.find(std::string(key));
    return it == state_.progress.end() ? fallback : it->second;
}

Result<u32> PersistentWorld::add_item(std::string item, i64 delta) {
    if (auto r = check_key(item); !r) return std::unexpected(r.error());
    constexpr i64 kMax = (std::numeric_limits<u32>::max)();
    const i64 have = item_count(item);
    if (delta < -have || delta > kMax - have) {
        return make_error(ErrorCode::InvalidArgument, "Item count would leave the valid range.", item);
    }
    const u32 count = static_cast<u32>(have + delta);
    if (count == 0) {
        state_.inventory.erase(item);
    } else {
        state_.inventory[std::move(item)] = count;
    }
    ++revision_;
    return count;
}

u32 PersistentWorld::item_count(std::string_view item) const {
    const auto it = state_.inventory.find(std::string(item));
    return it == state_.inventory.end() ? 0u : it->second;
}

Result<void> PersistentWorld::set_volume(std::string bus, f32 volume) {
    if (auto r = check_key(bus); !r) return r;
    if (!std::isfinite(volume)) return make_error(ErrorCode::InvalidArgument, "Volumes must be finite.", bus);
    state_.mixer[std::move(bus)] = std::clamp(volume, 0.0f, 1.0f);
    ++revision_;
    return {};
}

Result<void> PersistentWorld::set_setting(std::string key, std::string value) {
    if (auto r = check_key(key); !r) return r;
    state_.settings[std::move(key)] = std::move(value);
    ++revision_;
    return {};
}

Result<EntityGuid> PersistentWorld::set_ref(std::string key, std::string level, std::string entity) {
    if (auto r = check_key(key); !r) return std::unexpected(r.error());
    if (level.empty() || entity.empty()) {
        return make_error(ErrorCode::InvalidArgument, "A persistent reference needs a level and an entity id.", key);
    }
    const EntityGuid guid = make_entity_guid(level, entity);
    state_.refs[std::move(key)] = {.level = std::move(level), .entity = std::move(entity), .guid = to_string(guid)};
    ++revision_;
    return guid;
}

Result<EntityGuid> PersistentWorld::ref(std::string_view key) const {
    const auto it = state_.refs.find(std::string(key));
    if (it == state_.refs.end()) return make_error(ErrorCode::NotFound, "No persistent reference.", std::string(key));
    return parse_entity_guid(it->second.guid);
}

Result<std::string> PersistentWorld::to_json() const {
    std::string out;
    if (glz::write_json(state_, out)) return make_error(ErrorCode::ParseError, "Persistent world not serializable.");
    return out;
}

Result<void> PersistentWorld::from_json(std::string_view json) {
    PersistentState next;
    const std::string text(json); // glaze reads null-terminated input
    if (const auto ec = glz::read<glz::opts{.error_on_unknown_keys = false}>(next, text); ec) {
        return make_error(ErrorCode::ParseError, "Persistent world JSON is malformed.", glz::format_error(ec, text));
    }
    if (next.version != 1) {
        return make_error(ErrorCode::SchemaValidationError, "Unknown persistent world version.", std::to_string(next.version));
    }
    for (const auto& [key, ref] : next.refs) {
        if (auto g = parse_entity_guid(ref.guid); !g) return std::unexpected(g.error());
    }
    for (auto& [bus, volume] : next.mixer) volume = std::clamp(volume, 0.0f, 1.0f);
    std::erase_if(next.inventory, [](const auto& e) { return e.second == 0; });
    state_ = std::move(next);
    ++revision_;
    return {};
}

} // namespace yr::world_stream
