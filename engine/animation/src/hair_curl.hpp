// SPDX-License-Identifier: Apache-2.0
// Adapted from GroomLab v0.55.0 (commit 0f6bf2f3435fe94e5572fac576a6fb38233905d1), Copyright 2026 Nick
// Rutlinh, https://github.com/thekesslereffect/groomlab: engine/core/include/groomlab/shared/groom_math.h
// (hash, spacing noise, angle, switchbacks) and engine/gpu/shaders/look.slang (axis, first frame, ease,
// lock, weighted curls).
// Changes by the YunReal authors (2026): rewritten in C++23 on glm; metres; only helix / flattened helix /
// wave; the axis is a uniformly sampled polyline (chord arc length, no Hermite quadrature or
// frequencyProfile); no skips, zigzag, coil widths, double switchbacks or half-turn tie blending.
#pragma once

#include "yunreal/animation/hair_groom.hpp"

namespace yr::animation::hair_detail {

/// Four draws in [0, 1) of one strand or lock: phase, radius, frequency, plane.
using CurlDraw = std::array<f32, 4>;

/// Wellons' lowbias32.
[[nodiscard]] u32 curl_hash(u32 x) noexcept;
/// Salted draw in [0, 1).
[[nodiscard]] f32 curl_unit(u32 key, u32 salt) noexcept;

/// Reach of a curl that keeps its hair length: axis length / hair length for `turns_per_m` turns counted
/// along the hair at `radius_m`. A curl wider than its hair allows is narrowed (`radius_m` is updated).
[[nodiscard]] f32 curl_reach(f32 turns_per_m, f32& radius_m) noexcept;

/// Moves `points` (evenly spaced samples of the strand's curve) onto their curl about `axis` (the strand's
/// own curve, or its lock's), as offsets in the axis's rotation-minimizing frames. `lock`: the draw of the
/// lock when it curls as one, else null. `root_normal` seeds the frames. Returns the turns made.
f32 apply_curl(const HairCurlRecipe& recipe, std::span<const Vec3> axis, const Vec3& root_normal, const CurlDraw& own,
               const CurlDraw* lock, std::span<Vec3> points);

} // namespace yr::animation::hair_detail
