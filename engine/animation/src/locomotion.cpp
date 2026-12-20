#include "yunreal/animation/locomotion.hpp"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace yr::animation {

namespace {

[[nodiscard]] Vec3 unit(const Vec3& v, const Vec3& fallback) noexcept {
    const f32 l = glm::length(v);
    return l > 1e-8f ? v / l : fallback;
}

/// Shortest rotation taking unit a to unit b.
[[nodiscard]] Quat rotation_between(const Vec3& a, const Vec3& b) noexcept {
    const f32 d = std::clamp(glm::dot(a, b), -1.0f, 1.0f);
    if (d > 0.999999f) return Quat(1.0f, 0.0f, 0.0f, 0.0f);
    if (d < -0.999999f) {
        Vec3 axis = glm::cross(Vec3(1.0f, 0.0f, 0.0f), a);
        if (glm::length(axis) < 1e-4f) axis = glm::cross(Vec3(0.0f, 1.0f, 0.0f), a);
        return glm::angleAxis(3.14159265f, glm::normalize(axis));
    }
    return glm::angleAxis(std::acos(d), unit(glm::cross(a, b), Vec3(0.0f, 0.0f, 1.0f)));
}

/// Deltas that move the chain (root, mid, end) to (root, mid2, end2).
[[nodiscard]] TwoBoneIkResult deltas(const TwoBoneChain& c, const Vec3& mid2, const Vec3& end2, const Vec3& target) noexcept {
    TwoBoneIkResult r{};
    const Vec3 u0 = unit(c.mid - c.root, Vec3(0.0f, -1.0f, 0.0f));
    const Vec3 u1 = unit(mid2 - c.root, u0);
    r.root_delta = rotation_between(u0, u1);
    // The lower bone after the root rotation, then aligned to its new direction.
    const Vec3 l0 = unit(r.root_delta * (c.end - c.mid), u1);
    const Vec3 l1 = unit(end2 - mid2, l0);
    r.mid_delta = rotation_between(l0, l1);
    r.mid = mid2;
    r.end = end2;
    r.error_m = glm::length(end2 - target);
    return r;
}

} // namespace

TwoBoneIkResult solve_two_bone_ik(const TwoBoneChain& c, const Vec3& target, const Vec3& pole, f32 max_extension) noexcept {
    const f32 a = glm::length(c.mid - c.root);
    const f32 b = glm::length(c.end - c.mid);
    if (a < 1e-6f || b < 1e-6f) return {};
    const Vec3 to_target = target - c.root;
    const f32 reach_max = (a + b) * std::clamp(max_extension, 0.5f, 1.0f);
    const f32 reach_min = std::abs(a - b) + 1e-4f;
    const f32 d_raw = glm::length(to_target);
    const f32 d = std::clamp(d_raw, reach_min, reach_max);
    const Vec3 dir = unit(to_target, unit(c.end - c.root, Vec3(0.0f, -1.0f, 0.0f)));
    // Bend plane: toward the pole, or the current knee offset when the pole is along the reach.
    Vec3 bend = pole - dir * glm::dot(pole, dir);
    if (glm::length(bend) < 1e-4f) bend = (c.mid - c.root) - dir * glm::dot(c.mid - c.root, dir);
    bend = unit(bend, Vec3(0.0f, 0.0f, 1.0f));
    // Law of cosines: distance of the knee along dir and away from it.
    const f32 x = (a * a - b * b + d * d) / (2.0f * d);
    const f32 h = std::sqrt((std::max)(a * a - x * x, 0.0f));
    const Vec3 mid2 = c.root + dir * x + bend * h;
    const Vec3 end2 = c.root + dir * d;
    TwoBoneIkResult r = deltas(c, mid2, end2, target);
    r.reached = d_raw <= reach_max + 1e-5f && d_raw >= reach_min - 1e-5f;
    return r;
}

TwoBoneIkResult solve_fabrik(const TwoBoneChain& c, const Vec3& target, const Vec3& pole, u32 iterations,
                             f32 tolerance_m) noexcept {
    const f32 a = glm::length(c.mid - c.root);
    const f32 b = glm::length(c.end - c.mid);
    if (a < 1e-6f || b < 1e-6f) return {};
    Vec3 p0 = c.root;
    Vec3 p1 = c.mid;
    Vec3 p2 = c.end;
    const f32 d = glm::length(target - p0);
    if (d >= a + b) {
        const Vec3 dir = unit(target - p0, Vec3(0.0f, -1.0f, 0.0f));
        p1 = p0 + dir * a;
        p2 = p1 + dir * b;
        TwoBoneIkResult r = deltas(c, p1, p2, target);
        r.reached = false;
        return r;
    }
    for (u32 it = 0; it < iterations; ++it) {
        // Pole pull keeps the knee bending forward (FABRIK alone may flip it).
        const Vec3 axis = unit(target - p0, Vec3(0.0f, -1.0f, 0.0f));
        const Vec3 off = p1 - p0 - axis * glm::dot(p1 - p0, axis);
        const Vec3 pole_off = pole - axis * glm::dot(pole, axis);
        if (glm::dot(off, pole_off) < 0.0f) p1 -= 2.0f * off;
        // Backward: end at the target.
        p2 = target;
        p1 = p2 + unit(p1 - p2, Vec3(0.0f, 1.0f, 0.0f)) * b;
        // Forward: root fixed.
        p1 = p0 + unit(p1 - p0, Vec3(0.0f, -1.0f, 0.0f)) * a;
        p2 = p1 + unit(p2 - p1, Vec3(0.0f, -1.0f, 0.0f)) * b;
        if (glm::length(p2 - target) < tolerance_m) break;
    }
    return deltas(c, p1, p2, target);
}

StrideWarp stride_warp(f32 desired, f32 clip_speed, f32 min_rate, f32 max_rate, f32 min_stride, f32 max_stride) noexcept {
    if (!(clip_speed > 1e-4f) || !(desired > 0.0f)) return {};
    const f32 ratio = desired / clip_speed;
    StrideWarp w{};
    w.rate = std::clamp(ratio, min_rate, max_rate);
    w.stride_scale = std::clamp(ratio / w.rate, min_stride, max_stride);
    return w;
}

OrientationWarp orientation_warp(f32 travel_angle_rad, u32 spine_count, f32 max_angle_rad) noexcept {
    OrientationWarp w{};
    w.pelvis_yaw = std::clamp(travel_angle_rad, -max_angle_rad, max_angle_rad);
    w.spine_yaw_each = spine_count > 0 ? -w.pelvis_yaw / static_cast<f32>(spine_count) : 0.0f;
    return w;
}

f32 distance_match_time(std::span<const f32> d, f32 fps, f32 target) noexcept {
    if (d.empty() || !(fps > 0.0f)) return 0.0f;
    if (target <= d.front()) return 0.0f;
    if (target >= d.back()) return static_cast<f32>(d.size() - 1) / fps;
    const auto it = std::lower_bound(d.begin(), d.end(), target);
    const usize i = static_cast<usize>(it - d.begin());
    const f32 d0 = d[i - 1];
    const f32 d1 = d[i];
    const f32 f = d1 > d0 ? (target - d0) / (d1 - d0) : 0.0f;
    return (static_cast<f32>(i - 1) + f) / fps;
}

f32 time_warp_rate(f32 clip_time, f32 event_time, f32 time_to_event, f32 min_rate, f32 max_rate) noexcept {
    if (!(time_to_event > 1e-4f) || clip_time >= event_time) return 1.0f;
    return std::clamp((event_time - clip_time) / time_to_event, min_rate, max_rate);
}

AnimLod select_anim_lod(f32 px, const AnimLodThresholds& t) noexcept {
    if (px >= t.full_px) return {};
    if (px >= t.half_px) return {.interval = 2, .foot_ik = false, .twist = true, .warping = true};
    return {.interval = 4, .foot_ik = false, .twist = false, .warping = false};
}

f32 screen_height_px(f32 height_m, f32 distance_m, f32 fov_y_rad, u32 viewport_height) noexcept {
    const f32 d = (std::max)(distance_m, 0.05f);
    const f32 half = std::tan((std::max)(fov_y_rad, 1e-3f) * 0.5f);
    return height_m / (2.0f * d * half) * static_cast<f32>(viewport_height);
}

} // namespace yr::animation
