#pragma once
// Phase K: frame-rate independent smoothing. Every function here is the exact solution of its
// differential equation over the step, so N steps of dt/N give the same result as one step of dt.
#include "yunreal/core/types.hpp"

#include <cmath>

namespace yr::camera {

/// Into [-180, 180).
[[nodiscard]] f32 wrap_deg(f32 a) noexcept;
/// Shortest signed way from a to b.
[[nodiscard]] inline f32 delta_deg(f32 a, f32 b) noexcept { return wrap_deg(b - a); }

/// Share of the gap closed in dt: 1 - exp(-lambda dt). lambda <= 0 = no smoothing (1, snap); dt <= 0 = 0.
[[nodiscard]] f32 damp_alpha(f32 lambda, f32 dt) noexcept;

template <typename T>
[[nodiscard]] T damp(const T& current, const T& target, f32 lambda, f32 dt) noexcept {
    return current + (target - current) * damp_alpha(lambda, dt);
}
[[nodiscard]] f32 damp_angle(f32 current, f32 target, f32 lambda, f32 dt) noexcept;

/// damp() toward a target that moved in a straight line from `from` to `to` during the step. Following a
/// moving character with plain damp() trails by a distance that depends on dt; this does not.
template <typename T>
[[nodiscard]] T damp_moving(const T& current, const T& from, const T& to, f32 lambda, f32 dt) noexcept {
    if (!(dt > 0.0f)) return current;
    if (!(lambda > 0.0f)) return to;
    const T lag = (to - from) * (1.0f / (lambda * dt)); // steady-state distance behind the target
    return to - lag + (current - from + lag) * std::exp(-lambda * dt);
}

/// Critically damped spring (zeta = 1): reaches the target as fast as possible without overshoot.
template <typename T>
struct Spring {
    T value{};
    T velocity{};

    /// omega = natural frequency (rad/s); about 4.7 / omega seconds to close 95% of a gap.
    void step(const T& target, f32 omega, f32 dt) noexcept { step_moving(target, target, omega, dt); }
    /// The target moved in a straight line from `from` to `to` during the step.
    void step_moving(const T& from, const T& to, f32 omega, f32 dt) noexcept {
        if (!(dt > 0.0f)) return;
        if (!(omega > 0.0f)) {
            velocity = (to - from) * (1.0f / dt);
            value = to;
            return;
        }
        const T speed = (to - from) * (1.0f / dt);
        const T lag = speed * (2.0f / omega);
        const T x = value - from + lag;
        const T b = velocity - speed + x * omega;
        const f32 decay = std::exp(-omega * dt);
        value = to - lag + (x + b * dt) * decay;
        velocity = speed + (b - (x + b * dt) * omega) * decay;
    }
    /// Adds a velocity whose excursion from rest peaks at `peak` after 1 / omega seconds.
    void kick(const T& peak, f32 omega) noexcept { velocity = velocity + peak * (2.7182818f * omega); }
};

} // namespace yr::camera
