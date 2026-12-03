#pragma once

#include "yunreal/core/types.hpp"
#include "yunreal/ecs/components.hpp"

#include <flecs.h>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>

/// Canonical Transform math shared by every renderer, the editor gizmo and physics.
/// Euler convention: degrees, applied as R = Ry(y) * Rx(x) * Rz(z) (yaw, pitch, roll).
namespace yr::ecs {

[[nodiscard]] inline Quat euler_yxz_deg_to_quat(const std::array<f32, 3>& deg) {
    return glm::angleAxis(glm::radians(deg[1]), Vec3(0.0f, 1.0f, 0.0f)) *
           glm::angleAxis(glm::radians(deg[0]), Vec3(1.0f, 0.0f, 0.0f)) *
           glm::angleAxis(glm::radians(deg[2]), Vec3(0.0f, 0.0f, 1.0f));
}

[[nodiscard]] inline Mat4 euler_yxz_deg_to_mat4(const std::array<f32, 3>& deg) {
    Mat4 r(1.0f);
    r = glm::rotate(r, glm::radians(deg[1]), Vec3(0.0f, 1.0f, 0.0f));
    r = glm::rotate(r, glm::radians(deg[0]), Vec3(1.0f, 0.0f, 0.0f));
    r = glm::rotate(r, glm::radians(deg[2]), Vec3(0.0f, 0.0f, 1.0f));
    return r;
}

/// Inverse of euler_yxz_deg_to_mat4 for a pure rotation (columns = rotated basis).
[[nodiscard]] inline std::array<f32, 3> euler_yxz_deg_from_rotation(const glm::mat3& r) {
    // r[col][row]; element (row 1, col 2) = -sin(x).
    const f32 m12 = r[2][1];
    const f32 x = std::asin(std::clamp(-m12, -1.0f, 1.0f));
    f32 y = 0.0f;
    f32 z = 0.0f;
    if (std::abs(m12) < 0.9999f) {
        y = std::atan2(r[2][0], r[2][2]);
        z = std::atan2(r[0][1], r[1][1]);
    } else {
        y = std::atan2(-r[0][2], r[0][0]); // gimbal lock: fold roll into yaw
    }
    return {glm::degrees(x), glm::degrees(y), glm::degrees(z)};
}

[[nodiscard]] inline std::array<f32, 3> quat_to_euler_yxz_deg(const Quat& q) {
    return euler_yxz_deg_from_rotation(glm::mat3_cast(glm::normalize(q)));
}

[[nodiscard]] inline Mat4 local_matrix(const Transform& tr) {
    const Mat4 t = glm::translate(Mat4(1.0f), Vec3(tr.position[0], tr.position[1], tr.position[2]));
    const Mat4 s = glm::scale(Mat4(1.0f), Vec3(tr.scale[0], tr.scale[1], tr.scale[2]));
    return t * euler_yxz_deg_to_mat4(tr.rotation_euler_deg) * s;
}

/// Local Transform composed with every ChildOf ancestor that has a Transform.
[[nodiscard]] inline Mat4 world_matrix(flecs::entity e, const Transform& tr) {
    Mat4 m = local_matrix(tr);
    for (flecs::entity p = e.target(flecs::ChildOf); p.is_valid(); p = p.target(flecs::ChildOf)) {
        if (p.has<Transform>()) {
            m = local_matrix(p.get<Transform>()) * m;
        }
    }
    return m;
}

[[nodiscard]] inline Mat4 world_matrix(flecs::entity e) {
    return (e.is_valid() && e.has<Transform>()) ? world_matrix(e, e.get<Transform>())
                                                : Mat4(1.0f);
}

/// Inverse of local_matrix (positive scale assumed; near-zero scale falls back to 1).
[[nodiscard]] inline Transform decompose_matrix(const Mat4& mat) {
    const Vec3 c0(mat[0]);
    const Vec3 c1(mat[1]);
    const Vec3 c2(mat[2]);
    const auto safe = [](f32 v) { return v > 1e-4f ? v : 1.0f; };
    Transform out{};
    out.position = {mat[3][0], mat[3][1], mat[3][2]};
    out.scale = {safe(glm::length(c0)), safe(glm::length(c1)), safe(glm::length(c2))};
    out.rotation_euler_deg = euler_yxz_deg_from_rotation(
        glm::mat3(c0 / out.scale[0], c1 / out.scale[1], c2 / out.scale[2]));
    return out;
}

/// Finite-far Reversed-Z perspective (right-handed, NDC z in [0,1]): near maps to 1, far to 0.
[[nodiscard]] inline Mat4 perspective_reversed_z(f32 fov_y_rad, f32 aspect, f32 near_z, f32 far_z) {
    return glm::perspectiveRH_ZO(fov_y_rad, aspect, far_z, near_z);
}

} // namespace yr::ecs
