// Phase K: see inertialization.hpp.
#include "yunreal/camera/inertialization.hpp"

#include "yunreal/camera/damping.hpp"

#include <algorithm>
#include <cmath>

namespace yr::camera {

namespace {

using Channels = std::array<f32, 7>;

/// from - to, yaw and roll the short way round.
[[nodiscard]] Channels difference(const Pose& from, const Pose& to) noexcept {
    const Vec3 p = from.position - to.position;
    return {p.x, p.y, p.z, delta_deg(to.yaw_deg, from.yaw_deg), from.pitch_deg - to.pitch_deg,
            delta_deg(to.roll_deg, from.roll_deg), from.fov_deg - to.fov_deg};
}

} // namespace

Quintic Quintic::decay(f32 x0, f32 v0, f32 a0, f32 duration) noexcept {
    const f32 t = duration;
    const f32 t2 = t * t;
    const f32 t3 = t2 * t;
    return {.a = -(a0 * t2 + 6.0f * v0 * t + 12.0f * x0) / (2.0f * t3 * t2),
            .b = (3.0f * a0 * t2 + 16.0f * v0 * t + 30.0f * x0) / (2.0f * t2 * t2),
            .c = -(3.0f * a0 * t2 + 12.0f * v0 * t + 20.0f * x0) / (2.0f * t3),
            .d = 0.5f * a0,
            .e = v0,
            .f = x0};
}

void Inertializer::start(const PoseHistory& from, const PoseHistory& to, f32 duration_s, f64 min_gap_s) noexcept {
    time_ = 0.0f;
    duration_ = 0.0f;
    if (from.size() == 0 || to.size() == 0 || !(duration_s > 0.0f)) return;
    // Newest sample and two older ones, min_gap_s apart.
    std::array<u32, 3> pick{};
    u32 n = 1;
    for (u32 i = 1; i < from.size() && n < 3; ++i) {
        if (from.time(pick[n - 1]) - from.time(i) >= min_gap_s - 1.0e-6) pick[n++] = i;
    }
    const Channels x0 = difference(from[0], to[0]);
    Channels v0{};
    Channels a0{};
    // Older offsets are unwrapped next to the newer one: a target turning past 180 degrees is no jump.
    const auto older = [&](u32 i, const Channels& next) {
        Channels x = difference(from[i], to[std::min(i, to.size() - 1u)]);
        for (const usize c : {usize{3}, usize{5}}) x[c] = next[c] + delta_deg(next[c], x[c]);
        return x;
    };
    if (n >= 2) {
        const Channels x1 = older(pick[1], x0);
        const f32 h1 = static_cast<f32>(from.time(0) - from.time(pick[1]));
        for (usize c = 0; c < kChannels; ++c) v0[c] = (x0[c] - x1[c]) / h1;
        if (n >= 3) {
            const Channels x2 = older(pick[2], x1);
            const f32 h2 = static_cast<f32>(from.time(pick[1]) - from.time(pick[2]));
            for (usize c = 0; c < kChannels; ++c) {
                a0[c] = (v0[c] - (x1[c] - x2[c]) / h2) / (0.5f * (h1 + h2));
                v0[c] += 0.5f * h1 * a0[c]; // from the middle of the last frame to its end
            }
        }
    }
    // The quintic factors into (1 - t/T)^3 g(t/T), so it stays on its side of the target while
    // g(1) ~ 20 x + 8 v T + a T^2 >= 0 (x, v, a along the offset). Its first root is the longest duration
    // that does not swing past a target the camera is already flying toward.
    const Vec3 x(x0[0], x0[1], x0[2]);
    const f32 dist = glm::length(x);
    f32 duration = duration_s;
    if (dist > 1.0e-4f) {
        const f32 v = glm::dot(x, Vec3(v0[0], v0[1], v0[2])) / dist;
        const f32 a = glm::dot(x, Vec3(a0[0], a0[1], a0[2])) / dist;
        const f32 disc = 64.0f * v * v - 80.0f * a * dist;
        const f32 denominator = disc >= 0.0f ? std::sqrt(disc) - 8.0f * v : 0.0f;
        if (denominator > 0.0f) duration = std::min(duration, std::max(40.0f * dist / denominator, 0.05f));
    }
    for (usize c = 0; c < kChannels; ++c) curves_[c] = Quintic::decay(x0[c], v0[c], a0[c], duration);
    duration_ = duration;
}

Pose Inertializer::apply(const Pose& target) const noexcept {
    if (!active()) return target;
    const auto x = [&](usize c) { return curves_[c].at(time_); };
    Pose p = target;
    p.position += Vec3(x(0), x(1), x(2));
    p.yaw_deg = wrap_deg(p.yaw_deg + x(3));
    p.pitch_deg = std::clamp(p.pitch_deg + x(4), -90.0f, 90.0f);
    p.roll_deg = wrap_deg(p.roll_deg + x(5));
    p.fov_deg += x(6);
    return p;
}

} // namespace yr::camera
