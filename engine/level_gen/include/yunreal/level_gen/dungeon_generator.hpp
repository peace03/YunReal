#pragma once

// Item 229 (Phase F3-A): deterministic modular room-door dungeon generator and scene builder.

#include "yunreal/core/result.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/level_gen/types.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace yr::level_gen {

/// Built-in 8-template indoor facility palette (start hub, corridors, junction, chambers, goal vault).
[[nodiscard]] std::vector<RoomTemplate> default_room_palette();

/// Rotates a local cell coordinate inside `size` by `quarter_turns_cw` clockwise 90 deg steps around +Y
/// (North = -Z, East = +X, South = +Z, West = -X). Also returns the rotated footprint in `out_size`.
[[nodiscard]] std::array<i32, 3> rotate_cell(const std::array<i32, 3>& cell,
                                             const std::array<i32, 3>& size,
                                             u32 quarter_turns_cw,
                                             std::array<i32, 3>* out_size = nullptr) noexcept;

/// Validates a template list and config before generation.
[[nodiscard]] Result<void> validate_config(const GeneratorConfig& config);

/// Deterministically assembles a non-overlapping, fully connected modular room-door layout.
[[nodiscard]] Result<LevelLayout> generate_modular_level(const GeneratorConfig& config = {});

/// Independently verifies zero cell/AABB overlap, BFS graph reachability, goal presence, and door alignment.
[[nodiscard]] LayoutVerification verify_layout(const LevelLayout& layout);

/// Platform-independent FNV-1a 64-bit hash over rooms and doors for determinism checks.
[[nodiscard]] u64 compute_layout_hash(const LevelLayout& layout) noexcept;

/// Builds a canonical `.yun.scene.json` SceneDocument with deduplicated walls, walkable doorways,
/// static box Colliders (for Jolt Physics & Recast NavMesh), lighting, props, and cameras.
[[nodiscard]] Result<ecs::SceneDocument> build_scene_document(const LevelLayout& layout,
                                                              const GeneratorConfig& config = {});

/// Parses a GeneratorConfig from JSON (lenient, defaults applied for omitted fields).
[[nodiscard]] Result<GeneratorConfig> parse_config_json(std::string_view json);

/// Serializes a LevelLayout to JSON.
[[nodiscard]] Result<std::string> layout_to_json(const LevelLayout& layout);

} // namespace yr::level_gen
