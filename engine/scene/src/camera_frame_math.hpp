#pragma once

// Internal geometry shared by the camera frame QA files.

#include "yunreal/scene/camera_frame_qa.hpp"

#include <array>
#include <cmath>
#include <optional>

namespace yr::scene::frameqa {

using V3 = std::array<f64, 3>;

inline constexpr f64 kPi = 3.14159265358979323846;
inline constexpr f64 kDeg = kPi / 180.0;

struct Basis {
    V3 right{1, 0, 0};
    V3 up{0, 1, 0};
    V3 fwd{0, 0, -1};
};

/// Rows of R = Ry(yaw) * Rx(pitch) * Rz(roll) applied to the camera axes.
[[nodiscard]] inline V3 rotate_yxz(const V3& v, const std::array<f32, 3>& euler_deg) {
    const f64 p = euler_deg[0] * kDeg;
    const f64 y = euler_deg[1] * kDeg;
    const f64 r = euler_deg[2] * kDeg;
    // Rz
    V3 a{v[0] * std::cos(r) - v[1] * std::sin(r), v[0] * std::sin(r) + v[1] * std::cos(r), v[2]};
    // Rx
    V3 b{a[0], a[1] * std::cos(p) - a[2] * std::sin(p), a[1] * std::sin(p) + a[2] * std::cos(p)};
    // Ry
    return {b[0] * std::cos(y) + b[2] * std::sin(y), b[1], -b[0] * std::sin(y) + b[2] * std::cos(y)};
}

[[nodiscard]] inline Basis basis_of(const std::array<f32, 3>& euler_deg) {
    return {rotate_yxz({1, 0, 0}, euler_deg), rotate_yxz({0, 1, 0}, euler_deg),
            rotate_yxz({0, 0, -1}, euler_deg)};
}

[[nodiscard]] inline V3 to_v3(const std::array<f32, 3>& a) { return {a[0], a[1], a[2]}; }
[[nodiscard]] inline f64 dot(const V3& a, const V3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
[[nodiscard]] inline V3 sub(const V3& a, const V3& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }

struct NdcRect {
    f64 x0 = 0, y0 = 0, x1 = 0, y1 = 0; ///< unclamped
};

/// NDC bounds of the part of `box` in front of the near plane; nullopt when it is all behind it.
[[nodiscard]] std::optional<NdcRect> project_box(const FrameQaPose& pose,
                                                 const Basis& basis,
                                                 f64 aspect,
                                                 const FrameQaBox& box);

/// Area of `rect` clipped to the frame, as a fraction of the frame (0..1).
[[nodiscard]] f64 clipped_area_fraction(const NdcRect& rect);

/// Distance from `p` to the box (0 inside).
[[nodiscard]] f64 distance_to_box(const V3& p, const FrameQaBox& box);

/// Smallest move taking `p` at least `clearance` away from the box.
[[nodiscard]] V3 push_out_of_box(const V3& p, const FrameQaBox& box, f64 clearance);

struct ShotDiagnosis {
    FrameQaShot shot;
    std::vector<FrameQaFailure> failures;
};

[[nodiscard]] ShotDiagnosis diagnose_shot(const FrameQaScene& scene,
                                          const FrameQaOptions& options,
                                          const FrameQaPose& pose,
                                          u32 index);

[[nodiscard]] FrameQaFix suggest_fix(const FrameQaScene& scene,
                                     const FrameQaOptions& options,
                                     const FrameQaPose& pose,
                                     u32 index);

} // namespace yr::scene::frameqa
