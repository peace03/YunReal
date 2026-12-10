#pragma once

// Internal to yr_animation: skin binding weight assignment shared by skin_binding.cpp and
// skin_binding_weights.cpp.

#include "yunreal/animation/skin_binding.hpp"

#include <array>
#include <limits>
#include <span>

namespace yr::animation::rig_detail {

inline constexpr u32 kBindCandidates = 6; ///< nearest bones kept per vertex before the hierarchy filter

inline constexpr f32 kInfDist = std::numeric_limits<f32>::infinity();

/// The nearest bones of one vertex (ascending distance).
struct Nearest {
    std::array<u32, kBindCandidates> bone{};
    std::array<f32, kBindCandidates> dist{kInfDist, kInfDist, kInfDist, kInfDist, kInfDist, kInfDist};

    void offer(u32 b, f32 d) noexcept {
        if (!(d < dist[kBindCandidates - 1])) return;
        u32 k = kBindCandidates - 1;
        while (k > 0 && d < dist[k - 1]) {
            dist[k] = dist[k - 1];
            bone[k] = bone[k - 1];
            --k;
        }
        dist[k] = d;
        bone[k] = b;
    }
};

/// Weights from the per-vertex nearest bones; thickness = per-bone interior radius, radius = the
/// blend band limit, h = voxel size. Fills out.joints / out.weights (normalized, zero slots cleared).
void assign_weights(std::span<const Vec3> positions, std::span<const u32> indices, std::span<const BindBone> bones,
                    std::span<const f32> thickness, std::span<const Nearest> nearest, f32 radius, f32 h, SkinnedMeshData& out);

} // namespace yr::animation::rig_detail
