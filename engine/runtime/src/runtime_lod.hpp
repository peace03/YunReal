#pragma once

#include "yunreal/asset/mesh_lod.hpp"
#include "yunreal/core/types.hpp"

#include <optional>

namespace yr::runtime::detail {

/// Automatic LOD1 / LOD2 start distances in bounding-sphere radii at a 60 degree vertical FOV.
inline constexpr f32 kAutoLod1Radii = 10.0f;
inline constexpr f32 kAutoLod2Radii = 25.0f;
/// A switch needs the distance this far past the boundary, so a camera on it does not flicker.
inline constexpr f32 kLodHysteresis = 0.1f;

/// LOD level (0..2) at `distance`; `previous` (the level of the last frame) applies hysteresis.
[[nodiscard]] constexpr u32 select_mesh_lod(f32 distance, f32 lod1_distance, f32 lod2_distance,
                                            std::optional<u32> previous) noexcept {
    const auto level_at = [&](f32 scale) -> u32 {
        return distance > lod2_distance * scale ? 2u : (distance > lod1_distance * scale ? 1u : 0u);
    };
    const u32 level = level_at(1.0f);
    if (!previous || level == *previous) {
        return level;
    }
    if (level > *previous) {
        const u32 coarser = level_at(1.0f + kLodHysteresis);
        return coarser > *previous ? coarser : *previous;
    }
    const u32 finer = level_at(1.0f - kLodHysteresis);
    return finer < *previous ? finer : *previous;
}

} // namespace yr::runtime::detail
