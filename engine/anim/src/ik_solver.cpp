#include "yunreal/anim/ik_solver.hpp"
#include "anim_internal.hpp"

#include <ozz/animation/runtime/ik_aim_job.h>
#include <ozz/animation/runtime/ik_two_bone_job.h>

#include <algorithm>
#include <cmath>

namespace yr::anim {

namespace oa = ozz::animation;
namespace om = ozz::math;

namespace {

[[nodiscard]] Vec3 normalize_or(Vec3 v, Vec3 fallback) noexcept {
    const f32 len = glm::length(v);
    return (std::isfinite(len) && len > 1e-6f) ? (v / len) : fallback;
}

[[nodiscard]] bool is_finite_vec3(Vec3 v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

[[nodiscard]] bool is_finite_quat(Quat q) noexcept {
    return std::isfinite(q.w) && std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z);
}

[[nodiscard]] Vec3 resolve_mid_axis(const TwoBoneIkRequest& req, std::span<const Mat4> model) noexcept {
    if (glm::length(req.mid_axis_local) > 0.5f) {
        return normalize_or(req.mid_axis_local, Vec3(0.0f, 0.0f, 1.0f));
    }
    const Vec3 p_start(model[static_cast<usize>(req.start_joint)][3]);
    const Vec3 p_mid(model[static_cast<usize>(req.mid_joint)][3]);
    const Vec3 p_end(model[static_cast<usize>(req.end_joint)][3]);
    const Vec3 u = normalize_or(p_end - p_start, Vec3(0.0f, -1.0f, 0.0f));
    Vec3 bend = p_mid - (p_start + u * glm::dot(p_mid - p_start, u));
    if (glm::length(bend) < 1e-4f) {
        bend = req.pole_vector_model;
    }
    const Vec3 axis_model = normalize_or(glm::cross(u, bend), Vec3(1.0f, 0.0f, 0.0f));
    const Mat3 mid_rot_inv = glm::transpose(Mat3(model[static_cast<usize>(req.mid_joint)]));
    return normalize_or(mid_rot_inv * axis_model, Vec3(1.0f, 0.0f, 0.0f));
}

} // namespace

namespace detail {

Result<IkSolveStatus> solve_two_bone_ik_scratch(const AnimLibrary& library,
                                                const TwoBoneIkRequest& req,
                                                std::span<animation::JointPose> io_local,
                                                std::span<Mat4> io_model,
                                                std::vector<om::SoaTransform>& scratch_soa,
                                                std::vector<om::Float4x4>& scratch_models) {
    IkSolveStatus status{.name = req.name, .enabled = req.enabled};
    if (!req.enabled || req.weight <= 0.0f) return status;

    const auto& lib = library.impl();
    const u32 n = library.joint_count();
    if (req.start_joint < 0 || req.mid_joint < 0 || req.end_joint < 0 ||
        static_cast<u32>(req.start_joint) >= n || static_cast<u32>(req.mid_joint) >= n ||
        static_cast<u32>(req.end_joint) >= n) {
        return make_error(ErrorCode::InvalidArgument, "TwoBoneIK: invalid joint index.", req.name);
    }
    if (io_local.size() < n || io_model.size() < n) {
        return make_error(ErrorCode::InvalidArgument, "TwoBoneIK: pose/model buffer too small.", req.name);
    }
    if (!is_finite_vec3(req.target_model) || !is_finite_vec3(req.pole_vector_model)) {
        return make_error(ErrorCode::InvalidArgument, "TwoBoneIK: non-finite target or pole vector.", req.name);
    }

    const Vec3 mid_axis = resolve_mid_axis(req, io_model);
    const Vec3 pole = normalize_or(req.pole_vector_model, Vec3(0.0f, 0.0f, 1.0f));
    const om::Float4x4 m_start = to_ozz_mat4(io_model[static_cast<usize>(req.start_joint)]);
    const om::Float4x4 m_mid = to_ozz_mat4(io_model[static_cast<usize>(req.mid_joint)]);
    const om::Float4x4 m_end = to_ozz_mat4(io_model[static_cast<usize>(req.end_joint)]);

    om::SimdQuaternion start_corr = om::SimdQuaternion::identity();
    om::SimdQuaternion mid_corr = om::SimdQuaternion::identity();
    bool reached = false;

    oa::IKTwoBoneJob job;
    job.target = om::simd_float4::Load3PtrU(&req.target_model.x);
    job.mid_axis = om::simd_float4::Load3PtrU(&mid_axis.x);
    job.pole_vector = om::simd_float4::Load3PtrU(&pole.x);
    job.twist_angle = req.twist_angle;
    job.soften = std::clamp(req.soften, 0.0f, 1.0f);
    job.weight = std::clamp(req.weight, 0.0f, 1.0f);
    job.start_joint = &m_start;
    job.mid_joint = &m_mid;
    job.end_joint = &m_end;
    job.start_joint_correction = &start_corr;
    job.mid_joint_correction = &mid_corr;
    job.reached = &reached;

    if (!job.Run()) {
        return make_error(ErrorCode::InvalidArgument, "ozz IKTwoBoneJob failed.", req.name);
    }

    const Quat q_start_c = to_glm_quat(start_corr);
    const Quat q_mid_c = to_glm_quat(mid_corr);
    if (!is_finite_quat(q_start_c) || !is_finite_quat(q_mid_c)) {
        return make_error(ErrorCode::InvalidArgument, "ozz IKTwoBoneJob produced non-finite quaternion.", req.name);
    }

    io_local[static_cast<usize>(req.start_joint)].rotation =
        normalize_quat_safe(io_local[static_cast<usize>(req.start_joint)].rotation * q_start_c);
    io_local[static_cast<usize>(req.mid_joint)].rotation =
        normalize_quat_safe(io_local[static_cast<usize>(req.mid_joint)].rotation * q_mid_c);

    if (scratch_soa.size() < library.soa_count()) scratch_soa.resize(library.soa_count());
    if (scratch_models.size() < n) scratch_models.resize(n);
    poses_to_soa(lib, io_local, scratch_soa);
    if (auto r = run_local_to_model(lib, scratch_soa, scratch_models, io_model); !r) {
        return std::unexpected(r.error());
    }

    const Vec3 solved_end(io_model[static_cast<usize>(req.end_joint)][3]);
    status.reached = reached;
    status.error_m = glm::length(solved_end - req.target_model);
    return status;
}

Result<IkSolveStatus> solve_aim_ik_scratch(const AnimLibrary& library,
                                           const AimIkRequest& req,
                                           std::span<animation::JointPose> io_local,
                                           std::span<Mat4> io_model,
                                           std::vector<om::SoaTransform>& scratch_soa,
                                           std::vector<om::Float4x4>& scratch_models) {
    IkSolveStatus status{.name = req.name, .enabled = req.enabled};
    if (!req.enabled || req.weight <= 0.0f || req.chain.empty()) return status;

    const auto& lib = library.impl();
    const u32 n = library.joint_count();
    if (io_local.size() < n || io_model.size() < n) {
        return make_error(ErrorCode::InvalidArgument, "AimIK: pose/model buffer too small.", req.name);
    }
    if (!is_finite_vec3(req.target_model) || !is_finite_vec3(req.pole_vector_model)) {
        return make_error(ErrorCode::InvalidArgument, "AimIK: non-finite target or pole vector.", req.name);
    }

    const Vec3 fwd = normalize_or(req.forward_local, Vec3(0.0f, 0.0f, 1.0f));
    const Vec3 up = normalize_or(req.up_local, Vec3(0.0f, 1.0f, 0.0f));
    const Vec3 pole = normalize_or(req.pole_vector_model, Vec3(0.0f, 1.0f, 0.0f));

    if (scratch_soa.size() < library.soa_count()) scratch_soa.resize(library.soa_count());
    if (scratch_models.size() < n) scratch_models.resize(n);
    bool last_reached = false;
    i32 last_joint = -1;

    for (const AimIkChainJoint& link : req.chain) {
        if (link.joint < 0 || static_cast<u32>(link.joint) >= n) {
            return make_error(ErrorCode::InvalidArgument, "AimIK: invalid joint index.", req.name);
        }
        const f32 w = std::clamp(req.weight * link.weight, 0.0f, 1.0f);
        if (w <= 0.0f) continue;

        const om::Float4x4 m_joint = to_ozz_mat4(io_model[static_cast<usize>(link.joint)]);
        om::SimdQuaternion corr = om::SimdQuaternion::identity();
        bool reached = false;

        oa::IKAimJob job;
        job.target = om::simd_float4::Load3PtrU(&req.target_model.x);
        job.forward = om::simd_float4::Load3PtrU(&fwd.x);
        job.up = om::simd_float4::Load3PtrU(&up.x);
        job.offset = om::simd_float4::Load3PtrU(&req.offset_local.x);
        job.pole_vector = om::simd_float4::Load3PtrU(&pole.x);
        job.twist_angle = req.twist_angle;
        job.weight = w;
        job.joint = &m_joint;
        job.joint_correction = &corr;
        job.reached = &reached;

        if (!job.Run()) {
            return make_error(ErrorCode::InvalidArgument, "ozz IKAimJob failed.", req.name);
        }

        const Quat q_c = to_glm_quat(corr);
        if (!is_finite_quat(q_c)) {
            return make_error(ErrorCode::InvalidArgument, "ozz IKAimJob produced non-finite quaternion.", req.name);
        }
        io_local[static_cast<usize>(link.joint)].rotation =
            normalize_quat_safe(io_local[static_cast<usize>(link.joint)].rotation * q_c);

        poses_to_soa(lib, io_local, scratch_soa);
        if (auto r = run_local_to_model(lib, scratch_soa, scratch_models, io_model); !r) {
            return std::unexpected(r.error());
        }
        last_reached = reached;
        last_joint = link.joint;
    }

    status.reached = last_reached;
    if (last_joint >= 0) {
        const Mat4& jm = io_model[static_cast<usize>(last_joint)];
        const Vec3 origin = Vec3(jm * Vec4(req.offset_local, 1.0f));
        const Vec3 dir_aim = normalize_or(Mat3(jm) * fwd, fwd);
        const Vec3 dir_tgt = normalize_or(req.target_model - origin, dir_aim);
        const f32 d = std::clamp(glm::dot(dir_aim, dir_tgt), -1.0f, 1.0f);
        status.aim_angle_deg = glm::degrees(std::acos(d));
    }
    return status;
}

} // namespace detail

Result<IkSolveStatus> solve_ozz_two_bone_ik(const AnimLibrary& library,
                                            const TwoBoneIkRequest& req,
                                            std::span<animation::JointPose> io_local,
                                            std::span<Mat4> io_model) {
    std::vector<om::SoaTransform> soa(library.soa_count());
    std::vector<om::Float4x4> models(library.joint_count());
    return detail::solve_two_bone_ik_scratch(library, req, io_local, io_model, soa, models);
}

Result<IkSolveStatus> solve_ozz_aim_ik(const AnimLibrary& library,
                                       const AimIkRequest& req,
                                       std::span<animation::JointPose> io_local,
                                       std::span<Mat4> io_model) {
    std::vector<om::SoaTransform> soa(library.soa_count());
    std::vector<om::Float4x4> models(library.joint_count());
    return detail::solve_aim_ik_scratch(library, req, io_local, io_model, soa, models);
}

} // namespace yr::anim
