#pragma once

#include "yunreal/core/handle.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/world.hpp"

#include <memory>
#include <span>
#include <string>
#include <vector>

namespace yr::animation {

struct SkeletonTag;
struct ClipTag;
using SkeletonHandle = Handle<SkeletonTag>;
using ClipHandle = Handle<ClipTag>;

struct JointDesc {
    std::string name;
    i32 parent = -1; // -1 = root
    Vec3 translation{0.0f};
    Quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    Vec3 scale{1.0f};
};

struct SkeletonDesc {
    std::vector<JointDesc> joints;     // parents must precede children
    std::vector<Mat4> inverse_bind;    // empty = identity for every joint
};

/// glTF skin data (node hierarchy + inverse bind matrices) prior to skeleton conversion.
struct GltfSkinDesc {
    std::vector<JointDesc> joints;
    std::vector<Mat4> inverse_bind_matrices;
};

struct KeyframeVec3 {
    f32 time = 0.0f;
    Vec3 value{0.0f};
};

struct KeyframeQuat {
    f32 time = 0.0f;
    Quat value{1.0f, 0.0f, 0.0f, 0.0f};
};

struct JointTrack {
    std::vector<KeyframeVec3> translations;
    std::vector<KeyframeQuat> rotations;
    std::vector<KeyframeVec3> scales;
};

struct ClipDesc {
    std::string name;
    f32 duration_sec = 1.0f;
    std::vector<JointTrack> tracks; // one per skeleton joint
};

/// Local (parent-space) transform of one joint.
struct JointPose {
    Vec3 translation{0.0f};
    Quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    Vec3 scale{1.0f};
};

/// One sampled pose in skeleton desc joint order: local transforms and model-space matrices.
struct PoseSample {
    std::vector<JointPose> local;
    std::vector<Mat4> model;
};

struct BlendLayer {
    ClipHandle clip{};
    f32 time_sec = 0.0f;
    f32 weight = 1.0f;
};

/// ozz-animation backed runtime (ozz types are hidden behind Impl).
class AnimationSystem {
public:
    AnimationSystem();
    ~AnimationSystem();

    AnimationSystem(const AnimationSystem&) = delete;
    AnimationSystem& operator=(const AnimationSystem&) = delete;
    AnimationSystem(AnimationSystem&&) noexcept;
    AnimationSystem& operator=(AnimationSystem&&) noexcept;

    [[nodiscard]] Result<SkeletonHandle> build_skeleton(const SkeletonDesc& desc);
    [[nodiscard]] Result<SkeletonHandle> build_skeleton_from_gltf(const GltfSkinDesc& skin);
    [[nodiscard]] Result<ClipHandle> build_clip(SkeletonHandle skeleton, const ClipDesc& desc);

    /// Runs SamplingJob -> BlendingJob -> LocalToModelJob and returns the skinning palette
    /// (model * inverse_bind), one Mat4 per joint.
    [[nodiscard]] Result<std::vector<Mat4>> evaluate(SkeletonHandle skeleton,
                                                     std::span<const BlendLayer> layers) const;

    /// Samples one clip at `time_sec` (clamped to the clip) and returns local and model transforms
    /// (no inverse bind). Motion QA reads poses through this.
    [[nodiscard]] Result<PoseSample> sample_pose(SkeletonHandle skeleton, ClipHandle clip, f32 time_sec) const;

    /// Advances ECS AnimationPlayer components by dt.
    [[nodiscard]] Result<void> sync_from_ecs(ecs::World& world, f32 dt);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::animation
