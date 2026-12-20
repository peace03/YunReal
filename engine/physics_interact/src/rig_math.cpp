#include "yunreal/physics_interact/rig_math.hpp"

#include <algorithm>
#include <cmath>

namespace yr::physics_interact {

Quat aim_y(const Vec3& dir, const Quat& reference) noexcept {
    const f32 len = glm::length(dir);
    if (!std::isfinite(len) || len < 1e-6f) return reference;
    const Vec3 d = dir / len;
    const Vec3 cur = glm::normalize(reference * Vec3(0.0f, 1.0f, 0.0f));
    const f32 c = std::clamp(glm::dot(cur, d), -1.0f, 1.0f);
    if (c > 0.999999f) return reference;
    Vec3 axis = glm::cross(cur, d);
    if (glm::length(axis) < 1e-6f) { // opposite: any perpendicular axis
        axis = std::abs(cur.x) < 0.9f ? glm::cross(cur, Vec3(1, 0, 0)) : glm::cross(cur, Vec3(0, 0, 1));
    }
    const Quat delta = glm::angleAxis(std::acos(c), glm::normalize(axis));
    return glm::normalize(delta * reference);
}

PistonPose solve_piston(const Vec3& base, const Vec3& target, const Quat& reference) noexcept {
    const Vec3 d = target - base;
    return {.rotation = aim_y(d, reference), .length = glm::length(d)};
}

TwoBoneResult solve_two_bone_ik(const Vec3& root, f32 l1, f32 l2, const Vec3& target, const Vec3& pole) noexcept {
    TwoBoneResult out;
    l1 = (std::max)(l1, 1e-4f);
    l2 = (std::max)(l2, 1e-4f);
    Vec3 to = target - root;
    f32 dist = glm::length(to);
    if (!std::isfinite(dist) || dist < 1e-5f) {
        to = Vec3(0.0f, -1.0f, 0.0f);
        dist = 1e-5f;
    }
    const Vec3 dir = to / dist;
    const f32 reach = l1 + l2;
    const f32 min_reach = std::abs(l1 - l2) + 1e-4f;
    out.reached = dist <= reach && dist >= min_reach;
    const f32 d = std::clamp(dist, min_reach, reach * 0.9999f);
    // Law of cosines: distance of the elbow's projection along dir and its offset from the line.
    const f32 a = (l1 * l1 - l2 * l2 + d * d) / (2.0f * d);
    const f32 h = std::sqrt((std::max)(l1 * l1 - a * a, 0.0f));
    Vec3 bend = pole - dir * glm::dot(pole, dir);
    if (glm::length(bend) < 1e-5f) {
        bend = std::abs(dir.y) < 0.9f ? glm::cross(dir, Vec3(0, 1, 0)) : glm::cross(dir, Vec3(1, 0, 0));
    }
    bend = glm::normalize(bend);
    out.elbow = root + dir * a + bend * h;
    out.hand = root + dir * d;
    return out;
}

} // namespace yr::physics_interact
