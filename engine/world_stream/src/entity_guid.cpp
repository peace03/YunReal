#include "yunreal/world_stream/entity_guid.hpp"

#include <charconv>
#include <format>

namespace yr::world_stream {

namespace {

[[nodiscard]] u64 fnv1a(u64 h, std::string_view text) noexcept {
    for (const char c : text) {
        h ^= static_cast<u8>(c);
        h *= 1099511628211ull;
    }
    return h;
}

/// splitmix64 finalizer: FNV alone leaves the high bits of short strings poorly mixed.
[[nodiscard]] u64 mix(u64 x) noexcept {
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

} // namespace

EntityGuid make_entity_guid(std::string_view level_id, std::string_view entity_id) noexcept {
    const auto half = [&](u64 basis) {
        // '\n' cannot occur in either id, so ("a", "b") and ("ab", "") never hash the same text.
        return mix(fnv1a(fnv1a(fnv1a(basis, level_id), "\n"), entity_id));
    };
    EntityGuid g{.hi = half(14695981039346656037ull), .lo = half(0x9E3779B97F4A7C15ull)};
    if (!g.is_valid()) g.lo = 1;
    return g;
}

std::string to_string(const EntityGuid& guid) {
    return std::format("{:016x}{:016x}", guid.hi, guid.lo);
}

Result<EntityGuid> parse_entity_guid(std::string_view text) {
    EntityGuid g;
    const auto read = [](std::string_view part, u64& out) {
        const auto [ptr, ec] = std::from_chars(part.data(), part.data() + part.size(), out, 16);
        return ec == std::errc{} && ptr == part.data() + part.size();
    };
    if (text.size() != 32 || !read(text.substr(0, 16), g.hi) || !read(text.substr(16), g.lo) || !g.is_valid()) {
        return make_error(ErrorCode::ParseError, "An entity GUID is 32 hex digits and not zero.", std::string(text));
    }
    return g;
}

Result<void> LevelRegistry::reset(std::string level_id, std::span<const std::pair<std::string, u64>> entities) {
    std::vector<Slot> slots;
    std::unordered_map<EntityGuid, u32, EntityGuidHash> index;
    slots.reserve(entities.size());
    index.reserve(entities.size());
    for (const auto& [id, entity] : entities) {
        if (!index.emplace(make_entity_guid(level_id, id), static_cast<u32>(slots.size())).second) {
            return make_error(ErrorCode::AlreadyExists, "Two entities of level '" + level_id + "' share a GUID.", id);
        }
        slots.push_back({.id = id, .entity = entity});
    }
    level_id_ = std::move(level_id);
    slots_ = std::move(slots);
    index_ = std::move(index);
    ++epoch_;
    return {};
}

void LevelRegistry::clear() noexcept {
    level_id_.clear();
    slots_.clear();
    index_.clear();
    ++epoch_;
}

LevelEntityHandle LevelRegistry::find(const EntityGuid& guid) const noexcept {
    const auto it = index_.find(guid);
    return it == index_.end() ? LevelEntityHandle{} : LevelEntityHandle{.index = it->second, .generation = epoch_};
}

std::optional<u64> LevelRegistry::resolve(LevelEntityHandle handle) const noexcept {
    if (handle.generation != epoch_ || handle.index >= slots_.size()) return std::nullopt;
    return slots_[handle.index].entity;
}

const std::string* LevelRegistry::entity_id(LevelEntityHandle handle) const noexcept {
    if (handle.generation != epoch_ || handle.index >= slots_.size()) return nullptr;
    return &slots_[handle.index].id;
}

} // namespace yr::world_stream
