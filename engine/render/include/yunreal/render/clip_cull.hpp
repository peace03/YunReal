#pragma once

#include "yunreal/core/types.hpp"

#include <cmath>

/// Conservative clip-volume rejection shared by the terrain clipmap patches and the culled
/// (streamed) PBR draws.
namespace yr::render {

/// Relative slack of the culled PBR draws: a corner must lie beyond the plane by more than this
/// fraction of |w| (0.1 % of the half-viewport, under a pixel up to 2K wide). It absorbs the
/// difference between this CPU transform and the GPU's (fused multiply-add, other summation order)
/// for geometry that touches a plane; rejecting such a box must never drop a pixel.
inline constexpr f32 kDrawCullMargin = 1e-3f;

/// true when every corner of the world AABB [lo, hi] lies outside the same clip plane of
/// `view_proj` (x < -w, x > w, y < -w, y > w), each widened by `margin * |w|`, or behind the eye
/// (w <= 0; the near plane in front of the eye keeps a perspective box clipped there anyway). Such a
/// box rasterizes no fragment, so skipping its draw cannot change the image. Depth is not tested
/// (shadow casters in front of the light's near plane still cast). Corners are linear in clip
/// space, so the test holds for perspective and orthographic matrices alike.
[[nodiscard]] inline bool aabb_outside_clip(const Mat4& view_proj, const Vec3& lo, const Vec3& hi,
                                            f32 margin) noexcept {
    bool outside[5] = {true, true, true, true, true};
    for (int c = 0; c < 8; ++c) {
        const Vec4 clip = view_proj * Vec4((c & 1) ? hi.x : lo.x, (c & 2) ? hi.y : lo.y, (c & 4) ? hi.z : lo.z, 1.0f);
        const f32 slack = margin * std::abs(clip.w);
        outside[0] = outside[0] && clip.x < -clip.w - slack;
        outside[1] = outside[1] && clip.x > clip.w + slack;
        outside[2] = outside[2] && clip.y < -clip.w - slack;
        outside[3] = outside[3] && clip.y > clip.w + slack;
        outside[4] = outside[4] && clip.w <= 0.0f;
    }
    return outside[0] || outside[1] || outside[2] || outside[3] || outside[4];
}

} // namespace yr::render
