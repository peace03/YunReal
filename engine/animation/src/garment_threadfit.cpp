// Item 212 (Phase E2): port of the ThreadFit cloth runtime core.
//
// Derived from ThreadFit (github.com/ycwdjb599-hub/ThreadFit, commit 86bfe66,
// ThreadFit/runtime/src: Dynamics.h System::advance / project / solve, Inertia.inl FrameMotion,
// Contact.inl ContactSet, Flow.cpp collide / Part::solve plane support, codec.py panel / grid
// parameter layout). Copyright (c) 2026 ThreadFit contributors. MIT License; the full notice is in
// THIRD_PARTY_LICENSES.md ("ThreadFit"). Ported to C++23 / glm, scalar path only, Y up. Not
// ported: SIMD batches, worker pool, pressure vents, self contact, reach repair, guide clearance,
// LOD, render adapter, reference mode, DRF3 profile format (docs/experiments/phase_e2/LOG.md).

#include "garment_internal.hpp"

#include <cmath>

namespace yr::animation {

namespace {

using namespace garment_detail;

constexpr f32 kMaxAcc = 95.0f; // codec 'limit'
constexpr f32 kLinearGain = 0.45f, kAngularGain = 0.40f; // Cloth.inertia defaults

struct Params {
    f32 rho, air, tangent, lee, k, damping, radius, mobility, invm, cover, mu, preload;
};
struct Rim {
    u32 l, r, u, d;
};
struct Plane {
    Vec3 normal{0.0f};
    f32 gap = 10.0f;
};
struct State {
    Vec3 delta{0.0f}, v{0.0f}, prev{0.0f};
};
struct Spring {
    u32 i, j;
    f32 alpha, w1, w2, scale, lambda, rest;
};

[[nodiscard]] f32 sat(f32 f) noexcept { return std::clamp(f, 0.0f, 1.0f); }
[[nodiscard]] Vec3 unit(const Vec3& v) noexcept { return v * (1.0f / std::sqrt(glm::dot(v, v) + 1e-25f)); }
[[nodiscard]] f32 len(const Vec3& v) noexcept { return std::sqrt(glm::dot(v, v) + 1e-18f); }

/// Inertia.inl FrameMotion / FrameLoad: co-moving frame accelerations, current local axes.
struct FrameLoad {
    Vec3 linear{0.0f}, omega{0.0f}, alpha{0.0f}, pivot{0.0f};
    f32 bound = 0.0f;
    bool rotating = false;
    [[nodiscard]] Vec3 acceleration(const Vec3& x, const Vec3& v) const noexcept {
        if (!rotating) return linear;
        const Vec3 r = x - pivot;
        const Vec3 inertial = glm::cross(alpha, r) + glm::cross(omega, glm::cross(omega, r)) + glm::cross(omega, v) * 2.0f;
        return cap_len(linear - inertial * kAngularGain, bound);
    }
};
struct FrameMotion {
    Vec3 last_velocity{0.0f}, last_spin{0.0f};
    bool valid = false;
    [[nodiscard]] static Vec3 transport(const Vec3& v, const Vec3& w, f32 dt) noexcept {
        const f32 sq = glm::dot(w, w);
        if (sq < 1e-14f) return v;
        const f32 l = std::sqrt(sq);
        const Vec3 axis = w / l;
        const f32 a = dt * l, c = std::cos(a);
        return v * c - glm::cross(axis, v) * std::sin(a) + axis * ((1.0f - c) * glm::dot(axis, v));
    }
    [[nodiscard]] FrameLoad sample(const Vec3& velocity, const Vec3& spin, f32 hz) noexcept {
        FrameLoad f;
        const Vec3 prev = valid ? transport(last_velocity, spin, 1.0f / hz) : velocity;
        const Vec3 w = valid ? transport(last_spin, spin, 1.0f / hz) : spin;
        last_velocity = velocity;
        last_spin = spin;
        valid = true;
        f.bound = 6.0f * hz;
        f.linear = cap_len((prev - velocity) * (hz * kLinearGain), f.bound);
        f.omega = spin;
        f.alpha = (spin - w) * hz;
        f.rotating = glm::dot(spin, spin) > 0.0f || glm::dot(f.alpha, f.alpha) > 0.0f;
        return f;
    }
};

/// Flow.cpp collide(): swept sphere vs a moving (tapered) capsule, projection + friction.
bool collide(Vec3& x, const Vec3& last, const GarmentCapsule& a, const GarmentCapsule& b, f32 pad, f32 friction) {
    const auto axis_t = [](const GarmentCapsule& c, const Vec3& p) {
        const Vec3 d = c.b - c.a;
        return sat(glm::dot(p - c.a, d) / (std::max)(1e-9f, glm::dot(d, d)));
    };
    f32 u = axis_t(b, x);
    const f32 v = axis_t(a, last);
    Vec3 p = glm::mix(b.a, b.b, u);
    const Vec3 q = glm::mix(a.a, a.b, v);
    const Vec3 end = x - p, start = last - q;
    f32 r = b.ra + (b.rb - b.ra) * u + pad;
    const f32 d2 = glm::dot(end, end);
    const Vec3 motion = end - start;
    const f32 h2 = glm::dot(motion, motion);
    Vec3 dir(0.0f);
    if (h2 > 1e-9f) {
        const f32 k = -glm::dot(start, motion);
        if (k > 0.0f && k < h2) {
            const f32 t = k / h2;
            const Vec3 near = start + motion * t;
            const f32 radius = glm::mix(a.ra + (a.rb - a.ra) * v + pad, r, t);
            const f32 z = radius * radius - glm::dot(near, near);
            if (z > 0.0f && glm::dot(start, start) > radius * radius * 0.94f) {
                dir = unit(start + motion * (std::max)(0.0f, t - std::sqrt(z / h2)));
            }
        }
    }
    if (glm::dot(dir, dir) < 0.1f) {
        if (d2 >= r * r) return false;
        dir = d2 > 1e-12f ? unit(end) : (glm::dot(start, start) > 1e-12f ? unit(start) : Vec3(0.0f, 1.0f, 0.0f));
    }
    const f32 depth = (std::max)(0.0f, r - glm::dot(end, dir));
    const Vec3 slide = motion - dir * glm::dot(motion, dir);
    x += dir * depth - cap_len(slide, friction * depth);
    u = axis_t(b, x);
    p = glm::mix(b.a, b.b, u);
    r = b.ra + (b.rb - b.ra) * u + pad;
    const Vec3 s = x - p;
    if (glm::dot(s, s) < r * r) x = p + (glm::dot(s, s) > 1e-12f ? unit(s) : dir) * r;
    return true;
}

} // namespace

#include "garment_threadfit_part.inl"

std::unique_ptr<GarmentSolver> make_threadfit_garment(const GarmentDesc& desc) {
    return std::make_unique<ThreadFitGarment>(desc);
}

} // namespace yr::animation
