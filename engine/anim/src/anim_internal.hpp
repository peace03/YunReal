#pragma once

// Private ozz-animation v0.17 structures and SIMD/GLM helpers for engine/anim.
// Never included by public headers.

#include "yunreal/anim/anim_asset.hpp"
#include "yunreal/anim/ik_solver.hpp"
#include "yunreal/animation/animation_system.hpp"

#include <ozz/animation/runtime/animation.h>
#include <ozz/animation/runtime/local_to_model_job.h>
#include <ozz/animation/runtime/skeleton.h>
#include <ozz/animation/runtime/track.h>
#include <ozz/base/maths/simd_math.h>
#include <ozz/base/maths/simd_quaternion.h>
#include <ozz/base/maths/soa_transform.h>
#include <ozz/base/maths/transform.h>
#include <ozz/base/memory/unique_ptr.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <unordered_map>
#include <vector>

namespace yr::anim {

struct BuiltNotifyTrack {
    NotifyWindowDesc desc;
    ozz::unique_ptr<ozz::animation::FloatTrack> track;
    u64 bytes = 0;
};

struct BuiltClip {
    AnimClipInfo info;
    ozz::unique_ptr<ozz::animation::Animation> animation;
    ozz::unique_ptr<ozz::animation::Animation> additive_animation;
    ozz::unique_ptr<ozz::animation::Float3Track> motion_pos;
    ozz::unique_ptr<ozz::animation::QuaternionTrack> motion_rot;
    std::vector<BuiltNotifyTrack> notifies;
};

struct AnimLibrary::Impl {
    ozz::unique_ptr<ozz::animation::Skeleton> skeleton;
    std::vector<i32> to_ozz;   ///< user/rig joint index -> ozz depth-first index
    std::vector<i32> from_ozz; ///< ozz depth-first index -> user/rig joint index
    std::vector<i32> parents;  ///< user/rig joint order parent indices
    std::vector<std::string> joint_names;
    std::unordered_map<std::string, i32> joint_lookup;
    std::unordered_map<std::string, i32> clip_lookup;
    std::vector<Mat4> rest_model;   ///< model-space rest pose via ozz v0.17 GetRestPoseModelSpace
    std::vector<Mat4> inverse_bind; ///< rig order
    std::vector<BuiltClip> clips;
    std::vector<AnimClipInfo> clip_infos;
    AnimBuildOptions options;
    u64 skeleton_bytes = 0;
};

namespace detail {

[[nodiscard]] inline Quat normalize_quat_safe(const Quat& q) noexcept {
    const f32 l2 = q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z;
    if (!std::isfinite(l2) || l2 < 1e-12f) return Quat(1.0f, 0.0f, 0.0f, 0.0f);
    return q * (1.0f / std::sqrt(l2));
}

[[nodiscard]] inline ozz::math::Transform to_ozz_transform(const animation::JointPose& p) noexcept {
    ozz::math::Transform t;
    t.translation = {p.translation.x, p.translation.y, p.translation.z};
    const Quat q = normalize_quat_safe(p.rotation);
    t.rotation = {q.x, q.y, q.z, q.w};
    t.scale = {p.scale.x, p.scale.y, p.scale.z};
    return t;
}

[[nodiscard]] inline Mat4 to_glm_mat4(const ozz::math::Float4x4& m) noexcept {
    Mat4 out(1.0f);
    for (int c = 0; c < 4; ++c) {
        ozz::math::StorePtrU(m.cols[c], &out[c][0]);
    }
    return out;
}

[[nodiscard]] inline ozz::math::Float4x4 to_ozz_mat4(const Mat4& m) noexcept {
    ozz::math::Float4x4 out;
    for (int c = 0; c < 4; ++c) {
        out.cols[c] = ozz::math::simd_float4::LoadPtrU(&m[c][0]);
    }
    return out;
}

[[nodiscard]] inline Quat to_glm_quat(const ozz::math::SimdQuaternion& q) noexcept {
    alignas(16) float v[4];
    ozz::math::StorePtr(q.xyzw, v);
    return normalize_quat_safe(Quat(v[3], v[0], v[1], v[2]));
}

inline void poses_to_soa(const AnimLibrary::Impl& lib,
                         std::span<const animation::JointPose> local,
                         std::vector<ozz::math::SoaTransform>& out) noexcept {
    const usize n = lib.from_ozz.size();
    for (usize s = 0; s < out.size(); ++s) {
        std::array<ozz::math::Transform, 4> t{};
        for (usize l = 0; l < 4; ++l) {
            const usize oz = s * 4u + l;
            if (oz < n) {
                const usize rj = static_cast<usize>(lib.from_ozz[oz]);
                t[l] = rj < local.size() ? to_ozz_transform(local[rj]) : ozz::math::Transform::identity();
            } else {
                t[l] = ozz::math::Transform::identity();
            }
        }
        auto& o = out[s];
        o.translation = {
            ozz::math::simd_float4::Load(t[0].translation.x, t[1].translation.x, t[2].translation.x, t[3].translation.x),
            ozz::math::simd_float4::Load(t[0].translation.y, t[1].translation.y, t[2].translation.y, t[3].translation.y),
            ozz::math::simd_float4::Load(t[0].translation.z, t[1].translation.z, t[2].translation.z, t[3].translation.z),
        };
        o.rotation = {
            ozz::math::simd_float4::Load(t[0].rotation.x, t[1].rotation.x, t[2].rotation.x, t[3].rotation.x),
            ozz::math::simd_float4::Load(t[0].rotation.y, t[1].rotation.y, t[2].rotation.y, t[3].rotation.y),
            ozz::math::simd_float4::Load(t[0].rotation.z, t[1].rotation.z, t[2].rotation.z, t[3].rotation.z),
            ozz::math::simd_float4::Load(t[0].rotation.w, t[1].rotation.w, t[2].rotation.w, t[3].rotation.w),
        };
        o.scale = {
            ozz::math::simd_float4::Load(t[0].scale.x, t[1].scale.x, t[2].scale.x, t[3].scale.x),
            ozz::math::simd_float4::Load(t[0].scale.y, t[1].scale.y, t[2].scale.y, t[3].scale.y),
            ozz::math::simd_float4::Load(t[0].scale.z, t[1].scale.z, t[2].scale.z, t[3].scale.z),
        };
    }
}

inline void soa_to_poses(const AnimLibrary::Impl& lib,
                         std::span<const ozz::math::SoaTransform> soa,
                         std::span<animation::JointPose> out) noexcept {
    const usize n = lib.from_ozz.size();
    for (usize s = 0; s < soa.size(); ++s) {
        const auto& b = soa[s];
        alignas(16) float tx[4], ty[4], tz[4], rx[4], ry[4], rz[4], rw[4], sx[4], sy[4], sz[4];
        ozz::math::StorePtr(b.translation.x, tx);
        ozz::math::StorePtr(b.translation.y, ty);
        ozz::math::StorePtr(b.translation.z, tz);
        ozz::math::StorePtr(b.rotation.x, rx);
        ozz::math::StorePtr(b.rotation.y, ry);
        ozz::math::StorePtr(b.rotation.z, rz);
        ozz::math::StorePtr(b.rotation.w, rw);
        ozz::math::StorePtr(b.scale.x, sx);
        ozz::math::StorePtr(b.scale.y, sy);
        ozz::math::StorePtr(b.scale.z, sz);
        for (usize l = 0; l < 4; ++l) {
            const usize oz = s * 4u + l;
            if (oz >= n) break;
            const usize rj = static_cast<usize>(lib.from_ozz[oz]);
            if (rj < out.size()) {
                out[rj] = {Vec3(tx[l], ty[l], tz[l]),
                           normalize_quat_safe(Quat(rw[l], rx[l], ry[l], rz[l])),
                           Vec3(sx[l], sy[l], sz[l])};
            }
        }
    }
}

[[nodiscard]] inline Result<void> run_local_to_model(const AnimLibrary::Impl& lib,
                                                     std::span<const ozz::math::SoaTransform> soa,
                                                     std::vector<ozz::math::Float4x4>& ozz_models,
                                                     std::span<Mat4> out_model) {
    ozz::animation::LocalToModelJob job;
    job.skeleton = lib.skeleton.get();
    job.input = {soa.data(), soa.size()};
    job.output = ozz::make_span(ozz_models);
    if (!job.Run()) {
        return make_error(ErrorCode::InvalidArgument, "ozz LocalToModelJob failed.");
    }
    const usize n = (std::min)(out_model.size(), lib.to_ozz.size());
    for (usize j = 0; j < n; ++j) {
        out_model[j] = to_glm_mat4(ozz_models[static_cast<usize>(lib.to_ozz[j])]);
    }
    return {};
}

/// Scratch-backed IK helpers (zero heap allocations in AnimGraphInstance::evaluate).
[[nodiscard]] Result<IkSolveStatus> solve_two_bone_ik_scratch(const AnimLibrary& library,
                                                              const TwoBoneIkRequest& req,
                                                              std::span<animation::JointPose> io_local,
                                                              std::span<Mat4> io_model,
                                                              std::vector<ozz::math::SoaTransform>& scratch_soa,
                                                              std::vector<ozz::math::Float4x4>& scratch_models);

[[nodiscard]] Result<IkSolveStatus> solve_aim_ik_scratch(const AnimLibrary& library,
                                                         const AimIkRequest& req,
                                                         std::span<animation::JointPose> io_local,
                                                         std::span<Mat4> io_model,
                                                         std::vector<ozz::math::SoaTransform>& scratch_soa,
                                                         std::vector<ozz::math::Float4x4>& scratch_models);

} // namespace detail

} // namespace yr::anim
