#include "yunreal/combat/geometry.hpp"

#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>

namespace yr::combat {

f32 segment_distance(Vec3 p0, Vec3 p1, Vec3 q0, Vec3 q1, Vec3* on_p, Vec3* on_q) noexcept {
    // Ericson, Real-Time Collision Detection 5.1.9 (closest points of two segments).
    const Vec3 d1 = p1 - p0;
    const Vec3 d2 = q1 - q0;
    const Vec3 r = p0 - q0;
    const f32 a = glm::dot(d1, d1);
    const f32 e = glm::dot(d2, d2);
    const f32 f = glm::dot(d2, r);
    constexpr f32 kEps = 1e-12f;
    f32 s = 0.0f;
    f32 t = 0.0f;
    if (a <= kEps) {
        t = e > kEps ? std::clamp(f / e, 0.0f, 1.0f) : 0.0f;
    } else {
        const f32 c = glm::dot(d1, r);
        if (e <= kEps) {
            s = std::clamp(-c / a, 0.0f, 1.0f);
        } else {
            const f32 b = glm::dot(d1, d2);
            const f32 denom = a * e - b * b;
            s = denom > kEps ? std::clamp((b * f - c * e) / denom, 0.0f, 1.0f) : 0.0f;
            t = (b * s + f) / e;
            if (t < 0.0f) {
                t = 0.0f;
                s = std::clamp(-c / a, 0.0f, 1.0f);
            } else if (t > 1.0f) {
                t = 1.0f;
                s = std::clamp((b - c) / a, 0.0f, 1.0f);
            }
        }
    }
    const Vec3 cp = p0 + d1 * s;
    const Vec3 cq = q0 + d2 * t;
    if (on_p != nullptr) *on_p = cp;
    if (on_q != nullptr) *on_q = cq;
    return glm::length(cp - cq);
}

bool overlaps(const Capsule& a, const Capsule& b) noexcept {
    return segment_distance(a.a, a.b, b.a, b.b) <= a.radius + b.radius;
}

namespace {

/// Advances t while gap(t) > 0; `speed` bounds |d gap / dt|.
template <typename Gap>
std::optional<SweepHit> advance(f32 speed, Gap&& gap) noexcept {
    f32 t = 0.0f;
    for (;;) {
        Vec3 point{0.0f};
        const f32 g = gap(t, point);
        if (g <= 0.0f) return SweepHit{.t = t, .point = point};
        if (t >= 1.0f || !(speed > 1e-9f)) return std::nullopt;
        t = (std::min)(1.0f, t + (std::max)(g, kSweepTolerance) / speed);
    }
}

} // namespace

std::optional<SweepHit> sweep_capsules(const Capsule& a0, const Capsule& a1, const Capsule& b0,
                                       const Capsule& b1) noexcept {
    const f32 speed = (std::max)(glm::length(a1.a - a0.a), glm::length(a1.b - a0.b)) +
                      (std::max)(glm::length(b1.a - b0.a), glm::length(b1.b - b0.b));
    const f32 radii = a0.radius + b0.radius;
    return advance(speed, [&](f32 t, Vec3& point) {
        Vec3 on_a{0.0f};
        const f32 distance = segment_distance(glm::mix(a0.a, a1.a, t), glm::mix(a0.b, a1.b, t),
                                              glm::mix(b0.a, b1.a, t), glm::mix(b0.b, b1.b, t), &on_a, &point);
        // Contact point on B's surface, toward A (B's axis when the axes cross).
        if (distance > 1e-6f) point += (on_a - point) * ((std::min)(b0.radius, distance) / distance);
        return distance - radii;
    });
}

std::optional<SweepHit> sweep_sphere_aabb(Vec3 p0, Vec3 p1, f32 radius, const Aabb& box) noexcept {
    return advance(glm::length(p1 - p0), [&](f32 t, Vec3& point) {
        const Vec3 p = glm::mix(p0, p1, t);
        point = glm::clamp(p, box.min, box.max);
        return glm::length(p - point) - radius;
    });
}

} // namespace yr::combat
