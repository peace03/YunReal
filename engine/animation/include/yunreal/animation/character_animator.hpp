#pragma once
// Item 202 (Phase D1-a): runtime character pose. Loads a conditioned character (character.json +
// GLB) and evaluates per frame: idle / walk / stop / reach state machine with cross-fades, in-place
// root, stride warping, orientation warping, distance matching (stop), time warping (reach), foot
// IK against a ground probe (two-bone analytic or FABRIK) with pelvis drop and foot alignment, the
// deform-layer twist joints, and the skinning palette. No engine dependency beyond the probe.

#include "yunreal/animation/character_rig.hpp"
#include "yunreal/animation/joint_limits.hpp"
#include "yunreal/animation/locomotion.hpp"
#include "yunreal/animation/ozz_pose.hpp"
#include "yunreal/animation/self_collision.hpp"

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>

namespace yr::animation {

struct CharacterAsset {
    std::string path;     ///< character.json (generic separators)
    GltfRig rig;          ///< deform-layer skeleton, clips, skinned mesh
    CharacterRig crig;
    i32 clip_idle = -1, clip_walk = -1, clip_stop = -1, clip_reach = -1;
    const ClipLocomotion* walk = nullptr;
    const ClipLocomotion* stop = nullptr;
    f32 reach_contact_sec = 0.8f;
};

/// Reads `<name>.character.json` and the GLB it names (same folder).
[[nodiscard]] Result<std::shared_ptr<const CharacterAsset>> load_character_asset(const std::filesystem::path& path);

enum class LocoState : u8 { Idle, Walk, Stop, Reach };
enum class FootIkSolver : u8 { TwoBone, Fabrik };

struct AnimatorInput {
    f32 speed_mps = 0.0f;       ///< gameplay ground speed (path follower)
    f32 travel_yaw = 0.0f;      ///< world yaw of the travel direction (rad, +Z forward = 0)
    f32 facing_yaw = 0.0f;      ///< world yaw of the root (entity)
    bool stopping = false;      ///< decelerating to a stop point
    f32 stop_remaining_m = 0.0f;
    bool reach = false;         ///< start / keep the reach
    f32 time_to_contact = 0.0f; ///< gameplay moment of the reach contact (s from now)
    AnimLod lod{};              ///< URO level: foot_ik / twist / warping switches
    FootIkSolver solver = FootIkSolver::TwoBone;
    bool rigid_twist = false;   ///< comparison: twist joints follow their bone rigidly (plain LBS)
    i32 pose_clip = -1;         ///< >= 0: hold this clip at pose_time (QA poses; no state machine / IK)
    f32 pose_time = 0.0f;
    i32 pose_from_clip = -1;    ///< item 239: >= 0 crossfades pose_from_clip -> pose_clip by pose_blend
    f32 pose_from_time = 0.0f;
    f32 pose_blend = 1.0f;
    /// Item 212: upper-body reach layer weight 0..1 over the current state (needs attach_ozz; the
    /// scalar path ignores it). The reach clip runs from the start while the weight is above 0.
    f32 upper_reach = 0.0f;
    bool joint_limits = false;   ///< Phase J-2b: clamp the pose to anatomical ranges (before IK)
    bool self_collision = false; ///< Phase J-2b: push penetrating arms out of the body (after IK)
};

/// Ground probe in world space: down from `from` at most `max_dist`. Returns hit point and normal.
struct GroundHit {
    Vec3 point{0.0f};
    Vec3 normal{0.0f, 1.0f, 0.0f};
};
using GroundProbe = std::function<std::optional<GroundHit>(const Vec3& from, f32 max_dist)>;

struct AnimatorStats {
    LocoState state = LocoState::Idle;
    f32 clip_time = 0.0f;
    f32 rate = 1.0f;
    f32 stride_scale = 1.0f;
    f32 pelvis_drop_m = 0.0f;
    f32 ik_error_m = 0.0f;     ///< worst foot IK end error of the last update
    f32 lean_yaw = 0.0f;       ///< orientation warping pelvis yaw (rad)
    u32 limited_joints = 0;    ///< Phase J-2b: joints clamped in the last update
    SelfCollisionStats self_collision;
    f32 self_collision_ms = 0.0f;
};

class CharacterAnimator {
public:
    explicit CharacterAnimator(std::shared_ptr<const CharacterAsset> asset);
    /// Advances by dt and rebuilds the palette. `root_world`: entity matrix (ground at y = 0 of
    /// the character space, +Z forward).
    void update(f32 dt, const AnimatorInput& in, const Mat4& root_world, const GroundProbe& probe);
    [[nodiscard]] std::span<const Mat4> palette() const noexcept { return palette_; }
    [[nodiscard]] std::span<const Mat4> model() const noexcept { return model_; }
    [[nodiscard]] const AnimatorStats& stats() const noexcept { return stats_; }
    [[nodiscard]] const CharacterAsset& asset() const noexcept { return *asset_; }
    /// World position of foot joint `i` (desc feet order) after the last update.
    [[nodiscard]] Vec3 foot_world(u32 i, const Mat4& root_world) const noexcept;
    /// Item 212: evaluate sampling / cross-fades / L2M with ozz SoA jobs (built from this asset's
    /// clips in the same order). nullptr = the scalar CharacterRig path (default, unchanged).
    void attach_ozz(std::shared_ptr<const OzzCharacterAnimations> data);
    [[nodiscard]] const OzzPoseEvaluator* ozz() const noexcept { return ozz_.get(); }

private:
    void sample_state(f32 dt, const AnimatorInput& in);
    [[nodiscard]] bool sample_ozz(i32 clip, f32 dt, const AnimatorInput& in);
    void limit_joints(const AnimatorInput& in);
    void push_arms(const AnimatorInput& in, f32 dt);
    void rotate_model(u32 joint, const Quat& delta_model);
    void solve_feet(const AnimatorInput& in, const Mat4& root_world, const GroundProbe& probe, f32 dt);

    std::shared_ptr<const CharacterAsset> asset_;
    std::vector<JointPose> local_, scratch_, fade_from_;
    std::vector<Mat4> model_, palette_;
    LocoState state_ = LocoState::Idle;
    f32 time_ = 0.0f;
    f32 fade_ = 1.0f;          ///< 0 -> 1 cross-fade from fade_from_
    f32 stop_start_ = 0.0f;    ///< stop clip distance where the stop began
    f32 pelvis_drop_ = 0.0f;
    std::array<f32, 2> ground_off_{0.0f, 0.0f};
    bool first_ = true;
    AnimatorStats stats_;
    std::unique_ptr<OzzPoseEvaluator> ozz_;
    OzzMask upper_mask_, lower_mask_;
    f32 upper_time_ = 0.0f;
    std::vector<JointLimit> limits_;                ///< Phase J-2b, built on first use
    std::unique_ptr<SelfCollision> self_collision_; ///< Phase J-2b, fitted on first use
    SelfCollisionState push_;
};

} // namespace yr::animation
