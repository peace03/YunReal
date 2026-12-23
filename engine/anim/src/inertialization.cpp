#include "yunreal/anim/inertialization.hpp"

#include <algorithm>
#include <cmath>

namespace yr::anim {

namespace {

constexpr f32 kEps = 1e-6f;
constexpr f32 kPi = 3.14159265359f;

[[nodiscard]] Quat normalize_safe(const Quat& q) noexcept {
    const f32 l2 = q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z;
    if (!std::isfinite(l2) || l2 < 1e-12f) return Quat(1.0f, 0.0f, 0.0f, 0.0f);
    return q * (1.0f / std::sqrt(l2));
}

/// Shortest-arc quaternion difference q_diff = q_from * inverse(q_to) with w >= 0.
[[nodiscard]] Quat shortest_delta(const Quat& from, const Quat& to) noexcept {
    Quat d = normalize_safe(from) * glm::conjugate(normalize_safe(to));
    if (d.w < 0.0f) d = -d;
    return normalize_safe(d);
}

/// Decomposes a unit shortest-arc quaternion (w >= 0) into unit axis and angle in [0, pi].
void quat_to_axis_angle(const Quat& q, Vec3& out_axis, f32& out_angle) noexcept {
    const Vec3 v(q.x, q.y, q.z);
    const f32 sin_half = glm::length(v);
    if (sin_half < kEps) {
        out_axis = Vec3(0.0f, 1.0f, 0.0f);
        out_angle = 0.0f;
        return;
    }
    out_axis = v / sin_half;
    out_angle = 2.0f * std::atan2(sin_half, std::clamp(q.w, -1.0f, 1.0f));
}

} // namespace

Inertializer::Inertializer(u32 joint_count) { resize(joint_count); }

void Inertializer::resize(u32 joint_count) {
    joints_.assign(joint_count, JointState{});
    reset();
}

void Inertializer::reset() noexcept {
    elapsed_ = 0.0f;
    duration_ = 0.0f;
    active_ = false;
}

void Inertializer::init_quintic(ScalarQuintic& q, f32 x0, f32 v0, f32 duration) noexcept {
    q = {};
    if (std::abs(x0) < 1e-7f && std::abs(v0) < 1e-7f) return;
    if (!(duration > 1e-5f)) return;

    // Bollo (2017) quintic inertialization:
    // If initial velocity pushes away from zero (same sign as x0), clamp v0 to 0 to avoid
    // amplifying the offset; if it moves toward zero too fast, shorten t1 to prevent overshoot.
    if (x0 * v0 > 0.0f) {
        v0 = 0.0f;
    }
    f32 t1 = duration;
    if (std::abs(v0) > 1e-7f && x0 * v0 < 0.0f) {
        t1 = (std::min)(t1, -5.0f * x0 / v0);
    }
    if (t1 < 1e-5f) return;

    // Choose initial acceleration a0 to ensure monotonic decay without crossing zero early.
    const f32 a0 = (-8.0f * v0 * t1 - 20.0f * x0) / (t1 * t1);
    const f32 t2 = t1 * t1;
    const f32 t3 = t2 * t1;
    const f32 t4 = t2 * t2;
    const f32 t5 = t4 * t1;

    q.x0 = x0;
    q.v0 = v0;
    q.a0 = a0;
    q.A = -(a0 * t2 + 6.0f * v0 * t1 + 12.0f * x0) / (2.0f * t5);
    q.B = (3.0f * a0 * t2 + 16.0f * v0 * t1 + 30.0f * x0) / (2.0f * t4);
    q.C = -(3.0f * a0 * t2 + 12.0f * v0 * t1 + 20.0f * x0) / (2.0f * t3);
    q.t1 = t1;
}

f32 Inertializer::eval_quintic(const ScalarQuintic& q, f32 t) noexcept {
    if (q.t1 <= 0.0f || t >= q.t1) return 0.0f;
    if (t <= 0.0f) return q.x0;
    const f32 t2 = t * t;
    const f32 t3 = t2 * t;
    const f32 t4 = t2 * t2;
    const f32 t5 = t4 * t;
    return q.A * t5 + q.B * t4 + q.C * t3 + 0.5f * q.a0 * t2 + q.v0 * t + q.x0;
}

void Inertializer::step_spring(f32& x, f32& v, f32 halflife, f32 dt) noexcept {
    // Exact analytical critically damped spring damper (ln(2) * 2 / halflife).
    const f32 y = (4.0f * 0.69314718f) / (std::max)(halflife, 1e-4f);
    const f32 j0 = x;
    const f32 j1 = v + j0 * y;
    const f32 e = std::exp(-y * dt);
    x = e * (j0 + j1 * dt);
    v = e * (v - j1 * y * dt);
}

void Inertializer::begin_transition(std::span<const animation::JointPose> prev,
                                    std::span<const animation::JointPose> prev_prev,
                                    f32 prev_dt,
                                    std::span<const animation::JointPose> target,
                                    f32 duration_sec,
                                    TransitionMode mode,
                                    std::span<const animation::JointPose> target_prev) noexcept {
    const usize n = (std::min)(joints_.size(), (std::min)(prev.size(), target.size()));
    if (n == 0u || !(duration_sec > 1e-4f)) {
        reset();
        return;
    }
    mode_ = mode;
    elapsed_ = 0.0f;
    duration_ = duration_sec;
    active_ = true;

    const bool has_vel = prev_dt > 1e-5f && prev_prev.size() >= n;
    const bool has_tgt_vel = has_vel && target_prev.size() >= n;
    const f32 inv_dt = has_vel ? (1.0f / prev_dt) : 0.0f;

    for (usize j = 0; j < n; ++j) {
        JointState& st = joints_[j];
        st.crossfade_from = prev[j];

        // Translation and scale offsets + finite-difference relative velocities.
        const Vec3 t_off = prev[j].translation - target[j].translation;
        const Vec3 s_off = prev[j].scale - target[j].scale;
        Vec3 t_vel(0.0f);
        Vec3 s_vel(0.0f);
        if (has_vel) {
            t_vel = (prev[j].translation - prev_prev[j].translation) * inv_dt;
            s_vel = (prev[j].scale - prev_prev[j].scale) * inv_dt;
            if (has_tgt_vel) {
                t_vel -= (target[j].translation - target_prev[j].translation) * inv_dt;
                s_vel -= (target[j].scale - target_prev[j].scale) * inv_dt;
            }
        }

        // Rotation offset: shortest-arc quaternion from target to prev.
        const Quat q_off = shortest_delta(prev[j].rotation, target[j].rotation);
        Vec3 axis(0.0f, 1.0f, 0.0f);
        f32 angle = 0.0f;
        quat_to_axis_angle(q_off, axis, angle);
        f32 ang_vel = 0.0f;
        if (has_vel && angle > kEps) {
            // Project angular velocity onto the offset axis so scalar quintic matches Bollo 2017.
            const Quat q_prev_step = shortest_delta(prev[j].rotation, prev_prev[j].rotation);
            Vec3 w_axis(0.0f, 1.0f, 0.0f);
            f32 w_ang = 0.0f;
            quat_to_axis_angle(q_prev_step, w_axis, w_ang);
            Vec3 omega = w_axis * (w_ang * inv_dt);
            if (has_tgt_vel) {
                const Quat q_tgt_step = shortest_delta(target[j].rotation, target_prev[j].rotation);
                Vec3 tw_axis(0.0f, 1.0f, 0.0f);
                f32 tw_ang = 0.0f;
                quat_to_axis_angle(q_tgt_step, tw_axis, tw_ang);
                omega -= tw_axis * (tw_ang * inv_dt);
            }
            ang_vel = std::clamp(glm::dot(omega, axis), -12.0f * kPi, 12.0f * kPi);
        }

        st.rot_axis = axis;
        st.trans_off = t_off;
        st.trans_vel = t_vel;
        st.scale_off = s_off;
        st.scale_vel = s_vel;
        st.rot_off = angle;
        st.rot_vel = ang_vel;

        for (int c = 0; c < 3; ++c) {
            init_quintic(st.trans[static_cast<usize>(c)], t_off[c], t_vel[c], duration_sec);
            init_quintic(st.scale[static_cast<usize>(c)], s_off[c], s_vel[c], duration_sec);
        }
        init_quintic(st.rot_angle, angle, ang_vel, duration_sec);
    }
}

void Inertializer::apply(f32 dt,
                         std::span<const animation::JointPose> target,
                         std::span<animation::JointPose> out) noexcept {
    const usize n = (std::min)(target.size(), out.size());
    if (!active_ || n == 0u) {
        std::copy_n(target.begin(), n, out.begin());
        return;
    }

    const f32 safe_dt = (std::max)(dt, 0.0f);
    elapsed_ += safe_dt;
    const usize m = (std::min)(n, joints_.size());

    if (mode_ == TransitionMode::Crossfade) {
        const f32 u = std::clamp(elapsed_ / (std::max)(duration_, 1e-5f), 0.0f, 1.0f);
        const f32 s = u * u * (3.0f - 2.0f * u);
        for (usize j = 0; j < m; ++j) {
            const animation::JointPose& a = joints_[j].crossfade_from;
            const animation::JointPose& b = target[j];
            Quat qb = b.rotation;
            if (glm::dot(a.rotation, qb) < 0.0f) qb = -qb;
            out[j].translation = glm::mix(a.translation, b.translation, s);
            out[j].rotation = normalize_safe(glm::slerp(normalize_safe(a.rotation), normalize_safe(qb), s));
            out[j].scale = glm::mix(a.scale, b.scale, s);
        }
        if (u >= 1.0f) active_ = false;
        return;
    }

    if (mode_ == TransitionMode::InertializeQuintic) {
        bool any_active = false;
        for (usize j = 0; j < m; ++j) {
            const JointState& st = joints_[j];
            Vec3 dt_v(0.0f), ds_v(0.0f);
            for (int c = 0; c < 3; ++c) {
                const auto idx = static_cast<usize>(c);
                dt_v[c] = eval_quintic(st.trans[idx], elapsed_);
                ds_v[c] = eval_quintic(st.scale[idx], elapsed_);
                any_active |= elapsed_ < st.trans[idx].t1 || elapsed_ < st.scale[idx].t1;
            }
            const f32 da = eval_quintic(st.rot_angle, elapsed_);
            any_active |= elapsed_ < st.rot_angle.t1;

            out[j].translation = target[j].translation + dt_v;
            out[j].scale = target[j].scale + ds_v;
            if (std::abs(da) > 1e-6f) {
                const Quat q_delta = glm::angleAxis(da, st.rot_axis);
                out[j].rotation = normalize_safe(q_delta * normalize_safe(target[j].rotation));
            } else {
                out[j].rotation = normalize_safe(target[j].rotation);
            }
        }
        if (!any_active || elapsed_ >= duration_) active_ = false;
        return;
    }

    // Critically damped spring inertialization: decays smoothly to < 1e-4 without hard cutoff.
    const f32 halflife = (std::max)(duration_ * 0.28f, 0.02f);
    f32 max_residual = 0.0f;
    for (usize j = 0; j < m; ++j) {
        JointState& st = joints_[j];
        for (int c = 0; c < 3; ++c) {
            step_spring(st.trans_off[c], st.trans_vel[c], halflife, safe_dt);
            step_spring(st.scale_off[c], st.scale_vel[c], halflife, safe_dt);
            max_residual = (std::max)(max_residual, std::abs(st.trans_off[c]));
            max_residual = (std::max)(max_residual, std::abs(st.scale_off[c]));
        }
        step_spring(st.rot_off, st.rot_vel, halflife, safe_dt);
        max_residual = (std::max)(max_residual, std::abs(st.rot_off));

        out[j].translation = target[j].translation + st.trans_off;
        out[j].scale = target[j].scale + st.scale_off;
        if (std::abs(st.rot_off) > 1e-6f) {
            const Quat q_delta = glm::angleAxis(st.rot_off, st.rot_axis);
            out[j].rotation = normalize_safe(q_delta * normalize_safe(target[j].rotation));
        } else {
            out[j].rotation = normalize_safe(target[j].rotation);
        }
    }
    if (max_residual < 1e-4f && elapsed_ >= duration_) {
        active_ = false;
    }
}

} // namespace yr::anim
