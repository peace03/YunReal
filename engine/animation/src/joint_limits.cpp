#include "yunreal/animation/joint_limits.hpp"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace yr::animation {

namespace {

constexpr f32 kDeg = 3.14159265358979f / 180.0f;

struct Range {
    const char* joint;
    const char* child; ///< bone end
    f32 swing_deg;
    f32 twist_deg;
    bool hinge;
};

// Joint ranges after the AAOS tables: shoulder 180 (the bind A-pose is 45 below horizontal, so 145 of swing
// reaches overhead), elbow 150, forearm roll 90, wrist 80, hip 125 / 45, knee 150, ankle 50, each spine joint a
// third of the trunk's range.
constexpr Range kRanges[] = {
    {"spine_01", "spine_02", 35.0f, 25.0f, false}, {"spine_02", "spine_03", 35.0f, 25.0f, false},
    {"spine_03", "neck_01", 35.0f, 25.0f, false},  {"neck_01", "head", 50.0f, 50.0f, false},
    {"head", "", 45.0f, 50.0f, false},             {"clavicle_", "upperarm_", 40.0f, 40.0f, false},
    {"upperarm_", "lowerarm_", 145.0f, 90.0f, false}, {"lowerarm_", "hand_", 150.0f, 90.0f, true},
    {"hand_", "middle_01_", 85.0f, 90.0f, false},  {"thigh_", "calf_", 125.0f, 45.0f, false},
    {"calf_", "foot_", 150.0f, 30.0f, true},       {"foot_", "ball_", 50.0f, 35.0f, false},
};

[[nodiscard]] Vec3 unit_or(const Vec3& v, const Vec3& fallback) noexcept {
    const f32 l = glm::length(v);
    return l > 1e-6f ? v / l : fallback;
}

[[nodiscard]] Quat limited(const Quat& q, f32 most, bool& hit) noexcept {
    const Quat p = q.w < 0.0f ? -q : q;
    const Vec3 v(p.x, p.y, p.z);
    const f32 s = glm::length(v);
    const f32 angle = 2.0f * std::atan2(s, p.w);
    if (angle <= most || s < 1e-8f) return p;
    hit = true;
    return glm::angleAxis(most, v / s);
}

} // namespace

std::vector<JointLimit> default_joint_limits(const CharacterRig& rig) {
    std::vector<JointLimit> out;
    const auto at = [&](u32 j) { return Vec3(rig.rest_model()[j][3]); };
    for (const Range& r : kRanges) {
        const std::string joint = r.joint, child = r.child;
        const bool sided = joint.ends_with('_');
        for (const char* side : {"l", "r"}) {
            if (!sided && *side == 'r') break;
            const i32 j = rig.find(sided ? joint + side : joint);
            if (j < 0) continue;
            const u32 ju = static_cast<u32>(j);
            const i32 c = child.empty() ? -1 : rig.find(child.ends_with('_') ? child + side : child);
            const i32 p = rig.parents()[ju];
            const Vec3 up = p >= 0 ? unit_or(at(ju) - at(static_cast<u32>(p)), Vec3(0.0f, 1.0f, 0.0f)) : Vec3(0.0f, 1.0f, 0.0f);
            const Vec3 bone = c >= 0 ? unit_or(at(static_cast<u32>(c)) - at(ju), up) : up;
            const Quat to_joint = glm::inverse(glm::normalize(glm::quat_cast(Mat3(rig.rest_model()[ju]))));
            out.push_back({.joint = ju, .axis = to_joint * bone, .upper = to_joint * up, .hinge = r.hinge, .swing = r.swing_deg * kDeg,
                           .twist = r.twist_deg * kDeg});
        }
    }
    return out;
}

u32 apply_joint_limits(const CharacterRig& rig, std::span<const JointLimit> limits, std::span<JointPose> local) noexcept {
    u32 hits = 0;
    for (const JointLimit& l : limits) {
        const Quat rest = rig.joints()[l.joint].rotation;
        const Quat rel = glm::normalize(glm::inverse(rest) * local[l.joint].rotation);
        const Quat twist = glm::angleAxis(twist_angle(rel, l.axis), l.axis);
        Quat swing = glm::normalize(rel * glm::conjugate(twist)); // rel = swing * twist
        bool hit = false;
        const Quat t = limited(twist, l.twist, hit);
        if (l.hinge) { // the bend between the two bones, not the rotation since the bind pose
            const Vec3 bone = swing * l.axis;
            const f32 bend = std::acos(std::clamp(glm::dot(bone, l.upper), -1.0f, 1.0f));
            const Vec3 about = glm::cross(l.upper, bone);
            if (bend > l.swing && glm::length(about) > 1e-6f) {
                swing = glm::normalize(glm::angleAxis(l.swing - bend, glm::normalize(about)) * swing);
                hit = true;
            }
        } else {
            swing = limited(swing, l.swing, hit);
        }
        if (!hit) continue;
        local[l.joint].rotation = glm::normalize(rest * swing * t);
        ++hits;
    }
    return hits;
}

} // namespace yr::animation
