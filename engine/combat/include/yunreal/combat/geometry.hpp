#pragma once

// Phase I-2: capsule geometry and continuous (swept) tests. All tests use conservative advancement:
// the distance between two linearly moving shapes changes no faster than the sum of their largest
// endpoint displacements, so a penetration deeper than kSweepTolerance can never be stepped over
// (no tunneling), whatever the speed.

#include "yunreal/core/types.hpp"

#include <optional>

namespace yr::combat {

/// Penetration depth (m) below which a grazing contact may be missed.
inline constexpr f32 kSweepTolerance = 0.005f;

struct Capsule {
    Vec3 a{0.0f};
    Vec3 b{0.0f}; ///< a == b: sphere
    f32 radius = 0.0f;
};

struct Aabb {
    Vec3 min{0.0f};
    Vec3 max{0.0f};
};

struct SweepHit {
    f32 t = 0.0f;       ///< fraction of the motion, [0, 1]
    Vec3 point{0.0f};   ///< contact on the second shape's surface
};

/// Distance between segments p0-p1 and q0-q1; optionally the closest points.
[[nodiscard]] f32 segment_distance(Vec3 p0, Vec3 p1, Vec3 q0, Vec3 q1, Vec3* on_p = nullptr,
                                   Vec3* on_q = nullptr) noexcept;

/// Static overlap (the discrete test that tunnels; kept for comparison and contact checks).
[[nodiscard]] bool overlaps(const Capsule& a, const Capsule& b) noexcept;

/// First contact while capsule A moves a0 -> a1 and B moves b0 -> b1 (radii of a0 / b0).
[[nodiscard]] std::optional<SweepHit> sweep_capsules(const Capsule& a0, const Capsule& a1, const Capsule& b0,
                                                     const Capsule& b1) noexcept;

/// First contact of a sphere moving p0 -> p1 with a static box.
[[nodiscard]] std::optional<SweepHit> sweep_sphere_aabb(Vec3 p0, Vec3 p1, f32 radius, const Aabb& box) noexcept;

} // namespace yr::combat
