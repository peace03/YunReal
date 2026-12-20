#pragma once

// Item 195 (Phase C2): closed-form solvers of rigid machine hierarchies (no skinning):
//   piston   a cylinder pivoting about its base aims its +Y at a target; the rod slides along it
//   two-bone analytic IK (shoulder -> elbow -> hand) with a pole hint, for the first-person arm

#include "yunreal/core/types.hpp"

namespace yr::physics_interact {

struct PistonPose {
    Quat rotation{1.0f, 0.0f, 0.0f, 0.0f}; ///< world rotation that maps +Y onto base -> target
    f32 length = 0.0f;                     ///< base -> target distance (m)
};

/// Minimal-twist aim of +Y from `base` toward `target`, starting from `reference` (the rest
/// rotation, so the cylinder keeps its roll). Degenerate (coincident) points keep `reference`.
[[nodiscard]] PistonPose solve_piston(const Vec3& base, const Vec3& target, const Quat& reference) noexcept;

struct TwoBoneResult {
    Vec3 elbow{0.0f};
    Vec3 hand{0.0f};  ///< reached hand position (target pulled in when out of reach)
    bool reached = false;
};

/// Analytic two-bone IK: upper bone `l1` from `root`, lower bone `l2`, hand toward `target`, the
/// elbow bending toward `pole` (a direction). Lengths must be > 0.
[[nodiscard]] TwoBoneResult solve_two_bone_ik(const Vec3& root, f32 l1, f32 l2, const Vec3& target,
                                              const Vec3& pole) noexcept;

/// World rotation that maps +Y onto `dir` with minimal twist from `reference` (helper for bones).
[[nodiscard]] Quat aim_y(const Vec3& dir, const Quat& reference) noexcept;

} // namespace yr::physics_interact
