#pragma once

// Phase G3-a (engine/anim): Per-joint bone masks (upper/lower-body split, spine ramp, complement).

#include "yunreal/anim/anim_asset.hpp"
#include "yunreal/anim/anim_types.hpp"

#include <span>
#include <vector>

namespace yr::anim {

struct BoneMask {
    std::string name;
    /// Per-joint weights in library/rig joint order, clamped to [0, 1].
    std::vector<f32> weights;
};

/// Builds a bone mask over `library` from `desc` (subtree at `root_joint` = 1, optional overrides,
/// optional inversion for lower-body complement).
[[nodiscard]] BoneMask build_bone_mask(const AnimLibrary& library, const LayerMaskDesc& desc);

/// Returns `1 - mask.weights[j]` for every joint (lower-body complement of an upper-body mask).
[[nodiscard]] BoneMask invert_bone_mask(const BoneMask& mask, std::string name = "lower_body");

/// Builds the default upper-body mask for a humanoid skeleton (spine_01..spine_03 ramp + arms/head).
[[nodiscard]] BoneMask make_default_upper_body_mask(const AnimLibrary& library);

} // namespace yr::anim
