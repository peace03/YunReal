#pragma once

// Humanoid auto rig internals: the body frame (symmetry plane, facing), centre-line paths to the
// five extremities (auto_rig.cpp) and the joint placement on those paths (auto_rig_joints.cpp).

#include "rig_voxel.hpp"

#include "yunreal/animation/auto_rig.hpp"

#include <array>
#include <string>
#include <vector>

namespace yr::animation::rig_detail {

/// Body frame: s = signed distance to the symmetry plane (+ = character left), f = forward
/// coordinate, y = up (model Y).
struct BodyFrame {
    Vec3 lateral{1.0f, 0.0f, 0.0f};
    Vec3 forward{0.0f, 0.0f, 1.0f};
    f32 offset = 0.0f;
    f32 score = 0.0f;

    [[nodiscard]] f32 s(const Vec3& p) const noexcept { return glm::dot(p, lateral) - offset; }
    [[nodiscard]] f32 f(const Vec3& p) const noexcept { return glm::dot(p, forward); }
    [[nodiscard]] Vec3 mirror(const Vec3& p) const noexcept { return p - 2.0f * s(p) * lateral; }
    [[nodiscard]] Vec3 on_plane(const Vec3& p) const noexcept { return p - s(p) * lateral; }
};

/// Smoothed voxel centre line from an extremity (index 0 = tip) to the torso seed.
struct CenterPath {
    std::vector<Vec3> points;
    std::vector<f32> radius; ///< interior distance at each point (smoothed)
};

enum Extremity : u32 { kHeadTip = 0, kHandL, kHandR, kFootL, kFootR, kExtremityCount };

struct BodyScan {
    VoxelGrid grid;
    std::vector<f32> dbf; ///< interior distance per solid id
    BodyFrame frame;
    f32 floor = 0.0f;
    f32 height = 0.0f;
    Vec3 seed{0.0f};
    std::array<CenterPath, kExtremityCount> paths;
    std::vector<std::string> notes;
};

/// Role index helpers (kHumanoidRoles order).
enum Role : u32 {
    kPelvis = 0, kSpine, kChest, kNeck, kHead,
    kThighL, kShinL, kFootJL, kToeL, kThighR, kShinR, kFootJR, kToeR,
    kUpperArmL, kForeArmL, kHandJL, kUpperArmR, kForeArmR, kHandJR, kRoleCount
};

/// Joint positions and bone tails in role order.
struct HumanoidJoints {
    std::array<Vec3, kRoleCount> pos{};
    std::array<Vec3, kRoleCount> tail{};
};

/// Point where the path first reaches height y walking from the tip (interpolated); the nearest
/// point in height when it never does.
[[nodiscard]] Vec3 path_at_height(const CenterPath& path, f32 y);
/// Path parameter (point index + fraction) nearest to p.
[[nodiscard]] f32 path_param_nearest(const CenterPath& path, const Vec3& p);
/// Point at `t` (index + fraction).
[[nodiscard]] Vec3 path_point(const CenterPath& path, f32 t);
/// Walking from parameter `from` towards the tip (decreasing index), the point where the arc
/// length reaches `share` of the arc from `from` to the tip.
[[nodiscard]] Vec3 path_arc_towards_tip(const CenterPath& path, f32 from, f32 share);

/// Places every role joint on the scan's centre lines (before symmetrization and landmarks).
[[nodiscard]] HumanoidJoints estimate_joints(BodyScan& scan);

/// Recomputes the derived joints (pelvis, knees, toes, elbows, wrists, spine, chest) from the
/// primary ones, except the roles flagged in `fixed`.
void derive_joints(const BodyScan& scan, HumanoidJoints& j, const std::array<bool, kRoleCount>& fixed);

/// Builds the scan: voxels, frame, seed and the five extremity centre lines.
[[nodiscard]] Result<BodyScan> scan_body(std::span<const Vec3> positions, std::span<const u32> indices,
                                         const AutoRigOptions& options);

} // namespace yr::animation::rig_detail
