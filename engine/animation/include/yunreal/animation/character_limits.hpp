#pragma once

// Item 207 (D1-a review): input limits of the character runtime. SkinnedCharacter / VatCrowd come
// from scene files and MCP (character.drive); every value that drives a loop, an allocation or a
// division is checked here before use, so a malicious scene or request is rejected (that character
// is skipped) instead of hanging the frame or overflowing a size.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/ecs/components.hpp"

#include <array>
#include <span>
#include <vector>

namespace yr::animation {

inline constexpr usize kMaxCharacterPathPoints = 1024;
inline constexpr f32 kMaxCharacterCoordinate = 1.0e5f;  ///< |x|, |y|, |z| of a waypoint (m)
inline constexpr f32 kMaxCharacterSpeedMps = 50.0f;
inline constexpr u32 kMaxVatCrowdCount = 4096;
inline constexpr f32 kMaxVatCrowdExtent = 1.0e4f;       ///< extent / min_spacing_m (m)
inline constexpr f32 kMaxVatPlayback = 100.0f;          ///< |playback|
inline constexpr u64 kMaxVatVertexFrames = u64{1} << 22; ///< 4M vertex-frames = 64 MiB of VAT frames

/// Waypoints: at most kMaxCharacterPathPoints, every coordinate finite and within kMaxCharacterCoordinate.
[[nodiscard]] Result<void> validate_character_path(std::span<const std::array<f32, 3>> path);
/// Path plus the finite / range checks of speed, turn rate, pauses and the reach timing.
[[nodiscard]] Result<void> validate_skinned_character(const ecs::SkinnedCharacter& c);
/// count <= kMaxVatCrowdCount, finite non-negative extent / spacing, finite fps and playback.
[[nodiscard]] Result<void> validate_vat_crowd(const ecs::VatCrowd& c);

/// Seeded crowd scatter (rejection sampling with a minimum spacing, uniform-grid neighbour test so
/// the cost is O(count) instead of O(count^2)). `count` is clamped to kMaxVatCrowdCount and the
/// attempts to 40 per instance. Per accepted point the two following uniform draws of the same
/// sequence are returned too (yaw, phase), as the runtime consumed them before.
struct CrowdScatter {
    std::vector<std::array<f32, 2>> points; ///< local (x, z)
    std::vector<std::array<f32, 2>> draws;  ///< per point: {yaw, phase} uniforms in [0, 1)
};
[[nodiscard]] CrowdScatter scatter_crowd(u32 count, std::array<f32, 2> extent, f32 min_spacing, u32 seed);

} // namespace yr::animation
