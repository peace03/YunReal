#pragma once

#include "yunreal/animation/skin_weight_edit.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace yr::animation {

inline constexpr usize kMaxRigQaJointList = 256;               ///< RigQaOptions::joints
inline constexpr usize kMaxRigQaWork = usize{1} << 27;          ///< vertices x stress poses

/// Extreme-pose stress test of a skinned mesh. Every stressed joint is bent by +-bend_deg about two
/// axes perpendicular to its bone and twisted by twist_deg about the bone, one joint at a time,
/// in memory (the subtree rotates rigidly about the joint's bind position; LBS of that palette).
struct RigQaOptions {
    std::vector<f32> bend_deg{90.0f, 120.0f};
    f32 twist_deg = 90.0f;
    std::vector<std::string> joints; ///< joints to stress; empty = every non-root joint whose subtree is weighted
    /// candy_wrapper: area-weighted squared-radius loss of the limb cross-section around the twisted
    /// joint (axial +-3 bone radii, radial 1.5 radii; see rig_qa.cpp twist_window). A linear
    /// blend over +-1.5 radii loses about 0.2-0.27 at 90 degrees; a blend spread over the whole
    /// bone about 0.5.
    f32 twist_volume_loss_limit = 0.35f;
    /// limb_drag: displacement of foreign vertices (other branches) as a fraction of model height.
    f32 drag_limit_ratio = 0.01f;
    /// Parent-dominated vertices within near_scale * (bone radius + parent radius) of the joint
    /// belong to the joint region (they may follow the bend).
    f32 near_scale = 1.25f;
    /// weight_spike: |displacement - neighbour mean| / mean edge length, for vertices whose weights
    /// also differ from the neighbour mean by more than spike_weight_jump.
    f32 spike_limit = 1.0f;
    f32 spike_weight_jump = 0.3f;
    f32 min_weight = 0.01f;
    bool check_twist = true;
    bool check_drag = true;
    bool check_spike = true;
};

struct RigQaIssue {
    std::string kind;   ///< "candy_wrapper" | "limb_drag" | "weight_spike"
    std::string joint;  ///< stressed joint (weight_spike: the bone with the weight jump)
    std::string pose;   ///< e.g. "twist+90", "bend_a-120"
    f64 value = 0.0;    ///< loss ratio | displacement m | spike ratio
    f64 limit = 0.0;
    u32 vertex = 0;     ///< worst vertex
    u32 vertex_count = 0;
    std::string other_bone; ///< limb_drag: dominant bone of the worst dragged vertex
    std::array<f32, 3> position{0.0f, 0.0f, 0.0f}; ///< worst vertex, bind space
};

struct RigQaJointStat {
    std::string joint;
    f32 radius = 0.0f;       ///< median distance of its dominated vertices to the bone axis
    f32 near_radius = 0.0f;
    f64 twist_volume_loss = 0.0;
    f64 max_drag_m = 0.0;
};

struct RigQaReport {
    bool passed = true;
    u32 joint_count = 0;
    u32 vertex_count = 0;
    u32 stressed_joints = 0;
    u32 poses = 0;
    f32 model_height = 0.0f;
    f64 max_twist_volume_loss = 0.0;
    f64 max_drag_m = 0.0;
    f64 max_spike = 0.0;
    std::vector<RigQaIssue> issues; ///< worst first within each kind: candy_wrapper, limb_drag, weight_spike
    std::vector<RigQaJointStat> joints;
    std::vector<std::string> notes;
    /// Weight edits that address the issues (apply with apply_skin_weight_edits, then re-check).
    std::vector<SkinWeightEditOp> suggested_edits;
};

/// Pure analysis: nothing is written. `inverse_bind` empty = rest pose from the joint TRS.
[[nodiscard]] Result<RigQaReport> analyze_rig(std::span<const JointDesc> joints, std::span<const Mat4> inverse_bind,
                                              const SkinnedMeshData& mesh, const RigQaOptions& options = {});

/// Skinning palette (model * inverse bind) of one stress pose of `joint`: `pose` is a
/// RigQaIssue::pose name ("twist+90", "bend_a-120", "bend_b+90", ...). Bend axes: a =
/// normalize(cross(bone, ref)) with ref = +Z (or +X when the bone is within ~25 degrees of Z),
/// b = cross(bone, a); the bone points from the joint to its main child.
[[nodiscard]] Result<std::vector<Mat4>> rig_stress_palette(std::span<const JointDesc> joints,
                                                           std::span<const Mat4> inverse_bind,
                                                           const SkinnedMeshData& mesh, std::string_view joint,
                                                           std::string_view pose);

/// Joins several skinned meshes of one skin into one (index offsets), for rig QA and edits.
[[nodiscard]] Result<SkinnedMeshData> merge_skinned_meshes(std::span<const SkinnedMeshData> meshes);

} // namespace yr::animation
